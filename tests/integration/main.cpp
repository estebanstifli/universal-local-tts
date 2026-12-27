#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include <cstdio>

#include "support.h"
#include "utts/core/log.h"

int main(int argc, char ** argv) {
    utts::log::set_level(utts::log::Level::Warn);
    if (!utts::test::models_available()) {
        std::printf("NOTE: model weights not found in '%s'.\n"
                    "      Tests that need them are SKIPPED. Run scripts/fetch_model.py, or set\n"
                    "      UTTS_TEST_MODELS_DIR to a models directory that contains\n"
                    "      Kokoro-82M-GGUF/kokoro-82m-q8_0.gguf, to run them.\n",
                    utts::test::models_dir().string().c_str());
    }
    if (utts::test::backend() != "cpu") std::printf("NOTE: the models are asked to run on '%s'.\n", utts::test::backend().c_str());
    doctest::Context context(argc, argv);
    return context.run();
}
