#ifndef NOTCH_PROCESS_POSIX_SUPPORT_H_
#define NOTCH_PROCESS_POSIX_SUPPORT_H_

// Internal to notch_core: helpers that both Unix process implementations,
// process_posix.cc and process_group_posix.cc, use.

#include <sys/types.h>

#include <string>
#include <utility>
#include <vector>

#include "notch/process.h"

namespace notch {

// Closes a file descriptor on destruction, unless it was closed already.
class FileDescriptor {
public:
    // Takes ownership of fd. A negative fd stands for none.
    explicit FileDescriptor(int fd)
        : fd_(fd) {}

    FileDescriptor(FileDescriptor &&other) noexcept
        : fd_(std::exchange(other.fd_, -1)) {}

    FileDescriptor(const FileDescriptor &) = delete;
    FileDescriptor &operator=(const FileDescriptor &) = delete;

    ~FileDescriptor() { close(); }

    // The descriptor, or a negative number once it is closed.
    int get() const { return fd_; }

    // Closes the descriptor. Does nothing when it is closed already.
    void close();

private:
    int fd_;
};

// Both ends of a pipe.
struct Pipe {
    FileDescriptor read_end;
    FileDescriptor write_end;
};

// The system's description of error, an errno value.
std::string errorText(int error);

// The "NAME=value" entries of notch's own environment.
std::vector<std::string> ownEnvironment();

// Pointers into strings, ended by a null pointer, as execve wants them. They are
// valid for as long as strings doesn't change.
std::vector<char *> pointersTo(std::vector<std::string> &strings);

// fd, or a copy of it above stdio's 0 to 2 when it is one of those, which
// happens when notch was started without stdio. The result is closed on exec.
// Throws StepStartError, starting with what failed, when that can't be done.
FileDescriptor aboveStdio(FileDescriptor fd, const std::string &what);

// A pipe whose ends are above stdio's descriptors and closed on exec. Throws
// StepStartError when it can't be made.
Pipe makePipe();

// What a forked child failed to do before its program started.
enum class ChildStage : int {
    kRedirect,
    kChdir,
    kExec,
};

// What the child sends to the parent when it fails: the stage and its errno.
struct ChildError {
    ChildStage stage;
    int error;
};

// The next two run in the forked child, so they make only async-signal-safe
// calls. When they fail, they write a ChildError to report_fd and end the child.

// Makes target, one of stdio's descriptors, a copy of fd that stays open on
// exec. fd is above stdio's descriptors.
void redirect(int fd, int target, int report_fd);

// Runs the program argv[0] in cwd, in place of the child.
[[noreturn]] void execChild(const char *cwd, char *const argv[], char *const envp[], int report_fd);

// Waits in the parent until the child started its program or failed. fd is the
// read end of the pipe the child reports to, and the parent's write end is
// closed. Returns true and fills failure when the child failed.
bool readChildError(int fd, ChildError &failure);

// The exception for what the child reported.
StepStartError startError(const ChildError &failure, const std::string &program, const std::string &cwd);

// Ends notch by the default action of signal, also when that is blocked or ignored. If it
// goes on anyway, ends it with the exit code a Shell gives for that signal.
[[noreturn]] void endBySignal(int signal);

// Waits for pid to end and returns its status, as waitpid gives it. Throws
// StepStartError when it can't; what names the process in the message.
int waitFor(pid_t pid, const std::string &what);

}  // namespace notch

#endif  // NOTCH_PROCESS_POSIX_SUPPORT_H_
