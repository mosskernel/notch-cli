#include "notch/process_posix_support.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstring>
#include <string>
#include <utility>
#include <vector>

extern char **environ;

namespace notch {
namespace {

// Tells the parent that stage failed with errno, and ends the child.
[[noreturn]] void reportAndExit(int report_fd, ChildStage stage) {
    const ChildError failure{stage, errno};

    ssize_t written;
    do {
        written = write(report_fd, &failure, sizeof failure);
    } while (written < 0 && errno == EINTR);
    _exit(127);
}

}  // namespace

void FileDescriptor::close() {
    if (fd_ < 0) return;

    ::close(fd_);
    fd_ = -1;
}

std::string errorText(int error) {
    return std::strerror(error);
}

std::vector<std::string> ownEnvironment() {
    std::vector<std::string> entries;
    for (char **entry = environ; entry != nullptr && *entry != nullptr; ++entry) {
        entries.emplace_back(*entry);
    }

    return entries;
}

std::vector<char *> pointersTo(std::vector<std::string> &strings) {
    std::vector<char *> pointers;
    pointers.reserve(strings.size() + 1);
    for (std::string &string : strings) {
        pointers.push_back(string.data());
    }
    pointers.push_back(nullptr);

    return pointers;
}

FileDescriptor aboveStdio(FileDescriptor fd, const std::string &what) {
    if (fd.get() > STDERR_FILENO) {
        if (fcntl(fd.get(), F_SETFD, FD_CLOEXEC) != 0) throw StepStartError(what + ": " + errorText(errno));

        return fd;
    }

    const int copy = fcntl(fd.get(), F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
    if (copy < 0) throw StepStartError(what + ": " + errorText(errno));

    return FileDescriptor(copy);
}

Pipe makePipe() {
    const std::string what = "cannot create a pipe";
    int fds[2];
    if (pipe(fds) != 0) throw StepStartError(what + ": " + errorText(errno));

    FileDescriptor read_end(fds[0]);
    FileDescriptor write_end(fds[1]);

    return {aboveStdio(std::move(read_end), what), aboveStdio(std::move(write_end), what)};
}

void redirect(int fd, int target, int report_fd) {
    int result;
    do {
        result = dup2(fd, target);
    } while (result < 0 && errno == EINTR);

    if (result < 0) {
        reportAndExit(report_fd, ChildStage::kRedirect);
    }
}

[[noreturn]] void execChild(const char *cwd, char *const argv[], char *const envp[], int report_fd) {
    if (chdir(cwd) != 0) {
        reportAndExit(report_fd, ChildStage::kChdir);
    }

    execve(argv[0], argv, envp);
    reportAndExit(report_fd, ChildStage::kExec);
}

bool readChildError(int fd, ChildError &failure) {
    ssize_t count;
    do {
        count = read(fd, &failure, sizeof failure);
    } while (count < 0 && errno == EINTR);

    return count == static_cast<ssize_t>(sizeof failure);
}

StepStartError startError(const ChildError &failure, const std::string &program, const std::string &cwd) {
    switch (failure.stage) {
        case ChildStage::kRedirect:
            return StepStartError("cannot redirect the output of " + program + ": " + errorText(failure.error));
        case ChildStage::kChdir:
            return StepStartError(cwd + ": " + errorText(failure.error));
        case ChildStage::kExec:
            break;
    }

    return StepStartError(program + ": " + errorText(failure.error));
}

void endBySignal(int signal) {
    struct sigaction by_default{};
    by_default.sa_handler = SIG_DFL;
    sigemptyset(&by_default.sa_mask);
    sigaction(signal, &by_default, nullptr);

    sigset_t unblocked;
    sigemptyset(&unblocked);
    sigaddset(&unblocked, signal);
    sigprocmask(SIG_UNBLOCK, &unblocked, nullptr);

    raise(signal);
    _exit(128 + signal);  // never reached: the signal ends notch
}

int waitFor(pid_t pid, const std::string &what) {
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) throw StepStartError("cannot wait for " + what + ": " + errorText(errno));
    }

    return status;
}

}  // namespace notch
