// The `git` and `gh` of the SDD archive row on Windows, where a shell script cannot stand in:
// QProcess starts only an .exe by its bare name. The test copies this program under both names.
//
// gh: `pr view` prints the file named by SDD_FIXTURE_PR; anything else fails.
// git: `fetch` moves the requested ref from the repository itself, so nothing reaches the
// network; anything else goes to the git named by SDD_FIXTURE_GIT with its arguments untouched.

#include <windows.h>

#include <string>

namespace {

std::wstring environment(const wchar_t* name) {
    std::wstring value(32768, L'\0');
    value.resize(GetEnvironmentVariableW(name, value.data(), static_cast<DWORD>(value.size())));
    return value;
}

// The command line after the program's own name, quoted exactly as the caller wrote it.
std::wstring arguments() {
    const wchar_t* next = GetCommandLineW();
    bool quoted = false;
    for (; *next != L'\0' && (quoted || (*next != L' ' && *next != L'\t')); ++next)
        if (*next == L'"')
            quoted = !quoted;
    return next;
}

int run(const std::wstring& program, const std::wstring& tail) {
    std::wstring line = L"\"" + program + L"\"" + tail;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr,
                        &startup, &process))
        return 127;
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD code = 127;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return static_cast<int>(code);
}

int print(const std::wstring& path) {
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return 1;
    char buffer[4096];
    DWORD read = 0;
    DWORD written = 0;
    int code = 0;
    while (code == 0 && ReadFile(file, buffer, sizeof(buffer), &read, nullptr) && read > 0)
        if (!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), buffer, read, &written, nullptr))
            code = 1;
    CloseHandle(file);
    return code;
}

} // namespace

int wmain(int argc, wchar_t* argv[]) {
    std::wstring name(32768, L'\0');
    name.resize(GetModuleFileNameW(nullptr, name.data(), static_cast<DWORD>(name.size())));
    name = name.substr(name.find_last_of(L"\\/") + 1);
    const std::wstring first = argc > 1 ? argv[1] : L"";
    if (_wcsicmp(name.c_str(), L"gh.exe") == 0) {
        const bool view = first == L"pr" && argc > 2 && std::wstring(argv[2]) == L"view";
        return view ? print(environment(L"SDD_FIXTURE_PR")) : 1;
    }
    const std::wstring git = environment(L"SDD_FIXTURE_GIT");
    if (first == L"fetch")
        return run(git, L" fetch --quiet --no-write-fetch-head . \"" +
                            std::wstring(argv[argc - 1]) + L"\"");
    return run(git, arguments());
}
