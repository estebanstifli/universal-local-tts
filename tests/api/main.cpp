#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include "utts/core/log.h"

int main(int argc, char ** argv) {
    // The tests provoke failures on purpose; their log lines would only be noise.
    utts::log::set_level(utts::log::Level::Off);
    doctest::Context context(argc, argv);
    return context.run();
}
