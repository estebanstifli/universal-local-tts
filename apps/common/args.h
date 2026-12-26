#pragma once

// Command-line helpers shared by the executables.

#include <filesystem>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>

#include <shellapi.h>
#endif

namespace utts::apps {

// The process arguments as UTF-8, without the program name. On Windows `argv` is in the ANSI code
// page and loses characters, so the wide command line is used instead.
inline std::vector<std::string> utf8_args(int argc, char ** argv) {
    std::vector<std::string> args;
#ifdef _WIN32
    (void)argc;
    (void)argv;
    int count = 0;
    LPWSTR * wide = CommandLineToArgvW(GetCommandLineW(), &count);
    if (wide) {
        for (int i = 1; i < count; ++i) {
            const int size = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, nullptr, 0, nullptr, nullptr);
            std::string value(static_cast<size_t>(size > 0 ? size - 1 : 0), '\0');
            if (size > 1) WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, value.data(), size, nullptr, nullptr);
            args.push_back(std::move(value));
        }
        LocalFree(wide);
    }
    // Make printf of UTF-8 text show correctly in the console.
    SetConsoleOutputCP(CP_UTF8);
#else
    for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
#endif
    return args;
}

// A filesystem path from UTF-8 text, whatever the platform's native encoding.
inline std::filesystem::path utf8_path(const std::string & text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

// Sequential reader over the arguments.
class ArgReader {
public:
    explicit ArgReader(std::vector<std::string> args) : args_(std::move(args)) {}
    bool done() const { return index_ >= args_.size(); }
    const std::string & peek() const { return args_[index_]; }
    std::string next() { return args_[index_++]; }
    // The value of an option: the next argument. Sets `ok` to false when it is missing.
    std::string value(bool & ok) {
        if (done()) {
            ok = false;
            return {};
        }
        return next();
    }

private:
    std::vector<std::string> args_;
    size_t index_ = 0;
};

}  // namespace utts::apps
