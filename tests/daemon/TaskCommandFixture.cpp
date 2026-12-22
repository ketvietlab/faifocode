// The command a managed process job runs in the Windows tests (TaskCommands.h): Windows has no
// /bin/sh, sleep or printf. Each argument pair or single is one step, run in order:
//
//   print <text>       write <text> to stdout, without a newline
//   sleep <seconds>    wait; fractions are allowed
//   write <file> <text> create <file> in the working directory
//   append <file> <text> add <text> to <file>
//   wait-for <file>    wait until <file> exists
//   exit <code>        stop with <code>
//
// No step exits 0. An unknown step exits 1, so the program also stands in for an executor that
// dies before it reports anything.
#include <chrono>
#include <cstdio>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <thread>

namespace {
std::string utf8(const std::wstring& text) {
    const auto bytes = std::filesystem::path(text).u8string();
    return {bytes.begin(), bytes.end()};
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    for (int i = 1; i < argc; ++i) {
        const std::wstring step = argv[i];
        const auto left = argc - i - 1;
        if (step == L"print" && left >= 1) {
            const auto text = utf8(argv[++i]);
            std::fwrite(text.data(), 1, text.size(), stdout);
            std::fflush(stdout);
        } else if (step == L"sleep" && left >= 1) {
            const auto seconds = std::wcstod(argv[++i], nullptr);
            std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
        } else if ((step == L"write" || step == L"append") && left >= 2) {
            const std::filesystem::path path = argv[++i];
            std::ofstream file(path, std::ios::binary |
                                         (step == L"append" ? std::ios::app : std::ios::trunc));
            if (!(file << utf8(argv[++i])))
                return 1;
        } else if (step == L"wait-for" && left >= 1) {
            const std::filesystem::path path = argv[++i];
            std::error_code error;
            while (!std::filesystem::exists(path, error))
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
        } else if (step == L"exit" && left >= 1) {
            return static_cast<int>(std::wcstol(argv[++i], nullptr, 10));
        } else {
            return 1;
        }
    }
    return 0;
}
