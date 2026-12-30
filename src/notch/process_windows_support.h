#ifndef NOTCH_PROCESS_WINDOWS_SUPPORT_H_
#define NOTCH_PROCESS_WINDOWS_SUPPORT_H_

// Internal to notch_core: helpers that both Windows process implementations,
// process_windows.cc and process_group_windows.cc, use.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <utility>

#include "notch/process.h"

namespace notch {

// The exit code of a console process ended by Ctrl-C or Ctrl-Break.
constexpr DWORD kControlCExit = 0xC000013A;

// Owns a kernel handle, and closes it when it goes out of scope.
class Handle {
public:
    // Takes ownership of handle. nullptr and INVALID_HANDLE_VALUE stand for none.
    explicit Handle(HANDLE handle)
        : handle_(handle) {}

    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;

    Handle(Handle &&other) noexcept
        : handle_(std::exchange(other.handle_, nullptr)) {}

    Handle &operator=(Handle &&) = delete;

    ~Handle() { close(); }

    // The handle, or nullptr once it is closed or moved from.
    HANDLE get() const { return handle_; }

    // Closes the handle. Does nothing when there is none.
    void close() {
        if (handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE) {
            CloseHandle(handle_);
        }
        handle_ = nullptr;
    }

private:
    HANDLE handle_;
};

// Both ends of an anonymous pipe.
struct Pipe {
    Handle read;
    Handle write;
};

// text, converted from UTF-8 to UTF-16. Throws StepStartError when text is
// not valid UTF-8.
std::wstring widen(std::string_view text);

// The system's message for error, in UTF-8, without its trailing line break.
std::string errorText(DWORD error);

// The UTF-16 environment block for a Step: notch's environment with env
// merged over it, sorted, each entry ended by a null and the block by
// another. Throws StepStartError when notch's environment can't be read or
// env is not valid UTF-8.
std::wstring environmentBlock(const std::map<std::string, std::string> &env);

// The reason CreateProcessW failed with error, naming cwd when it is not a
// folder.
std::string startFailure(DWORD error, const std::filesystem::path &cwd);

// How a Step ended whose Shell has exit_code: interrupted when that is the
// code of a console process ended by Ctrl-C or Ctrl-Break.
StepResult stepResult(DWORD exit_code);

}  // namespace notch

#endif  // NOTCH_PROCESS_WINDOWS_SUPPORT_H_
