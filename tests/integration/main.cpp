#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include <cstdio>

#include "support.h"
#include "utts/core/log.h"

namespace {

// Says which test case is starting, at once. These tests run the real engine, and when it takes
// the program down nothing else tells where: what was printed and not yet written is lost with
// it, and a fault on a thread of the service is not one the test framework can report.
struct Progress : doctest::IReporter {
    explicit Progress(const doctest::ContextOptions &) {}
    void report_query(const doctest::QueryData &) override {}
    void test_run_start() override {}
    void test_run_end(const doctest::TestRunStats &) override {}
    void test_case_start(const doctest::TestCaseData & test) override {
        std::fprintf(stderr, "starting: %s\n", test.m_name);
        std::fflush(stderr);
    }
    void test_case_reenter(const doctest::TestCaseData &) override {}
    void test_case_end(const doctest::CurrentTestCaseStats &) override {}
    void test_case_exception(const doctest::TestCaseException &) override {}
    void subcase_start(const doctest::SubcaseSignature &) override {}
    void subcase_end() override {}
    void log_assert(const doctest::AssertData &) override {}
    void log_message(const doctest::MessageData &) override {}
    void test_case_skipped(const doctest::TestCaseData &) override {}
};

}  // namespace

REGISTER_LISTENER("progress", 1, Progress);

int main(int argc, char ** argv) {
    // Written as it is printed, for the same reason.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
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
