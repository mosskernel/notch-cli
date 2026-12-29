#include "notch/process.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "notch/process_posix_support.h"
#include "notch/process_support.h"

extern char **environ;

namespace notch {
namespace {

// Whether notch got a SIGINT, or a SIGQUIT, since the last InterruptGuard was made.
std::atomic<bool> got_interrupt{false};
std::atomic<bool> got_quit{false};
static_assert(std::atomic<bool>::is_always_lock_free, "the signal handler writes them");

void noteSignal(int signal) {
    (signal == SIGINT ? got_interrupt : got_quit) = true;
}

// Keeps notch alive through SIGINT and SIGQUIT, and notes them. Restores the actions
// they had before when it stops or goes out of scope.
class InterruptGuard {
public:
    InterruptGuard() {
        got_interrupt = false;
        got_quit = false;

        struct sigaction note{};
        note.sa_handler = noteSignal;
        note.sa_flags = SA_RESTART;
        sigemptyset(&note.sa_mask);
        sigaction(SIGINT, &note, &old_int_);
        sigaction(SIGQUIT, &note, &old_quit_);
    }

    InterruptGuard(const InterruptGuard &) = delete;
    InterruptGuard &operator=(const InterruptGuard &) = delete;

    ~InterruptGuard() { stop(); }

    // Restores the old actions. Read got_interrupt and got_quit only after this, so that
    // no signal is caught without being reported.
    void stop() {
        if (stopped_) return;

        stopped_ = true;
        sigaction(SIGINT, &old_int_, nullptr);
        sigaction(SIGQUIT, &old_quit_, nullptr);
    }

private:
    struct sigaction old_int_{};
    struct sigaction old_quit_{};
    bool stopped_ = false;
};

// An empty stdin for a program. Throws StepStartError when it can't be opened.
FileDescriptor openEmptyInput() {
    const std::string what = "cannot open /dev/null";
    const int fd = open("/dev/null", O_RDONLY | O_CLOEXEC);
    if (fd < 0) throw StepStartError(what + ": " + errorText(errno));

    return aboveStdio(FileDescriptor(fd), what);
}

// Undoes InterruptGuard, so the Step receives both signals. Runs in the forked
// child: only async-signal-safe calls here.
void restoreInterrupts() {
    struct sigaction default_action{};
    default_action.sa_handler = SIG_DFL;
    sigemptyset(&default_action.sa_mask);
    sigaction(SIGINT, &default_action, nullptr);
    sigaction(SIGQUIT, &default_action, nullptr);
}

StepResult resultOf(int status) {
    if (WIFEXITED(status)) return {StepResult::End::kExited, WEXITSTATUS(status)};
    if (WTERMSIG(status) == SIGINT) return {StepResult::End::kInterrupted, 0};

    return {StepResult::End::kSignaled, WTERMSIG(status)};
}

// Reads both pipes until every writer has closed them, whichever has data
// first, so a program can't block on a full one. Throws StepStartError when
// reading fails.
void readBoth(const Pipe &out_pipe, const Pipe &err_pipe, CapturedResult &result) {
    const std::string what = "cannot read the program's output: ";
    std::array<pollfd, 2> polled = {{{out_pipe.read_end.get(), POLLIN, 0}, {err_pipe.read_end.get(), POLLIN, 0}}};
    const std::array<std::string *, 2> texts = {&result.out, &result.err};
    std::vector<char> buffer(64 * 1024);

    // poll skips an entry whose descriptor is negative.
    while (polled[0].fd >= 0 || polled[1].fd >= 0) {
        if (poll(polled.data(), polled.size(), -1) < 0) {
            if (errno == EINTR) continue;

            throw StepStartError(what + errorText(errno));
        }

        for (std::size_t i = 0; i < polled.size(); ++i) {
            if (polled[i].fd < 0 || polled[i].revents == 0) continue;

            const ssize_t count = read(polled[i].fd, buffer.data(), buffer.size());
            if (count < 0) {
                if (errno == EINTR) continue;

                throw StepStartError(what + errorText(errno));
            }

            if (count == 0) {
                polled[i].fd = -1;
            } else {
                texts[i]->append(buffer.data(), static_cast<std::size_t>(count));
            }
        }
    }
}

}  // namespace

Shell findShell() {
    return {ShellKind::kSh, "/bin/sh"};
}

StepResult runStep(const Shell &shell, std::string_view step, const std::filesystem::path &cwd,
                   const std::map<std::string, std::string> &env) {
    // Everything the child needs is built here, so it doesn't allocate.
    std::vector<std::string> arguments = {shell.program.string(), "-c", std::string(step)};
    std::vector<char *> argv = pointersTo(arguments);
    std::vector<std::string> environment = mergeEnvironment(ownEnvironment(), env, false);
    std::vector<char *> envp = pointersTo(environment);
    const std::string folder = cwd.string();

    Pipe report = makePipe();

    InterruptGuard interrupt_guard;

    const pid_t pid = fork();
    if (pid < 0) throw StepStartError("cannot start a process: " + errorText(errno));

    if (pid == 0) {
        restoreInterrupts();
        execChild(folder.c_str(), argv.data(), envp.data(), report.write_end.get());
    }

    report.write_end.close();

    ChildError failure{};
    const bool failed = readChildError(report.read_end.get(), failure);
    const int status = waitFor(pid, "the step");

    if (failed) throw startError(failure, arguments[0], folder);

    StepResult result = resultOf(status);
    interrupt_guard.stop();
    result.notch_interrupted = got_interrupt;
    result.notch_quit = got_quit;

    return result;
}

void endNotchByQuit() {
    endBySignal(SIGQUIT);
}

std::optional<std::filesystem::path> findOnPath(std::string_view name) {
    const char *path = getenv("PATH");
    if (path == nullptr) return std::nullopt;

    std::string_view rest = path;
    while (!rest.empty()) {
        const std::size_t end = rest.find(':');
        const std::string_view folder = rest.substr(0, end);
        rest.remove_prefix(end == std::string_view::npos ? rest.size() : end + 1);
        if (folder.empty()) continue;

        std::error_code error;
        const std::filesystem::path file = std::filesystem::absolute(std::filesystem::path(folder) / name, error);
        if (error) continue;

        if (std::filesystem::is_regular_file(file, error) && access(file.c_str(), X_OK) == 0) return file;
    }

    return std::nullopt;
}

CapturedResult runCaptured(const std::filesystem::path &program, std::span<const std::string> args,
                           const std::filesystem::path &cwd) {
    // Everything the child needs is built here, so it doesn't allocate.
    std::vector<std::string> arguments = {program.string()};
    arguments.insert(arguments.end(), args.begin(), args.end());
    std::vector<char *> argv = pointersTo(arguments);
    const std::string folder = cwd.string();

    FileDescriptor input = openEmptyInput();
    Pipe out_pipe = makePipe();
    Pipe err_pipe = makePipe();
    Pipe report = makePipe();

    const pid_t pid = fork();
    if (pid < 0) throw StepStartError("cannot start a process: " + errorText(errno));

    if (pid == 0) {
        const int report_fd = report.write_end.get();
        redirect(input.get(), STDIN_FILENO, report_fd);
        redirect(out_pipe.write_end.get(), STDOUT_FILENO, report_fd);
        redirect(err_pipe.write_end.get(), STDERR_FILENO, report_fd);
        execChild(folder.c_str(), argv.data(), environ, report_fd);
    }

    input.close();
    out_pipe.write_end.close();
    err_pipe.write_end.close();
    report.write_end.close();

    ChildError failure{};
    if (readChildError(report.read_end.get(), failure)) {
        waitFor(pid, arguments[0]);
        throw startError(failure, arguments[0], folder);
    }

    CapturedResult result{};
    try {
        readBoth(out_pipe, err_pipe, result);
    } catch (...) {
        // Nobody reads its output any more, so don't leave it running.
        kill(pid, SIGKILL);
        waitpid(pid, nullptr, 0);
        throw;
    }

    const int status = waitFor(pid, arguments[0]);
    result.exit_code = WIFSIGNALED(status) ? 128 + WTERMSIG(status) : WEXITSTATUS(status);

    return result;
}

}  // namespace notch
