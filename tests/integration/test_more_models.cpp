// The catalog's other models, with the real engine. Each test runs when its model is installed in
// the models directory of the tests and says so when it is not.

#include <doctest/doctest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "support.h"
#include "utts/core/inference/engine.h"

using namespace utts;

namespace {

std::unique_ptr<TtsService> make_service() {
    ServiceConfig config;
    config.idle_unload_seconds = 0;
    return std::make_unique<TtsService>(make_audiocpp_engine(), test::load_catalog(), std::move(config));
}

// The model, or nothing with a note in the test's output when it is not installed.
std::shared_ptr<const ModelInfo> installed(TtsService & service, const std::string & id) {
    const auto model = service.catalog().find_model(id);
    INFO("the catalog should have the model ", id);
    REQUIRE(model);
    if (!model->installed) {
        MESSAGE("skipped: ", id, " is not installed in ", platform::utf8_from_path(test::models_dir()));
        return nullptr;
    }
    return model;
}

test::Spoken say(TtsService & service, const std::string & model, const std::string & voice, const std::string & text,
                 float speed = 1.0f, const std::string & language = {}) {
    SynthesisRequest request;
    request.text = text;
    request.model = model;
    request.voice = voice;
    request.language = language;
    request.speed = speed;
    request.seed = 1234;
    return test::collect(*service.submit(request));
}

void check_is_speech(const test::Spoken & spoken, int sample_rate, double min_seconds, double max_seconds) {
    REQUIRE(spoken.finished);
    CHECK_MESSAGE(spoken.error == ErrorCode::Ok, spoken.message);
    CHECK(spoken.format.sample_rate == sample_rate);
    CHECK(spoken.format.channels == 1);
    CHECK(spoken.seconds() >= min_seconds);
    CHECK(spoken.seconds() <= max_seconds);
    CHECK(spoken.rms() > 0.01);
    CHECK(spoken.clipped_fraction() < 0.01);
}

const char * const kEnglish = "The weather is nice today, so we are going for a walk in the park.";

// Numbers, symbols, abbreviations, an address and a sentence with nowhere to cut it: what made
// Kokoro refuse chunks before the service learned to split them.
const char * const kAwkward =
    "In 2026 the committee met 14 times and approved 3,250 requests out of 4,981, which is 65.2 percent. "
    "Call 555-0199 before 18:30 on 12/31 for details! Dr. Smith, of 221B Baker St., said: yes; it is. "
    "Costs: 10 + 20 = 30, i.e. 30 EUR (approx. 33 USD) at https://example.org/a?b=1&c=2. "
    "Finally, a long sentence without any pause at all that keeps going and going so that the chunker has to find "
    "somewhere to cut it even though there is no punctuation to help it decide where that place should be.";

void check_speed_and_long_text(TtsService & service, const ModelInfo & model, const std::string & voice) {
    const test::Spoken slow = say(service, model.id, voice, kEnglish, 0.75f);
    const test::Spoken normal = say(service, model.id, voice, kEnglish, 1.0f);
    const test::Spoken fast = say(service, model.id, voice, kEnglish, 1.5f);
    check_is_speech(normal, model.sample_rate, 1.5, 12.0);
    check_is_speech(fast, model.sample_rate, 1.0, 12.0);
    check_is_speech(slow, model.sample_rate, 1.5, 16.0);
    MESSAGE(model.id, " at 0.75x ", slow.seconds(), " s, 1.0x ", normal.seconds(), " s, 1.5x ", fast.seconds(), " s");
    CHECK(fast.seconds() < normal.seconds() * 0.85);
    CHECK(slow.seconds() > normal.seconds() * 1.15);

    const test::Spoken awkward = say(service, model.id, voice, kAwkward);
    check_is_speech(awkward, model.sample_rate, 20.0, 90.0);
    CHECK(awkward.segments.size() >= 3);
    MESSAGE(model.id, " read the awkward paragraph in ", awkward.segments.size(), " segments, ", awkward.seconds(),
            " s of audio, RTF ", awkward.stats.rtf);
    test::save(awkward, model.id + "-awkward");
}

}  // namespace

TEST_CASE("Supertonic 3 speaks every language the catalog lists") {
    struct Sample {
        const char * language;
        const char * text;
    };
    const Sample samples[] = {
        {"en", "The weather is nice today, so we are going for a walk in the park."},
        {"ko", "오늘은 날씨가 좋아서 공원으로 산책을 갑니다."},
        {"ja", "今日は天気がいいので、公園へ散歩に行きます。"},
        {"ar", "الطقس جميل اليوم، لذلك سنذهب للتنزه في الحديقة."},
        {"bg", "Днес времето е хубаво, затова отиваме на разходка в парка."},
        {"cs", "Dnes je hezké počasí, a proto jdeme na procházku do parku."},
        {"da", "Vejret er godt i dag, så vi går en tur i parken."},
        {"de", "Das Wetter ist heute schön, deshalb gehen wir im Park spazieren."},
        {"el", "Ο καιρός είναι ωραίος σήμερα, γι' αυτό πάμε μια βόλτα στο πάρκο."},
        {"es", "Hoy hace buen tiempo, así que vamos a dar un paseo por el parque."},
        {"et", "Täna on ilus ilm, seega läheme parki jalutama."},
        {"fi", "Tänään on kaunis sää, joten menemme kävelylle puistoon."},
        {"fr", "Il fait beau aujourd'hui, alors nous allons nous promener dans le parc."},
        {"hi", "आज मौसम अच्छा है, इसलिए हम पार्क में टहलने जा रहे हैं।"},
        {"hr", "Danas je lijepo vrijeme, pa idemo u šetnju parkom."},
        {"hu", "Ma szép az idő, ezért sétálni megyünk a parkba."},
        {"id", "Cuaca hari ini cerah, jadi kami pergi berjalan-jalan di taman."},
        {"it", "Oggi il tempo è bello, quindi andiamo a fare una passeggiata nel parco."},
        {"lt", "Šiandien gražus oras, todėl einame pasivaikščioti į parką."},
        {"lv", "Šodien ir jauks laiks, tāpēc mēs ejam pastaigāties uz parku."},
        {"nl", "Het is vandaag mooi weer, dus we gaan wandelen in het park."},
        {"pl", "Dziś jest ładna pogoda, więc idziemy na spacer do parku."},
        {"pt", "Hoje o tempo está bom, por isso vamos dar um passeio no parque."},
        {"ro", "Astăzi vremea este frumoasă, așa că mergem la o plimbare în parc."},
        {"ru", "Сегодня хорошая погода, поэтому мы идём гулять в парк."},
        {"sk", "Dnes je pekné počasie, preto ideme na prechádzku do parku."},
        {"sl", "Danes je lepo vreme, zato gremo na sprehod v park."},
        {"sv", "Det är fint väder i dag, så vi går en promenad i parken."},
        {"tr", "Bugün hava güzel, bu yüzden parkta yürüyüşe çıkıyoruz."},
        {"uk", "Сьогодні гарна погода, тому ми йдемо гуляти в парк."},
        {"vi", "Hôm nay thời tiết đẹp nên chúng tôi đi dạo trong công viên."},
    };
    auto service = make_service();
    const auto model = installed(*service, "supertonic-3");
    if (!model) return;

    // The test must cover exactly what the catalog advertises.
    std::vector<std::string> covered;
    for (const Sample & sample : samples) covered.emplace_back(sample.language);
    std::sort(covered.begin(), covered.end());
    CHECK(covered == model->languages);

    for (const Sample & sample : samples) {
        CAPTURE(sample.language);
        // A voice that is listed for the language, asked for by the id clients see.
        const test::Spoken spoken = say(*service, "", std::string(sample.language) + "-F1", sample.text);
        check_is_speech(spoken, 44100, 1.5, 12.0);
        MESSAGE("supertonic-3 ", std::string(sample.language), "-F1: ", spoken.seconds(), " s, rms ", spoken.rms());
        if (std::string(sample.language) == "es" || std::string(sample.language) == "en") {
            test::save(spoken, std::string("supertonic-") + sample.language);
        }
    }
    CHECK(service->metrics().model_loads == 1);
}

TEST_CASE("each of Supertonic 3's ten voices speaks, by its own name too") {
    auto service = make_service();
    const auto model = installed(*service, "supertonic-3");
    if (!model) return;
    for (const char * preset : {"M1", "M2", "M3", "M4", "M5", "F1", "F2", "F3", "F4", "F5"}) {
        CAPTURE(preset);
        const test::Spoken spanish = say(*service, "supertonic-3", std::string("es-") + preset, "Hola, esta es una prueba.");
        check_is_speech(spanish, 44100, 0.8, 8.0);
        // The engine's own name for the voice is English unless a language comes with it.
        const test::Spoken german = say(*service, "supertonic-3", preset, "Hallo, das ist ein Test.", 1.0f, "de");
        check_is_speech(german, 44100, 0.8, 8.0);
    }
}

TEST_CASE("Supertonic 3 follows the speed and reads an awkward paragraph") {
    auto service = make_service();
    const auto model = installed(*service, "supertonic-3");
    if (!model) return;
    check_speed_and_long_text(*service, *model, "en-M1");
}

TEST_CASE("each of KittenTTS Mini's eight voices speaks") {
    auto service = make_service();
    const auto model = installed(*service, "kitten-mini");
    if (!model) return;
    REQUIRE(model->voices.size() == 8);
    for (const VoiceInfo & voice : model->voices) {
        CAPTURE(voice.id);
        const test::Spoken spoken = say(*service, "kitten-mini", voice.id, kEnglish);
        check_is_speech(spoken, 24000, 1.5, 12.0);
        MESSAGE("kitten-mini ", voice.id, ": ", spoken.seconds(), " s, rms ", spoken.rms());
    }
    // It takes no language: one that comes with the request does not reach the engine.
    check_is_speech(say(*service, "kitten-mini", "Leo", kEnglish, 1.0f, "en-GB"), 24000, 1.5, 12.0);
    CHECK(service->metrics().model_loads == 1);
}

TEST_CASE("KittenTTS Mini follows the speed and reads an awkward paragraph") {
    auto service = make_service();
    const auto model = installed(*service, "kitten-mini");
    if (!model) return;
    check_speed_and_long_text(*service, *model, "Leo");
}

TEST_CASE("Phonon 31m speaks, follows the speed and reads an awkward paragraph") {
    auto service = make_service();
    const auto model = installed(*service, "phonon-31m-en");
    if (!model) return;
    const test::Spoken spoken = say(*service, "phonon-31m-en", "", kEnglish);
    check_is_speech(spoken, 24000, 1.5, 12.0);
    test::save(spoken, "phonon-en");
    CHECK(spoken.stats.voice == "phonon-default");
    check_speed_and_long_text(*service, *model, "phonon-default");
}

TEST_CASE("the service changes from one model to another and back") {
    auto service = make_service();
    std::vector<std::string> ids;
    for (const auto & model : service->catalog().models()) {
        if (model->installed) ids.push_back(model->id);
    }
    if (ids.size() < 2) {
        MESSAGE("skipped: fewer than two models are installed");
        return;
    }
    // One model is resident at a time by default, so every change unloads the one before.
    for (int round = 0; round < 2; ++round) {
        for (const std::string & id : ids) {
            CAPTURE(id);
            const test::Spoken spoken = say(*service, id, "", "One model after another.");
            REQUIRE(spoken.finished);
            CHECK_MESSAGE(spoken.error == ErrorCode::Ok, spoken.message);
            CHECK(spoken.rms() > 0.01);
            CHECK(service->loaded_models().size() == 1);
        }
    }
    CHECK(service->metrics().model_loads == 2 * ids.size());
}
