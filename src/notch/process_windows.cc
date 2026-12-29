#include "notch/process.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <filesystem>
#include <future>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "notch/process_support.h"
#include "notch/process_windows_support.h"

namespace notch {
namespace {

// How much of a program's output is read at a time.
constexpr std::size_t kReadSize = 16 * 1024;

// Whether notch got a Ctrl-C or Ctrl-Break since the last InterruptGuard was made.
constinit std::atomic<bool> got_interrupt{false};

// Keeps notch alive through Ctrl-C and Ctrl-Break, and notes them: the Step, which
// shares the console, receives them and decides.
BOOL WINAPI noteInterrupt(DWORD type) {
    if (type != CTRL_C_EVENT && type != CTRL_BREAK_EVENT) return FALSE;

    got_interrupt = true;
    return TRUE;
}

// Installs noteInterrupt until it stops or goes out of scope.
class InterruptGuard {
public:
    InterruptGuard() {
        got_interrupt = false;
        installed_ = SetConsoleCtrlHandler(noteInterrupt, TRUE) != FALSE;
    }

    InterruptGuard(const InterruptGuard &) = delete;
    InterruptGuard &operator=(const InterruptGuard &) = delete;

    ~InterruptGuard() { stop(); }

    // Removes the handler, and returns whether it noted a key press. Windows runs the
    // handler in a thread of its own, so the Step can end by a key press just before
    // that is noted here. Such a press is missed. This doesn't wait for it, since the
    // Step then mostly ends as kInterrupted anyway.
    bool stop() {
        if (installed_) {
            installed_ = false;
            SetConsoleCtrlHandler(noteInterrupt, FALSE);
        }

        return got_interrupt;
    }

private:
    bool installed_ = false;
};

// The value of the environment variable name, or empty when it is not set.
std::wstring environmentVariable(const wchar_t *name) {
    std::wstring value;
    DWORD size = GetEnvironmentVariableW(name, nullptr, 0);

    while (size > 0) {
        value.resize(size);
        const DWORD written = GetEnvironmentVariableW(name, value.data(), size);
        if (written < size) {
            value.resize(written);
            return value;
        }
        size = written;
    }

    return {};
}

// A pipe whose write end a started program inherits, and whose read end stays
// with notch. Throws StepStartError when it can't be made.
Pipe makeOutputPipe() {
    HANDLE read_end = nullptr;
    HANDLE write_end = nullptr;
    if (CreatePipe(&read_end, &write_end, nullptr, 0) == FALSE) throw StepStartError("cannot create a pipe: " + errorText(GetLastError()));

    Pipe pipe{Handle(read_end), Handle(write_end)};
    if (SetHandleInformation(write_end, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT) == FALSE) {
        throw StepStartError("cannot create a pipe: " + errorText(GetLastError()));
    }

    return pipe;
}

// The NUL device, which reads as an empty file, for a started program to
// inherit. Throws StepStartError when it can't be opened.
Handle openEmptyInput() {
    SECURITY_ATTRIBUTES inheritable{};
    inheritable.nLength = static_cast<DWORD>(sizeof(inheritable));
    inheritable.bInheritHandle = TRUE;

    Handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inheritable, OPEN_EXISTING, 0, nullptr));
    if (input.get() == INVALID_HANDLE_VALUE) throw StepStartError("cannot open NUL: " + errorText(GetLastError()));

    return input;
}

// Everything written to pipe until its last write end closes. Takes the pipe,
// so a failure closes it and the writer can't block on it. Throws
// StepStartError when it can't be read.
std::string readToEnd(Handle pipe) {
    std::string output;
    std::array<char, kReadSize> buffer;

    while (true) {
        DWORD count = 0;
        if (ReadFile(pipe.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr) == FALSE) {
            const DWORD error = GetLastError();
            if (error == ERROR_BROKEN_PIPE) return output;

            throw StepStartError("cannot read a program's output: " + errorText(error));
        }

        output.append(buffer.data(), count);
    }
}

// Runs readToEnd on a second thread. Throws StepStartError when the thread
// can't be started.
std::future<std::string> readToEndInBackground(Handle pipe) {
    try {
        return std::async(std::launch::async, readToEnd, std::move(pipe));
    } catch (const std::system_error &error) {
        throw StepStartError(std::string("cannot start a thread: ") + error.what());
    }
}

}  // namespace

Shell findShell() {
    const std::optional<std::filesystem::path> sh = findOnPath("sh");
    if (sh) return Shell{ShellKind::kSh, *sh};

    const UINT size = GetSystemDirectoryW(nullptr, 0);
    std::wstring folder(size, L'\0');
    const UINT written = size == 0 ? 0 : GetSystemDirectoryW(folder.data(), size);
    if (written == 0 || written >= size) throw StepStartError("cannot find the Windows system folder: " + errorText(GetLastError()));

    folder.resize(written);
    return Shell{ShellKind::kCmd, std::filesystem::path(folder) / L"cmd.exe"};
}

StepResult runStep(const Shell &shell, std::string_view step, const std::filesystem::path &cwd,
                   const std::map<std::string, std::string> &env) {
    std::wstring command_line = widen(windowsCommandLine(shell, step));
    std::wstring environment = environmentBlock(env);
    const std::filesystem::path directory = std::filesystem::path(cwd).make_preferred();

    STARTUPINFOW startup{};
    startup.cb = static_cast<DWORD>(sizeof(startup));
    PROCESS_INFORMATION process{};

    InterruptGuard interrupt_guard;

    const BOOL started = CreateProcessW(shell.program.c_str(), command_line.data(), nullptr, nullptr, TRUE,
                                        CREATE_UNICODE_ENVIRONMENT, environment.data(),
                                        directory.empty() ? nullptr : directory.c_str(), &startup, &process);
    if (started == FALSE) throw StepStartError(startFailure(GetLastError(), directory));

    const Handle process_handle(process.hProcess);
    const Handle thread_handle(process.hThread);

    if (WaitForSingleObject(process_handle.get(), INFINITE) != WAIT_OBJECT_0) {
        throw StepStartError("cannot wait for a step: " + errorText(GetLastError()));
    }

    DWORD exit_code = 0;
    if (GetExitCodeProcess(process_handle.get(), &exit_code) == FALSE) {
        throw StepStartError("cannot read a step's exit code: " + errorText(GetLastError()));
    }

    StepResult result = stepResult(exit_code);
    result.notch_interrupted = interrupt_guard.stop();

    return result;
}

void endNotchByQuit() {
    ExitProcess(1);
}

std::optional<std::filesystem::path> findOnPath(std::string_view name) {
    const std::wstring file_name = widen(name) + L".exe";
    const std::wstring path = environmentVariable(L"PATH");

    std::size_t start = 0;
    while (start <= path.size()) {
        std::size_t end = path.find(L';', start);
        if (end == std::wstring::npos) {
            end = path.size();
        }

        std::wstring_view entry = std::wstring_view(path).substr(start, end - start);
        if (entry.size() >= 2 && entry.front() == L'"' && entry.back() == L'"') {
            entry = entry.substr(1, entry.size() - 2);
        }
        start = end + 1;

        if (entry.empty()) continue;

        const std::filesystem::path candidate = std::filesystem::path(entry) / file_name;
        std::error_code status;
        if (!std::filesystem::is_regular_file(candidate, status)) continue;

        const std::filesystem::path program = std::filesystem::absolute(candidate, status);
        return status ? candidate : program;
    }

    return std::nullopt;
}

CapturedResult runCaptured(const std::filesystem::path &program, std::span<const std::string> args,
                           const std::filesystem::path &cwd) {
    std::wstring command_line = widen(windowsCommandLine(program, args));
    const std::filesystem::path directory = std::filesystem::path(cwd).make_preferred();

    Handle input = openEmptyInput();
    Pipe out = makeOutputPipe();
    Pipe err = makeOutputPipe();

    STARTUPINFOW startup{};
    startup.cb = static_cast<DWORD>(sizeof(startup));
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = input.get();
    startup.hStdOutput = out.write.get();
    startup.hStdError = err.write.get();
    PROCESS_INFORMATION process{};

    const BOOL started = CreateProcessW(program.c_str(), command_line.data(), nullptr, nullptr, TRUE, 0, nullptr,
                                        directory.empty() ? nullptr : directory.c_str(), &startup, &process);
    if (started == FALSE) throw StepStartError(startFailure(GetLastError(), directory));

    const Handle process_handle(process.hProcess);
    const Handle thread_handle(process.hThread);

    // The pipes only end once every write end is closed, notch's own included.
    input.close();
    out.write.close();
    err.write.close();

    // Both at once: the program blocks when either pipe fills up.
    std::future<std::string> err_text = readToEndInBackground(std::move(err.read));
    CapturedResult result{};
    result.out = readToEnd(std::move(out.read));
    result.err = err_text.get();

    if (WaitForSingleObject(process_handle.get(), INFINITE) != WAIT_OBJECT_0) {
        throw StepStartError("cannot wait for a program: " + errorText(GetLastError()));
    }

    DWORD exit_code = 0;
    if (GetExitCodeProcess(process_handle.get(), &exit_code) == FALSE) {
        throw StepStartError("cannot read a program's exit code: " + errorText(GetLastError()));
    }
    result.exit_code = static_cast<int>(exit_code);

    return result;
}

}  // namespace notch
