// The Speech Dispatcher module, without a server and without a service: the commands are written
// to its input the way the server writes them, and what it answers is read from its output.
#include <doctest/doctest.h>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <sstream>
#include <streambuf>
#include <string>
#include <thread>

#include "module.h"
#include "ssml.h"

using namespace utts::speechd;

namespace {

// A stream that one thread writes and another reads, as a pipe does: a read waits for a write.
class Pipe : public std::streambuf {
public:
    void write(const std::string & text) {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            for (const char c : text) queue_.push_back(c);
        }
        changed_.notify_all();
    }
    void close() {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            closed_ = true;
        }
        changed_.notify_all();
    }

protected:
    int_type underflow() override {
        std::unique_lock<std::mutex> lock(mutex_);
        changed_.wait(lock, [this] { return !queue_.empty() || closed_; });
        if (queue_.empty()) return traits_type::eof();
        current_ = queue_.front();
        queue_.pop_front();
        setg(&current_, &current_, &current_ + 1);
        return traits_type::to_int_type(current_);
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<char> queue_;
    bool closed_ = false;
    char current_ = 0;
};

// What the module wrote, readable while it is still writing.
class Output : public std::streambuf {
public:
    std::string text() {
        const std::lock_guard<std::mutex> lock(mutex_);
        return text_;
    }
    // Waits until the output holds `wanted`, after the position `from`.
    bool wait_for(const std::string & wanted, size_t from = 0, int timeout_ms = 5000) {
        std::unique_lock<std::mutex> lock(mutex_);
        return changed_.wait_for(lock, std::chrono::milliseconds(timeout_ms), [&] { return text_.find(wanted, from) != std::string::npos; });
    }

protected:
    int_type overflow(int_type c) override {
        if (c != traits_type::eof()) {
            const std::lock_guard<std::mutex> lock(mutex_);
            text_ += traits_type::to_char_type(c);
        }
        changed_.notify_all();
        return c;
    }
    std::streamsize xsputn(const char * data, std::streamsize count) override {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            text_.append(data, static_cast<size_t>(count));
        }
        changed_.notify_all();
        return count;
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::string text_;
};

// A service that speaks each text as samples of the value 1000, 100 for each character, at
// 16 kHz, and remembers what it was asked.
class FakeService : public Synthesizer {
public:
    bool reachable = true;
    std::vector<Voice> offered = {{"ef_dora", "es-ES", "female"}, {"em_alex", "es-ES", "male"}, {"af_heart", "en-US", "female"}};
    // A text that is spoken for as long as nobody stops it.
    std::string endless = "forever";
    std::vector<Request> requests;
    std::atomic<bool> cancelled{false};
    std::atomic<bool> started{false};

    bool connect(std::string & error) override {
        if (!reachable) error = "the service is not running";
        return reachable;
    }
    std::vector<Voice> voices() override { return offered; }
    bool speak(const Request & request, const Audio & audio, std::string & error) override {
        requests.push_back(request);
        cancelled = false;
        started = true;
        if (request.text == "unspeakable") {
            error = "no model";
            return false;
        }
        if (request.text == endless) {
            const std::vector<int16_t> samples(160, 1000);
            while (!cancelled) {
                if (!audio(samples.data(), samples.size(), 16000)) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            return true;
        }
        std::vector<int16_t> samples(request.text.size() * 100, 1000);
        // Two values that the protocol has to escape: a line end and the escape itself.
        if (samples.size() >= 2) {
            samples[0] = 0x0A0A;
            samples[1] = 0x7D7D;
        }
        audio(samples.data(), samples.size(), 16000);
        return true;
    }
    void cancel() override { cancelled = true; }
};

// A module on a thread of its own, fed like the server feeds it.
struct Session {
    FakeService service;
    Pipe in_buffer;
    Output out_buffer;
    std::istream in{&in_buffer};
    std::ostream out{&out_buffer};
    Module module{service, in, out};
    std::thread thread;
    int exit_code = -1;

    Session() {
        thread = std::thread([this] { exit_code = module.run(); });
    }
    ~Session() {
        in_buffer.close();
        if (thread.joinable()) thread.join();
    }
    // Sends lines and waits for the answer that ends with `until`. What was written since.
    std::string send(const std::string & lines, const std::string & until) {
        const size_t from = out_buffer.text().size();
        in_buffer.write(lines);
        REQUIRE_MESSAGE(out_buffer.wait_for(until, from), "waiting for: " << until << "\ngot: " << out_buffer.text().substr(from));
        return out_buffer.text().substr(from);
    }
    void start() {
        CHECK(send("INIT\n", "LOADED SUCCESSFULLY\n") == "299-Universal Local TTS: 3 voices\n299 OK LOADED SUCCESSFULLY\n");
        CHECK(send("AUDIO\naudio_output_method=server\n.\n", "INITIALIZED\n") == "207 OK RECEIVING AUDIO SETTINGS\n203 OK AUDIO INITIALIZED\n");
        CHECK(send("LOGLEVEL\nlog_level=3\n.\n", "LOGLEVEL SET\n") == "207 OK RECEIVING LOGLEVEL SETTINGS\n203 OK LOGLEVEL SET\n");
    }
};

// The samples carried by the audio events in `output`, with the escaping undone.
std::vector<int16_t> samples_of(const std::string & output) {
    std::vector<int16_t> samples;
    const std::string marker = std::string("705-AUDIO") + '\0';
    size_t at = 0;
    while ((at = output.find(marker, at)) != std::string::npos) {
        at += marker.size();
        std::vector<unsigned char> bytes;
        while (at < output.size() && output[at] != '\n') {
            auto byte = static_cast<unsigned char>(output[at++]);
            if (byte == 0x7D) byte = static_cast<unsigned char>(output[at++]) ^ 0x20;
            bytes.push_back(byte);
        }
        for (size_t i = 0; i + 1 < bytes.size(); i += 2) samples.push_back(static_cast<int16_t>(bytes[i] | (bytes[i + 1] << 8)));
    }
    return samples;
}

size_t count_of(const std::string & text, const std::string & what) {
    size_t count = 0;
    for (size_t at = 0; (at = text.find(what, at)) != std::string::npos; at += what.size()) ++count;
    return count;
}

}  // namespace

TEST_CASE("speechd: a message is split at its marks, and its markup and entities are undone") {
    const auto steps = parse_ssml("<speak>Tom &amp; Jerry &lt;3.<mark name=\"__spd_1\"/> Caf&#233; &#x4e2d;<mark name='end'/>  </speak>");
    REQUIRE(steps.size() == 4);
    CHECK(steps[0].kind == Step::Kind::Text);
    CHECK(steps[0].text == "Tom & Jerry <3.");
    CHECK(steps[1].kind == Step::Kind::Mark);
    CHECK(steps[1].text == "__spd_1");
    CHECK(steps[2].text == " Caf\xC3\xA9 \xE4\xB8\xAD");
    CHECK(steps[3].text == "end");

    // Other tags go and their content stays; an ampersand that begins no entity is itself.
    CHECK(plain_text("<speak><prosody rate=\"fast\">a</prosody><break/>b &c; d & e</speak>") == "a b &c; d & e");
    CHECK(parse_ssml("<speak>  \n </speak>").empty());
    CHECK(plain_text("2 < 3 and no more") == "2 < 3 and no more");
}

TEST_CASE("speechd: rate, volume, language and voice are taken to the service's terms") {
    CHECK(speed_of_rate(0) == doctest::Approx(1.0));
    CHECK(speed_of_rate(100) == doctest::Approx(3.0));
    CHECK(speed_of_rate(-100) == doctest::Approx(1.0 / 3.0));
    CHECK(speed_of_rate(500) == doctest::Approx(3.0));
    CHECK(gain_of_volume(100) == doctest::Approx(1.0));
    CHECK(gain_of_volume(0) == doctest::Approx(0.5));
    CHECK(gain_of_volume(-100) == doctest::Approx(0.0));
    CHECK(normalize_language("es_ES.UTF-8") == "es-ES");
    CHECK(normalize_language("EN-us") == "en-US");
    CHECK(normalize_language("fr") == "fr");

    const std::vector<Voice> voices = {{"ef_dora", "es-ES", "female"}, {"em_alex", "es-ES", "male"}, {"af_heart", "en-US", "female"}};
    MessageSettings settings;
    settings.synthesis_voice = "af_heart";
    settings.language = "es";
    settings.voice_type = "male1";
    CHECK(choose_voice(voices, settings) == "af_heart");  // a named voice wins
    settings.synthesis_voice = "a voice of another module";
    CHECK(choose_voice(voices, settings) == "em_alex");
    settings.voice_type = "FEMALE2";
    settings.language = "en";
    CHECK(choose_voice(voices, settings) == "af_heart");
    settings.language = "de";
    CHECK(choose_voice(voices, settings).empty());  // the service chooses, and says if it cannot
    settings.voice_type.clear();
    settings.language = "es";
    CHECK(choose_voice(voices, settings).empty());

    // Without a voice, the service is asked for the language only as far as a voice speaks it.
    CHECK(spoken_language(voices, "es_ES.UTF-8") == "es-ES");
    CHECK(spoken_language(voices, "es") == "es");
    CHECK(spoken_language(voices, "es-MX") == "es");  // another region of a language that is spoken
    CHECK(spoken_language(voices, "EN_us") == "en-US");
    // A session without a language says "C" (Orca does), and a language nobody here speaks is
    // still read aloud, by the default voice.
    CHECK(spoken_language(voices, "C").empty());
    CHECK(spoken_language(voices, "POSIX").empty());
    CHECK(spoken_language(voices, "de-DE").empty());
    CHECK(spoken_language(voices, "").empty());
}

TEST_CASE("speechd: the server's start sequence is answered, and the voices are listed") {
    Session session;
    session.start();
    CHECK(session.send("LIST VOICES\n", "VOICE LIST SENT\n") ==
          "200-ef_dora\tes-ES\tnone\n200-em_alex\tes-ES\tnone\n200-af_heart\ten-US\tnone\n200 OK VOICE LIST SENT\n");
    CHECK(session.send("DEBUG ON /tmp/x\n", "\n") == "200 OK DEBUGGING ON\n");
    CHECK(session.send("NONSENSE\n", "\n") == "300 ERR UNKNOWN COMMAND\n");
    CHECK(session.send("QUIT\n", "\n") == "210 OK QUIT\n");
    session.thread.join();
    CHECK(session.exit_code == 0);
}

TEST_CASE("speechd: a service that cannot be reached, or has no voice, fails the start and says why") {
    {
        Session session;
        session.service.reachable = false;
        CHECK(session.send("INIT\n", "MODULE\n") == "399-Universal Local TTS: the service is not running\n399 ERR CANT INIT MODULE\n");
        const std::string refused = session.send("SPEAK\n<speak>Hello.</speak>\n.\n", "SPEAK\n");
        CHECK(refused == "202 OK RECEIVING MESSAGE\n301 ERROR CANT SPEAK\n");
    }
    {
        Session session;
        session.service.offered.clear();
        const std::string answer = session.send("INIT\n", "MODULE\n");
        CHECK(answer.find("399-Universal Local TTS: the service has no voice") == 0);
    }
}

TEST_CASE("speechd: only audio through the server is accepted") {
    Session session;
    session.send("INIT\n", "SUCCESSFULLY\n");
    const std::string answer = session.send("AUDIO\naudio_output_method=pulse\naudio_pulse_device=default\n.\n", "MODULE ERROR\n");
    CHECK(answer.find("207 OK RECEIVING AUDIO SETTINGS\n300-") == 0);
}

TEST_CASE("speechd: a message is spoken sentence by sentence, with its events in order and its audio whole") {
    Session session;
    session.start();
    CHECK(session.send("SET\nrate=100\nvolume=0\nlanguage=es\nvoice=male1\nsynthesis_voice=NULL\npitch=10\n.\n", "RECEIVED\n") ==
          "203 OK RECEIVING SETTINGS\n203 OK SETTINGS RECEIVED\n");
    const std::string output = session.send(
        "SPEAK\n<speak>Hola.<mark name=\"__spd_0\"/>\n..y adios.<mark name=\"__spd_1\"/></speak>\n.\n", "702 END\n");

    // The command is acknowledged before any event, and the events come in the order of the text.
    CHECK(output.find("202 OK RECEIVING MESSAGE\n200 OK SPEAKING\n701 BEGIN\n") == 0);
    const size_t first_mark = output.find("700-__spd_0\n700 INDEX MARK\n");
    const size_t second_mark = output.find("700-__spd_1\n700 INDEX MARK\n");
    const size_t first_audio = output.find("705-bits=16\n705-num_channels=1\n705-sample_rate=16000\n705-num_samples=500\n705-big_endian=0\n705-AUDIO");
    REQUIRE(first_mark != std::string::npos);
    REQUIRE(second_mark != std::string::npos);
    REQUIRE(first_audio != std::string::npos);
    CHECK(first_audio < first_mark);
    CHECK(first_mark < second_mark);
    CHECK(output.substr(output.size() - 8) == "702 END\n");
    CHECK(count_of(output, "702 END") == 1);
    CHECK(count_of(output, "703 STOP") == 0);

    // What the service was asked: each sentence, with the settings in its terms. The line that
    // began with a dot lost the one the server added.
    REQUIRE(session.service.requests.size() == 2);
    CHECK(session.service.requests[0].text == "Hola.");
    CHECK(session.service.requests[1].text == "\n.y adios.");
    CHECK(session.service.requests[0].voice == "em_alex");
    CHECK(session.service.requests[0].language.empty());
    CHECK(session.service.requests[0].speed == doctest::Approx(3.0));

    // The audio: every sample, at half the level, with the two awkward values intact.
    const std::vector<int16_t> samples = samples_of(output);
    REQUIRE(samples.size() == 500 + 1000);
    CHECK(samples[0] == 0x0A0A / 2);
    CHECK(samples[1] == 0x7D7D / 2);
    CHECK(samples[2] == 500);
    CHECK(samples[1499] == 500);
    CHECK(count_of(output, "705 AUDIO\n") == 2);
}

TEST_CASE("speechd: values that would break a line of the protocol are escaped in the audio") {
    Session session;
    session.start();
    session.send("SET\nvolume=100\n.\n", "RECEIVED\n");
    const std::string output = session.send("SPEAK\n<speak>abcd</speak>\n.\n", "702 END\n");
    const std::vector<int16_t> samples = samples_of(output);
    REQUIRE(samples.size() == 400);
    CHECK(samples[0] == 0x0A0A);
    CHECK(samples[1] == 0x7D7D);
    // Between the marker and the end of its line there is no line end left in the raw bytes.
    const size_t audio = output.find(std::string("705-AUDIO") + '\0');
    const size_t line_end = output.find('\n', audio);
    CHECK(output.compare(line_end, 11, "\n705 AUDIO\n") == 0);
    // Without a voice asked for, the service is given the language and chooses.
    CHECK(session.service.requests.back().voice.empty());
}

TEST_CASE("speechd: a long message is sent in several audio events") {
    Session session;
    session.start();
    const std::string text(100, 'a');  // 10 000 samples
    const std::string output = session.send("SPEAK\n<speak>" + text + "</speak>\n.\n", "702 END\n");
    CHECK(count_of(output, "705 AUDIO\n") == 3);
    CHECK(samples_of(output).size() == 10000);
}

TEST_CASE("speechd: STOP ends the message at once with one 703, and PAUSE with one 704") {
    for (const char * const command : {"STOP", "PAUSE"}) {
        Session session;
        session.start();
        const std::string begun = session.send("SPEAK\n<speak>forever<mark name=\"m\"/>never said</speak>\n.\n", "705 AUDIO\n");
        CHECK(begun.find("701 BEGIN\n") != std::string::npos);
        const std::string final_event = std::string(command) == "STOP" ? "703 STOP\n" : "704 PAUSE\n";
        const std::string rest = session.send(std::string(command) + "\n", final_event);
        CHECK(rest.substr(rest.size() - final_event.size()) == final_event);
        const std::string all = session.out_buffer.text();
        CHECK(count_of(all, "702 END") == 0);
        CHECK(count_of(all, "703 STOP") + count_of(all, "704 PAUSE") == 1);
        CHECK(count_of(all, "INDEX MARK") == 0);  // nothing after the stop
        CHECK(session.service.requests.size() == 1);

        // A second STOP with nothing being spoken is nothing, and the next message is spoken.
        session.in_buffer.write("STOP\n");
        const std::string next = session.send("SPEAK\n<speak>ok</speak>\n.\n", "702 END\n");
        CHECK(next.find("200 OK SPEAKING\n701 BEGIN\n") != std::string::npos);
        CHECK(count_of(session.out_buffer.text(), "703 STOP") + count_of(session.out_buffer.text(), "704 PAUSE") == 1);
    }
}

TEST_CASE("speechd: characters, keys and sound icons begin and end like any message") {
    Session session;
    session.start();
    session.send("CHAR\n&lt;\n.\n", "702 END\n");
    CHECK(session.service.requests.back().text == "<");
    session.send("CHAR\nspace\n.\n", "702 END\n");
    CHECK(session.service.requests.back().text == "space");
    session.send("KEY\nshift_a\n.\n", "702 END\n");
    CHECK(session.service.requests.back().text == "shift a");
    const size_t before = session.service.requests.size();
    const std::string icon = session.send("SOUND_ICON\nmessage\n.\n", "702 END\n");
    CHECK(icon == "202 OK RECEIVING MESSAGE\n200 OK SPEAKING\n701 BEGIN\n702 END\n");
    CHECK(session.service.requests.size() == before);
}

TEST_CASE("speechd: a text the service cannot speak does not leave the message without its end") {
    Session session;
    session.start();
    const std::string output = session.send("SPEAK\n<speak>unspeakable<mark name=\"a\"/>fine</speak>\n.\n", "702 END\n");
    CHECK(output.find("700-a\n700 INDEX MARK\n") != std::string::npos);
    CHECK(samples_of(output).size() == 400);
}

TEST_CASE("speechd: the end of the input while speaking stops the message and ends the module") {
    Session session;
    session.start();
    session.send("SPEAK\n<speak>forever</speak>\n.\n", "705 AUDIO\n");
    session.in_buffer.close();
    session.thread.join();
    CHECK(session.exit_code == 0);
    CHECK(session.service.cancelled);
}
