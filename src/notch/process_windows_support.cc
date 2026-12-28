#include "notch/process_windows_support.h"

#include <algorithm>
#include <cstddef>
#include <cwchar>
#include <limits>
#include <memory>
#include <system_error>
#include <vector>

#include "notch/process_support.h"

namespace notch {
namespace {

struct LocalDeleter {
    void operator()(wchar_t *memory) const { LocalFree(memory); }
};

struct EnvironmentStringsDeleter {
    void operator()(wchar_t *block) const { FreeEnvironmentStringsW(block); }
};

// text, converted from UTF-16 to UTF-8. Unpaired surrogates become U+FFFD.
std::string narrow(std::wstring_view text) {
    if (text.empty()) return {};
    if (text.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) return {};

    const int size = static_cast<int>(text.size());
    const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), size, nullptr, 0, nullptr, nullptr);
    if (length <= 0) return {};

    std::string utf8(static_cast<std::size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), size, utf8.data(), length, nullptr, nullptr);
    return utf8;
}

// notch's own environment, as "NAME=value" entries in UTF-8.
std::vector<std::string> currentEnvironment() {
    const std::unique_ptr<wchar_t, EnvironmentStringsDeleter> block(GetEnvironmentStringsW());
    if (block == nullptr) throw StepStartError("cannot read the environment: " + errorText(GetLastError()));

    std::vector<std::string> entries;
    for (const wchar_t *entry = block.get(); *entry != L'\0'; entry += std::wcslen(entry) + 1) {
        entries.push_back(narrow(entry));
    }

    return entries;
}

// The name of a "NAME=value" entry. A leading '=' belongs to the name, as in
// "=C:=C:\".
std::wstring_view variableName(std::wstring_view entry) {
    return entry.substr(0, entry.find(L'=', 1));
}

// Windows wants an environment block sorted by name, ignoring case.
bool nameLess(const std::wstring &a, const std::wstring &b) {
    const std::wstring_view name_a = variableName(a);
    const std::wstring_view name_b = variableName(b);

    return CompareStringOrdinal(name_a.data(), static_cast<int>(name_a.size()), name_b.data(), static_cast<int>(name_b.size()), TRUE) == CSTR_LESS_THAN;
}

}  // namespace

std::wstring widen(std::string_view text) {
    if (text.empty()) return {};
    if (text.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) throw StepStartError("text too long for Windows");

    const int size = static_cast<int>(text.size());
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), size, nullptr, 0);
    if (length <= 0) throw StepStartError("invalid UTF-8 in a step, argument, cwd or env");

    std::wstring wide(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), size, wide.data(), length);
    return wide;
}

std::string errorText(DWORD error) {
    wchar_t *buffer = nullptr;
    const DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                        nullptr, error, 0, reinterpret_cast<wchar_t *>(&buffer), 0, nullptr);
    const std::unique_ptr<wchar_t, LocalDeleter> owner(buffer);
    if (length == 0 || buffer == nullptr) return "Windows error " + std::to_string(error);

    std::wstring_view text(buffer, length);
    while (!text.empty() && (text.back() == L'\n' || text.back() == L'\r' || text.back() == L' ')) {
        text.remove_suffix(1);
    }

    return narrow(text);
}

std::wstring environmentBlock(const std::map<std::string, std::string> &env) {
    std::vector<std::wstring> entries;
    for (const std::string &entry : mergeEnvironment(currentEnvironment(), env, true)) {
        entries.push_back(widen(entry));
    }

    std::stable_sort(entries.begin(), entries.end(), nameLess);

    std::wstring block;
    for (const std::wstring &entry : entries) {
        block += entry;
        block += L'\0';
    }
    if (entries.empty()) {
        block += L'\0';
    }
    block += L'\0';

    return block;
}

std::string startFailure(DWORD error, const std::filesystem::path &cwd) {
    const std::string reason = errorText(error);

    std::error_code status;
    if (!cwd.empty() && !std::filesystem::is_directory(cwd, status)) return narrow(cwd.native()) + ": " + reason;

    return reason;
}

StepResult stepResult(DWORD exit_code) {
    if (exit_code == kControlCExit) return StepResult{StepResult::End::kInterrupted, 0};

    return StepResult{StepResult::End::kExited, static_cast<int>(exit_code)};
}

}  // namespace notch
