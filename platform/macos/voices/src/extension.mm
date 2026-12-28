// The voices of Universal Local TTS as voices of macOS: a speech synthesis provider extension.
//
// macOS loads this into a process of its own, in a sandbox, whenever something speaks with one
// of the voices: VoiceOver, Spoken Content, the say command, an application that uses the
// system's speech. It is an adapter and nothing more: the text goes to the service, which is
// where the models are, and the audio comes back and is handed to the system.
//
// The sandbox lets this process reach no socket and start no program. It talks to the service
// through a Mach service of the user's session, whose name begins with the identifier of the
// application group this extension is signed with: utts-voices-relay, which launchd starts when
// the name is first asked for (see apps/voices-relay). Two names are served there. Through the
// first the relay starts the service when it is not running, and that is the one speech goes
// through; through the second it does not, and that is the one the list of voices is refreshed
// through, so that the system looking at its voices does not start a service nobody asked for.
//
// The names come from the Info.plist of the extension, where scripts/package-macos.sh writes
// them: UTTSMachService and UTTSMachServiceIfRunning.
#import <AVFAudio/AVFAudio.h>
#import <AudioToolbox/AudioToolbox.h>
#import <Foundation/Foundation.h>
#import <os/log.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "speech_request.h"
#include "utts.h"

namespace {

// What the unit hands to the system: the rate of most of the models, so that their audio goes
// through as it is.
constexpr double kRate = 24000.0;
// How much audio may wait to be taken before the service is made to wait.
constexpr size_t kMostQueued = static_cast<size_t>(kRate) * 20;
// How long the system is kept waiting for audio that is on its way before it is given silence.
constexpr auto kPatience = std::chrono::seconds(20);
constexpr int kConnectTimeoutMs = 30000;
NSString * const kVoicesKey = @"voices";

void note(NSString * line) {
    static const os_log_t log = os_log_create("utts.voices", "extension");
    os_log(log, "%{public}s", line.UTF8String);
}

std::string info_string(NSString * key) {
    id value = [NSBundle.mainBundle objectForInfoDictionaryKey:key];
    return [value isKindOfClass:NSString.class] ? std::string([(NSString *)value UTF8String]) : std::string();
}

// The markup of a request without what it says: the tags the system writes itself (speak and
// prosody, with the rate and the volume the person chose) as they are, any other tag by its
// name, and "..." where there is text. The text is the user's, and stays out of the log.
std::string shape_of(const std::string & ssml) {
    std::string out;
    bool in_text = false;
    for (size_t i = 0; i < ssml.size() && out.size() < 400;) {
        if (ssml[i] != '<') {
            if (!in_text) out += "...";
            in_text = true;
            ++i;
            continue;
        }
        in_text = false;
        const size_t end = ssml.find('>', i);
        if (end == std::string::npos) break;
        const std::string tag = ssml.substr(i, end - i + 1);
        const bool closing = tag.size() > 1 && tag[1] == '/';
        const std::string name = tag.substr(0, tag.find_first_of(" \t\r\n/>", closing ? 2 : 1));
        out += closing || name == "<speak" || name == "<prosody" ? tag : name + ">";
        i = end + 1;
    }
    return out;
}

// A connection to the service through one of the relay's two names; nullptr when there is none.
utts_client * connect_to_service(bool start_it, int timeout_ms) {
    const std::string name = info_string(start_it ? @"UTTSMachService" : @"UTTSMachServiceIfRunning");
    if (name.empty()) {
        note(@"the extension was packaged without the name of its Mach service");
        return nullptr;
    }
    const std::string endpoint = "mach:" + name;
    utts_connect_options options;
    utts_connect_options_init(&options);
    options.client_name = "macos-voices";
    options.endpoint = endpoint.c_str();
    options.autostart = 0;  // this process can start nothing; the relay does
    options.timeout_ms = timeout_ms;
    utts_client * client = nullptr;
    if (utts_connect(&options, &client) != UTTS_OK) {
        if (start_it) note([NSString stringWithFormat:@"no connection to the service: %s", utts_last_error(nullptr)]);
        return nullptr;
    }
    return client;
}

// ---- The voices ------------------------------------------------------------------------------
// The list is kept in the preferences of the extension, which are its own: the system asks
// for the voices in passing, and must not be kept waiting for a service.

NSString * identifier_prefix() { return [(NSBundle.mainBundle.bundleIdentifier ?: @"utts.voices") stringByAppendingString:@"."]; }

// The voices of the installed models, as the service lists them; nil when it cannot be asked.
NSArray<NSDictionary *> * fetch_voices(bool start_service, int timeout_ms) {
    utts_client * const client = connect_to_service(start_service, timeout_ms);
    if (!client) return nil;
    NSMutableDictionary<NSString *, NSString *> * model_names = [NSMutableDictionary dictionary];
    utts_model_list * models = nullptr;
    if (utts_models(client, &models) == UTTS_OK) {
        for (size_t i = 0; i < utts_model_list_count(models); ++i) {
            const utts_model * model = utts_model_list_get(models, i);
            model_names[@(model->id)] = @(model->name);
        }
        utts_model_list_free(models);
    }
    NSMutableArray<NSDictionary *> * voices = nil;
    utts_voice_list * list = nullptr;
    if (utts_voices(client, nullptr, nullptr, &list) == UTTS_OK) {
        voices = [NSMutableArray array];
        NSString * const prefix = identifier_prefix();
        for (size_t i = 0; i < utts_voice_list_count(list); ++i) {
            const utts_voice * voice = utts_voice_list_get(list, i);
            if (!voice->installed) continue;
            NSString * const model = @(voice->model);
            NSString * const voice_id = @(voice->id);
            [voices addObject:@{
                @"identifier" : [NSString stringWithFormat:@"%@%@.%@", prefix, model, voice_id],
                // The same names as on Windows: they sort together in the system's lists.
                @"name" : [NSString stringWithFormat:@"UTTS %@ %@", model_names[model] ?: model, @(voice->name)],
                @"language" : @(voice->language),
                @"gender" : @(voice->gender),
                @"model" : model,
                @"voice" : voice_id,
            }];
        }
        utts_voice_list_free(list);
    } else {
        note([NSString stringWithFormat:@"the service did not list its voices: %s", utts_last_error(client)]);
    }
    utts_disconnect(client);
    return voices;
}

NSArray<NSDictionary *> * cached_voices() {
    id value = [NSUserDefaults.standardUserDefaults objectForKey:kVoicesKey];
    return [value isKindOfClass:NSArray.class] ? value : nil;
}

// Asks the service for its voices and, when the list is another than the one kept, keeps the
// new one and tells the system that the voices changed. Says whether the service answered.
bool refresh_voices(bool start_service, int timeout_ms) {
    NSArray<NSDictionary *> * const fresh = fetch_voices(start_service, timeout_ms);
    if (!fresh) return false;
    NSArray<NSDictionary *> * const kept = cached_voices();
    if (kept && [kept isEqualToArray:fresh]) return true;
    [NSUserDefaults.standardUserDefaults setObject:fresh forKey:kVoicesKey];
    note([NSString stringWithFormat:@"the service has %lu voices now (there were %lu)", (unsigned long)fresh.count,
                                    (unsigned long)kept.count]);
    // Not the first time: the system is looking at the old list.
    if (kept) [AVSpeechSynthesisProviderVoice updateSpeechVoices];
    return true;
}

// The same in the background, and not more often than every few seconds: the system makes
// several units, in several processes, and asks each for the voices.
void refresh_voices_later() {
    static std::atomic<int64_t> last{0};
    const int64_t now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    int64_t before = last.load();
    if (before != 0 && now - before < 5) return;
    if (!last.compare_exchange_strong(before, now == 0 ? 1 : now)) return;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        // Only when the service already runs: looking at the voices starts nothing.
        refresh_voices(false, 3000);
    });
}

// ---- One request -----------------------------------------------------------------------------

struct Job {
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<float> samples;       // at kRate, waiting to be taken by the system
    bool finished = false;           // no more will come
    bool cancelled = false;
    utts_client * client = nullptr;  // while the service is speaking for this job
};

void finish(const std::shared_ptr<Job> & job) {
    std::lock_guard<std::mutex> lock(job->mutex);
    job->client = nullptr;
    job->finished = true;
    job->changed.notify_all();
}

// Queues audio for the system, waiting while it has plenty. False once the job is cancelled.
bool queue_samples(Job & job, const float * samples, size_t count) {
    std::unique_lock<std::mutex> lock(job.mutex);
    job.changed.wait(lock, [&] { return job.cancelled || job.samples.size() < kMostQueued; });
    if (job.cancelled) return false;
    job.samples.insert(job.samples.end(), samples, samples + count);
    job.changed.notify_all();
    return true;
}

// The audio of one model on its way to the unit's rate.
struct Stretch {
    Job * job = nullptr;
    AVAudioConverter * converter = nil;  // nil: the model already speaks at kRate
    AVAudioFormat * source = nil;
    AVAudioFormat * target = nil;
    std::vector<float> scratch;
};

// Runs the converter over one buffer, or over nothing to get what it still holds at the end.
bool convert(Stretch & stretch, AVAudioPCMBuffer * input) {
    const double ratio = stretch.target.sampleRate / stretch.source.sampleRate;
    const AVAudioFrameCount room = static_cast<AVAudioFrameCount>((input ? input.frameLength : 0) * ratio) + 4096;
    AVAudioPCMBuffer * const output = [[AVAudioPCMBuffer alloc] initWithPCMFormat:stretch.target frameCapacity:room];
    __block BOOL given = NO;
    NSError * error = nil;
    const AVAudioConverterOutputStatus status =
        [stretch.converter convertToBuffer:output
                                     error:&error
                        withInputFromBlock:^AVAudioBuffer *(AVAudioPacketCount, AVAudioConverterInputStatus * input_status) {
                            if (!input) {
                                *input_status = AVAudioConverterInputStatus_EndOfStream;
                                return nil;
                            }
                            if (given) {
                                *input_status = AVAudioConverterInputStatus_NoDataNow;
                                return nil;
                            }
                            given = YES;
                            *input_status = AVAudioConverterInputStatus_HaveData;
                            return input;
                        }];
    if (status == AVAudioConverterOutputStatus_Error) {
        note([NSString stringWithFormat:@"the audio could not be converted: %@", error.localizedDescription]);
        return false;
    }
    if (output.frameLength == 0) return true;
    return queue_samples(*stretch.job, output.floatChannelData[0], output.frameLength);
}

void UTTS_CALL on_start(void * user, int32_t sample_rate, int32_t) {
    Stretch & stretch = *static_cast<Stretch *>(user);
    stretch.converter = nil;
    if (sample_rate <= 0 || static_cast<double>(sample_rate) == kRate) return;
    stretch.source = [[AVAudioFormat alloc] initStandardFormatWithSampleRate:sample_rate channels:1];
    stretch.target = [[AVAudioFormat alloc] initStandardFormatWithSampleRate:kRate channels:1];
    stretch.converter = [[AVAudioConverter alloc] initFromFormat:stretch.source toFormat:stretch.target];
    if (!stretch.converter) note([NSString stringWithFormat:@"no converter from %d Hz: the audio will sound at the wrong pitch", sample_rate]);
}

int32_t UTTS_CALL on_audio(void * user, const int16_t * samples, size_t count) {
    Stretch & stretch = *static_cast<Stretch *>(user);
    if (count == 0) return 0;
    if (!stretch.converter) {
        stretch.scratch.resize(count);
        for (size_t i = 0; i < count; ++i) stretch.scratch[i] = static_cast<float>(samples[i]) / 32768.0f;
        return queue_samples(*stretch.job, stretch.scratch.data(), count) ? 0 : 1;
    }
    @autoreleasepool {
        AVAudioPCMBuffer * const input = [[AVAudioPCMBuffer alloc] initWithPCMFormat:stretch.source
                                                                      frameCapacity:static_cast<AVAudioFrameCount>(count)];
        float * const channel = input.floatChannelData[0];
        for (size_t i = 0; i < count; ++i) channel[i] = static_cast<float>(samples[i]) / 32768.0f;
        input.frameLength = static_cast<AVAudioFrameCount>(count);
        return convert(stretch, input) ? 0 : 1;
    }
}

// Speaks one request: on a thread of its own, until the end or until the job is cancelled.
void produce(const std::shared_ptr<Job> & job, const std::string & ssml, const std::string & model, const std::string & voice) {
    @autoreleasepool {
        const std::vector<utts::macvoices::Step> steps = utts::macvoices::plan_speech(ssml);
        // What was asked, without what was said.
        float speed = 1.0f;
        for (const utts::macvoices::Step & step : steps) {
            if (step.kind == utts::macvoices::Step::Kind::Speak) {
                speed = step.speed;
                break;
            }
        }
        note([NSString stringWithFormat:@"a request for %s/%s: %lu step(s), speed %.2f, from %s", model.c_str(), voice.c_str(),
                                        (unsigned long)steps.size(), speed, shape_of(ssml).c_str()]);
        utts_client * client = steps.empty() ? nullptr : connect_to_service(true, kConnectTimeoutMs);
        if (!client) {
            finish(job);
            return;
        }
        {
            std::lock_guard<std::mutex> lock(job->mutex);
            if (!job->cancelled) job->client = client;
        }
        Stretch stretch;
        stretch.job = job.get();
        for (const utts::macvoices::Step & step : steps) {
            {
                std::lock_guard<std::mutex> lock(job->mutex);
                if (job->cancelled) break;
            }
            if (step.kind == utts::macvoices::Step::Kind::Silence) {
                const std::vector<float> silence(static_cast<size_t>(kRate * step.silence_ms / 1000.0), 0.0f);
                if (!queue_samples(*job, silence.data(), silence.size())) break;
                continue;
            }
            utts_speak_options options;
            utts_speak_options_init(&options);
            options.text = step.text.c_str();
            if (!model.empty()) options.model = model.c_str();
            if (!voice.empty()) options.voice = voice.c_str();
            options.speed = step.speed;
            options.volume = step.volume;
            utts_callbacks callbacks{};
            callbacks.user = &stretch;
            callbacks.on_start = on_start;
            callbacks.on_audio = on_audio;
            const utts_status status = utts_speak(client, &options, &callbacks, nullptr);
            // What the converter still holds belongs to this stretch of speech.
            if (stretch.converter) {
                convert(stretch, nil);
                stretch.converter = nil;
            }
            if (status != UTTS_OK) {
                note([NSString stringWithFormat:@"the service did not speak: %s", utts_last_error(client)]);
                break;
            }
        }
        finish(job);
        // The service is here now: a good moment to see whether its voices are still the ones kept.
        utts_disconnect(client);
        refresh_voices(false, 3000);
    }
}

void cancel(const std::shared_ptr<Job> & job) {
    if (!job) return;
    std::lock_guard<std::mutex> lock(job->mutex);
    job->cancelled = true;
    job->finished = true;
    job->samples.clear();
    // Under the lock, where the thread that speaks gives the client up before it closes it.
    if (job->client) utts_cancel(job->client);
    job->changed.notify_all();
}

}  // namespace

@interface UTTSVoicesUnit : AVSpeechSynthesisProviderAudioUnit
@end

@implementation UTTSVoicesUnit {
    AUAudioUnitBusArray * _outputs;
    AVAudioFormat * _format;
    std::mutex _jobMutex;
    std::shared_ptr<Job> _job;
}

- (instancetype)initWithComponentDescription:(AudioComponentDescription)description
                                     options:(AudioComponentInstantiationOptions)options
                                       error:(NSError **)error {
    self = [super initWithComponentDescription:description options:options error:error];
    if (!self) return nil;
    _format = [[AVAudioFormat alloc] initStandardFormatWithSampleRate:kRate channels:1];
    AUAudioUnitBus * const bus = [[AUAudioUnitBus alloc] initWithFormat:_format error:error];
    if (!bus) return nil;
    _outputs = [[AUAudioUnitBusArray alloc] initWithAudioUnit:self busType:AUAudioUnitBusTypeOutput busses:@[bus]];
    return self;
}

- (void)dealloc {
    cancel([self currentJob]);
}

- (std::shared_ptr<Job>)currentJob {
    std::lock_guard<std::mutex> lock(_jobMutex);
    return _job;
}

- (AUAudioUnitBusArray *)outputBusses {
    return _outputs;
}

// No input, one channel of output.
- (NSArray<NSNumber *> *)channelCapabilities {
    return @[@0, @1];
}

- (NSArray<AVSpeechSynthesisProviderVoice *> *)speechVoices {
    NSArray<NSDictionary *> * kept = cached_voices();
    if (!kept) {
        // The first time there is nothing to show: the service is asked now, and started for it.
        refresh_voices(true, 10000);
        kept = cached_voices();
    } else {
        refresh_voices_later();
    }
    NSMutableArray<AVSpeechSynthesisProviderVoice *> * const voices = [NSMutableArray arrayWithCapacity:kept.count];
    for (NSDictionary * entry in kept) {
        NSString * const identifier = entry[@"identifier"];
        NSString * const name = entry[@"name"];
        NSString * const language = entry[@"language"];
        if (![identifier isKindOfClass:NSString.class] || ![name isKindOfClass:NSString.class] ||
            ![language isKindOfClass:NSString.class] || language.length == 0) {
            continue;
        }
        AVSpeechSynthesisProviderVoice * const voice = [[AVSpeechSynthesisProviderVoice alloc] initWithName:name
                                                                                                 identifier:identifier
                                                                                           primaryLanguages:@[language]
                                                                                         supportedLanguages:@[language]];
        NSString * const gender = entry[@"gender"];
        if ([gender isEqual:@"female"]) voice.gender = AVSpeechSynthesisVoiceGenderFemale;
        else if ([gender isEqual:@"male"]) voice.gender = AVSpeechSynthesisVoiceGenderMale;
        [voices addObject:voice];
    }
    return voices;
}

- (void)setSpeechVoices:(NSArray<AVSpeechSynthesisProviderVoice *> *)speechVoices {
    // The voices are the service's: there is nothing to set.
    (void)speechVoices;
}

- (void)synthesizeSpeechRequest:(AVSpeechSynthesisProviderRequest *)request {
    // Which model and voice the identifier stands for: from the list it was given in, and
    // when it is not there any more, from the identifier itself.
    NSString * const identifier = request.voice.identifier ?: @"";
    std::string model;
    std::string voice;
    for (NSDictionary * entry in cached_voices()) {
        if (![identifier isEqual:entry[@"identifier"]]) continue;
        model = [entry[@"model"] UTF8String] ?: "";
        voice = [entry[@"voice"] UTF8String] ?: "";
        break;
    }
    NSString * const prefix = identifier_prefix();
    if (model.empty() && [identifier hasPrefix:prefix]) {
        NSString * const rest = [identifier substringFromIndex:prefix.length];
        const NSRange dot = [rest rangeOfString:@"."];
        if (dot.location != NSNotFound) {
            model = [rest substringToIndex:dot.location].UTF8String;
            voice = [rest substringFromIndex:dot.location + 1].UTF8String;
        }
    }
    const std::string ssml = request.ssmlRepresentation.UTF8String ?: "";

    const auto job = std::make_shared<Job>();
    std::shared_ptr<Job> previous;
    {
        std::lock_guard<std::mutex> lock(_jobMutex);
        previous = _job;
        _job = job;
    }
    cancel(previous);
    std::thread([job, ssml, model, voice] { produce(job, ssml, model, voice); }).detach();
}

- (void)cancelSpeechRequest {
    cancel([self currentJob]);
}

- (AUInternalRenderBlock)internalRenderBlock {
    // Not retained by the block: the unit owns the block, and the system stops asking for
    // audio before it lets go of the unit.
    __unsafe_unretained UTTSVoicesUnit * const unit = self;
    return ^AUAudioUnitStatus(AudioUnitRenderActionFlags * actionFlags, const AudioTimeStamp *, AUAudioFrameCount frameCount, NSInteger,
                              AudioBufferList * outputData, const AURenderEvent *, AURenderPullInputBlock __unsafe_unretained) {
        float * const out = static_cast<float *>(outputData->mBuffers[0].mData);
        const std::shared_ptr<Job> job = [unit currentJob];
        AUAudioFrameCount taken = 0;
        bool complete = true;
        if (job) {
            std::unique_lock<std::mutex> lock(job->mutex);
            // The system takes the audio as fast as it is given, ahead of the playing: silence
            // handed over while the service is still working would be heard as a gap. So it
            // waits until all that was asked for is there, or the end is, and only a service
            // that takes far too long is covered with silence.
            job->changed.wait_for(lock, kPatience, [&] { return job->finished || job->samples.size() >= frameCount; });
            taken = static_cast<AUAudioFrameCount>(std::min<size_t>(frameCount, job->samples.size()));
            if (out) std::copy_n(job->samples.begin(), taken, out);
            job->samples.erase(job->samples.begin(), job->samples.begin() + taken);
            complete = job->finished && job->samples.empty();
            if (taken > 0) job->changed.notify_all();
        }
        if (out) std::fill(out + taken, out + frameCount, 0.0f);
        outputData->mBuffers[0].mDataByteSize = frameCount * sizeof(float);
        if (complete) *actionFlags |= kAudioOfflineUnitRenderAction_Complete;
        return noErr;
    };
}

@end

// What the system makes the units with: named in the Info.plist of the extension.
@interface UTTSVoicesFactory : NSObject <AUAudioUnitFactory>
@end

@implementation UTTSVoicesFactory

- (void)beginRequestWithExtensionContext:(NSExtensionContext *)context {
    (void)context;
}

- (AUAudioUnit *)createAudioUnitWithComponentDescription:(AudioComponentDescription)description error:(NSError **)error {
    return [[UTTSVoicesUnit alloc] initWithComponentDescription:description options:0 error:error];
}

@end
