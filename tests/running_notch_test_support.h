#ifndef NOTCH_TESTS_RUNNING_NOTCH_TEST_SUPPORT_H_
#define NOTCH_TESTS_RUNNING_NOTCH_TEST_SUPPORT_H_

// Header-only helpers for tests that send signals to the built notch while it runs. Unix
// only.

#include <signal.h>
#include <sys/resource.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <string>
#include <thread>

#include <gtest/gtest.h>

namespace notch {

// Keeps this process, and what it starts, from leaving core dumps behind.
inline void forbidCoreDumps() {
    rlimit limit{};
    getrlimit(RLIMIT_CORE, &limit);
#ifdef __linux__
    // A handler such as systemd-coredump also gets dumps above a limit of 0. For 1, Linux
    // makes none.
    limit.rlim_cur = std::min<rlim_t>(1, limit.rlim_max);
#else
    limit.rlim_cur = 0;
#endif
    setrlimit(RLIMIT_CORE, &limit);
}

// Whether done returns true within half a minute.
template <typename Condition>
bool eventually(const Condition &done) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!done()) {
        if (std::chrono::steady_clock::now() >= deadline) return false;

        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    return true;
}

// notch, started by a line of sh that becomes it with exec, so that both have the
// same process id.
class RunningNotch {
public:
    // Which process group notch is in.
    enum class Group {
        kOfTheTests,
        kOwn,  // with the Steps that don't get one of their own, as in a terminal
    };

    RunningNotch(const std::string &line, const std::filesystem::path &folder, Group group = Group::kOfTheTests)
        : group_(group) {
        const std::string folder_name = folder.string();
        pid_ = fork();
        if (pid_ == 0) {
            if (group == Group::kOwn && setpgid(0, 0) != 0) {
                _exit(127);
            }
            forbidCoreDumps();

            // Whoever runs the tests may ignore some of these, and sh can't undo that.
            for (const int signal : {SIGINT, SIGQUIT, SIGTERM, SIGHUP, SIGPIPE}) {
                ::signal(signal, SIG_DFL);
            }
            if (chdir(folder_name.c_str()) == 0) {
                execl("/bin/sh", "sh", "-c", line.c_str(), static_cast<char *>(nullptr));
            }
            _exit(127);
        }
    }

    RunningNotch(const RunningNotch &) = delete;
    RunningNotch &operator=(const RunningNotch &) = delete;

    // Only has something to stop when the test failed.
    ~RunningNotch() {
        if (pid_ <= 0 || ended_) return;

        const pid_t receiver = group_ == Group::kOwn ? -pid_ : pid_;
        kill(receiver, SIGTERM);
        if (!eventually([this] { return hasEnded(); })) {
            kill(receiver, SIGKILL);
            waitpid(pid_, nullptr, 0);
        }
    }

    void send(int signal) const {
        ASSERT_GT(pid_, 0);
        ASSERT_EQ(kill(pid_, signal), 0);
    }

    // Sends signal as a key press in a terminal does: to notch and to what is in its
    // group, which must be its own. Something in it must have shown that it runs.
    void sendToGroup(int signal) const {
        ASSERT_GT(pid_, 0);
        ASSERT_EQ(group_, Group::kOwn);
        ASSERT_EQ(kill(-pid_, signal), 0);
    }

    bool hasEnded() {
        if (!ended_) {
            ended_ = waitpid(pid_, &status_, WNOHANG) == pid_;
        }

        return ended_;
    }

    // Waits until notch ends. Returns its exit code, or minus the signal that ended it.
    int wait() {
        if (!eventually([this] { return hasEnded(); })) {
            ADD_FAILURE() << "notch still runs";
            return 0;
        }

        return WIFSIGNALED(status_) ? -WTERMSIG(status_) : WEXITSTATUS(status_);
    }

private:
    Group group_;
    pid_t pid_ = -1;
    int status_ = 0;
    bool ended_ = false;
};

}  // namespace notch

#endif  // NOTCH_TESTS_RUNNING_NOTCH_TEST_SUPPORT_H_
