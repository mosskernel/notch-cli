#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#include <sys/syscall.h>

#include <linux/filter.h>
#include <linux/seccomp.h>
#endif

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <thread>
#include <variant>
#include <vector>

#include <gtest/gtest.h>

#include "notch/process.h"
#include "test_support.h"

namespace notch {
namespace {

using namespace std::chrono_literals;

using Clock = std::chrono::steady_clock;
using End = StepResult::End;
using StepId = ProcessGroup::StepId;

// Long enough that a test which has to wait for it notices.
constexpr std::chrono::milliseconds kLongGrace = 20s;
constexpr std::chrono::milliseconds kShortGrace = 500ms;

// Everything that next gave, put together per Step.
struct Seen {
    std::map<StepId, std::string> out;
    std::map<StepId, std::string> err;
    std::map<StepId, std::vector<StepResult>> ended;
    std::map<StepId, std::string> out_at_end;  // what out held when the Step ended
    std::vector<StepId> killed;
    int interrupted = 0;
    int end_requested = 0;
    int timed_out = 0;

    void add(const ProcessGroup::Event &event) {
        if (const auto *output = std::get_if<ProcessGroup::Output>(&event)) {
            EXPECT_FALSE(output->bytes.empty());
            (output->stream == OutputStream::kOut ? out : err)[output->id] += output->bytes;
        } else if (const auto *end = std::get_if<ProcessGroup::Ended>(&event)) {
            ended[end->id].push_back(end->result);
            out_at_end[end->id] = out[end->id];
        } else if (const auto *kill = std::get_if<ProcessGroup::Killed>(&event)) {
            killed.push_back(kill->id);
        } else if (std::holds_alternative<ProcessGroup::Interrupted>(event)) {
            ++interrupted;
        } else if (std::holds_alternative<ProcessGroup::TimedOut>(event)) {
            ++timed_out;
        } else {
            ++end_requested;
        }
    }
};

// Takes events until done says so. Fails the test when they stop before that.
void takeUntil(ProcessGroup &group, Seen &seen, const std::function<bool()> &done) {
    while (!done()) {
        const std::optional<ProcessGroup::Event> event = group.next();
        if (!event) {
            ADD_FAILURE() << "next gave no more events";
            return;
        }

        seen.add(*event);
    }
}

// Takes events until count Steps have ended.
void takeUntilEnded(ProcessGroup &group, Seen &seen, std::size_t count) {
    takeUntil(group, seen, [&] { return seen.ended.size() >= count; });
}

// Takes every event that is left, after askToStop or killAll.
void takeRest(ProcessGroup &group, Seen &seen) {
    while (const std::optional<ProcessGroup::Event> event = group.next()) {
        seen.add(*event);
    }
}

// Takes the events that are there without waiting, up to and including TimedOut. Fails
// the test when they stop before that.
void takeWhatIsThere(ProcessGroup &group, Seen &seen) {
    const int before = seen.timed_out;
    while (seen.timed_out == before) {
        const std::optional<ProcessGroup::Event> event = group.next(Clock::time_point::min());
        if (!event) {
            ADD_FAILURE() << "next gave no more events";
            return;
        }

        seen.add(*event);
    }
}

// Waits until a Step has made the file path.
void waitForFile(const std::filesystem::path &path) {
    const Clock::time_point deadline = Clock::now() + kLongGrace;
    while (!std::filesystem::exists(path)) {
        if (Clock::now() > deadline) {
            ADD_FAILURE() << path << " didn't appear";
            return;
        }

        std::this_thread::sleep_for(2ms);
    }
}

// Whether the test process has a child that ended and that nobody waited for.
bool hasZombieChild() {
    siginfo_t info{};
    return waitid(P_ALL, 0, &info, WEXITED | WNOHANG | WNOWAIT) == 0 && info.si_pid != 0;
}

// Waits until there is no process pid any more, which isn't a child of the test
// process. Returns false when it is still there after a while.
bool endsSoon(pid_t pid) {
    const Clock::time_point deadline = Clock::now() + 5s;
    while (kill(pid, 0) == 0) {
        if (Clock::now() > deadline) return false;

        std::this_thread::sleep_for(2ms);
    }

    return errno == ESRCH;
}

// The first line of text as a process id.
pid_t pidIn(const std::string &text) {
    return static_cast<pid_t>(std::stol(text));
}

bool hasLine(const std::string &text) {
    return text.find('\n') != std::string::npos;
}

int signals_caught = 0;

void countSignal(int /*signal*/) {
    ++signals_caught;
}

// Gives signal another action for as long as it lives, then restores the old one.
class ScopedSignalAction {
public:
    ScopedSignalAction(int signal, void (*handler)(int))
        : signal_(signal) {
        struct sigaction action{};
        action.sa_handler = handler;
        sigemptyset(&action.sa_mask);
        sigaction(signal, &action, &old_);
    }

    ScopedSignalAction(const ScopedSignalAction &) = delete;
    ScopedSignalAction &operator=(const ScopedSignalAction &) = delete;

    ~ScopedSignalAction() { sigaction(signal_, &old_, nullptr); }

private:
    int signal_;
    struct sigaction old_{};
};

// Blocks signal in the test process for as long as it lives.
class ScopedBlockedSignal {
public:
    explicit ScopedBlockedSignal(int signal) {
        sigset_t blocked;
        sigemptyset(&blocked);
        sigaddset(&blocked, signal);
        sigprocmask(SIG_BLOCK, &blocked, &old_);
    }

    ScopedBlockedSignal(const ScopedBlockedSignal &) = delete;
    ScopedBlockedSignal &operator=(const ScopedBlockedSignal &) = delete;

    ~ScopedBlockedSignal() { sigprocmask(SIG_SETMASK, &old_, nullptr); }

private:
    sigset_t old_{};
};

// Lowers how many descriptors the test process, and what it starts, may have open.
// Puts the limit back when it goes out of scope.
class ScopedDescriptorLimit {
public:
    explicit ScopedDescriptorLimit(rlim_t limit) {
        ok_ = getrlimit(RLIMIT_NOFILE, &old_) == 0;
        if (!ok_) return;

        rlimit lowered = old_;
        lowered.rlim_cur = limit;
        ok_ = setrlimit(RLIMIT_NOFILE, &lowered) == 0;
    }

    ScopedDescriptorLimit(const ScopedDescriptorLimit &) = delete;
    ScopedDescriptorLimit &operator=(const ScopedDescriptorLimit &) = delete;

    ~ScopedDescriptorLimit() {
        if (ok_) {
            setrlimit(RLIMIT_NOFILE, &old_);
        }
    }

    // Whether the limit was lowered.
    bool ok() const { return ok_; }

private:
    rlimit old_{};
    bool ok_ = false;
};

void (*handlerOf(int signal))(int) {
    struct sigaction action{};
    sigaction(signal, nullptr, &action);
    return action.sa_handler;
}

// How many descriptors below 256 the test process has open.
int openDescriptors() {
    int count = 0;
    for (int fd = 0; fd < 256; ++fd) {
        if (fcntl(fd, F_GETFD) >= 0) {
            ++count;
        }
    }

    return count;
}

// Runs child in a fork of the test process and returns its status, as waitpid
// gives it. For what ends notch itself.
int statusOfFork(const std::function<void()> &child) {
    const pid_t pid = fork();
    if (pid == 0) {
        child();
        _exit(99);
    }

    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }

    return status;
}

TEST(ProcessGroupTest, StepsRunAtTheSameTimeAndEachEndsOnce) {
    const TempDir dir;
    ProcessGroup group(kLongGrace);
    Seen seen;

    const StepId first = group.start(findShell(), "touch a; until [ -e b ]; do sleep 0.01; done; echo one", dir.path(), {});
    const StepId second = group.start(findShell(), "touch b; until [ -e a ]; do sleep 0.01; done; echo two; exit 3", dir.path(), {});
    takeUntilEnded(group, seen, 2);
    group.askToStop(StopRequest::kEnd);
    takeRest(group, seen);

    EXPECT_EQ(first, 0u);
    EXPECT_EQ(second, 1u);
    EXPECT_EQ(seen.out[first], "one\n");
    EXPECT_EQ(seen.out[second], "two\n");
    ASSERT_EQ(seen.ended[first].size(), 1u);
    ASSERT_EQ(seen.ended[second].size(), 1u);
    EXPECT_EQ(seen.ended[first][0].end, End::kExited);
    EXPECT_EQ(seen.ended[first][0].code, 0);
    EXPECT_EQ(seen.ended[second][0].end, End::kExited);
    EXPECT_EQ(seen.ended[second][0].code, 3);
    EXPECT_TRUE(seen.killed.empty());
}

TEST(ProcessGroupTest, AStepCanStartAfterAnotherEnded) {
    const TempDir dir;
    ProcessGroup group(kLongGrace);
    Seen seen;

    group.start(findShell(), "echo one", dir.path(), {});
    takeUntilEnded(group, seen, 1);
    const StepId second = group.start(findShell(), "echo two", dir.path(), {});
    takeUntilEnded(group, seen, 2);

    EXPECT_EQ(second, 1u);
    EXPECT_EQ(seen.out[second], "two\n");
}

TEST(ProcessGroupTest, OutputLargerThanAPipeArrivesWholeBeforeTheEnd) {
    const TempDir dir;
    constexpr std::size_t kSize = 2 * 1024 * 1024;
    ProcessGroup group(kLongGrace);
    Seen seen;

    group.start(findShell(), "head -c 2097152 /dev/zero; head -c 2097152 /dev/zero >&2; echo last", dir.path(), {});
    takeUntilEnded(group, seen, 1);

    EXPECT_TRUE(seen.out_at_end[0] == std::string(kSize, '\0') + "last\n") << seen.out_at_end[0].size() << " bytes on stdout";
    EXPECT_TRUE(seen.err[0] == std::string(kSize, '\0')) << seen.err[0].size() << " bytes on stderr";
}

TEST(ProcessGroupTest, OutputArrivesWhileTheStepRuns) {
    const TempDir dir;
    ProcessGroup group(kLongGrace);
    Seen seen;

    group.start(findShell(), "echo ready; exec sleep 60", dir.path(), {});
    takeUntil(group, seen, [&] { return hasLine(seen.out[0]); });

    EXPECT_TRUE(seen.ended.empty());
}

TEST(ProcessGroupTest, StepsRunInTheirOwnCwdWithTheirOwnEnv) {
    const TempDir dir;
    const std::filesystem::path sub = dir.mkdir("sub");
    const ScopedEnvironmentVariable inherited("NOTCH_GROUP_TEST_KEEP", "kept");
    const std::string step = R"(pwd -P; echo "$NOTCH_GROUP_TEST_KEEP $NOTCH_GROUP_TEST_NEW")";
    ProcessGroup group(kLongGrace);
    Seen seen;

    group.start(findShell(), step, dir.path(), {{"NOTCH_GROUP_TEST_NEW", "first"}});
    group.start(findShell(), step, sub, {{"NOTCH_GROUP_TEST_NEW", "second"}});
    takeUntilEnded(group, seen, 2);

    EXPECT_EQ(seen.out[0], dir.path().string() + "\nkept first\n");
    EXPECT_EQ(seen.out[1], sub.string() + "\nkept second\n");
}

TEST(ProcessGroupTest, AStepThatCannotStartThrowsAndUsesNoId) {
    const TempDir dir;
    const std::filesystem::path missing = dir.path() / "missing";
    const Shell no_shell{ShellKind::kSh, dir.path() / "no-such-sh"};
    ProcessGroup group(kLongGrace);
    Seen seen;

    group.start(findShell(), "until [ -e go ]; do sleep 0.01; done; echo fine", dir.path(), {});
    try {
        group.start(findShell(), "exit 0", missing, {});
        ADD_FAILURE() << "expected StepStartError";
    } catch (const StepStartError &error) {
        EXPECT_NE(std::string(error.what()).find(missing.string()), std::string::npos) << error.what();
    }
    EXPECT_THROW(group.start(no_shell, "exit 0", dir.path(), {}), StepStartError);
    dir.write("go", "");
    const StepId next = group.start(findShell(), "exit 0", dir.path(), {});
    takeUntilEnded(group, seen, 2);
    group.askToStop(StopRequest::kEnd);
    takeRest(group, seen);

    EXPECT_EQ(next, 1u);
    EXPECT_EQ(seen.out[0], "fine\n");
    EXPECT_EQ(seen.ended.size(), 2u);
}

TEST(ProcessGroupTest, StdinGivesNothingAndDoesNotEnd) {
    const TempDir dir;
    ProcessGroup group(kLongGrace);
    Seen seen;

    group.start(findShell(), "echo ready; cat; echo ended", dir.path(), {});
    group.start(findShell(), "sleep 0.3", dir.path(), {});
    takeUntilEnded(group, seen, 1);

    EXPECT_EQ(seen.ended.count(0), 0u);
    EXPECT_EQ(seen.out[0], "ready\n");
}

TEST(ProcessGroupTest, StdinOfWhatAnEndedShellLeftBehindDoesNotEndWhenOtherStepsStart) {
    const TempDir dir;
    ProcessGroup group(kLongGrace);
    Seen seen;

    // Descriptor 3, because a Shell may give what it puts in the background another stdin.
    group.start(findShell(), "exec 3<&0; (cat; echo EOF > eof) <&3 & echo $!", dir.path(), {});
    takeUntilEnded(group, seen, 1);
    group.start(findShell(), "exit 0", dir.path(), {});
    takeUntilEnded(group, seen, 2);
    group.start(findShell(), "n=0; while [ ! -e eof ] && [ $n -lt 25 ]; do sleep 0.02; n=$((n+1)); done", dir.path(), {});
    takeUntilEnded(group, seen, 3);
    const bool still_reads = kill(pidIn(seen.out[0]), 0) == 0;
    const bool saw_end = std::filesystem::exists(dir.path() / "eof");
    group.askToStop(StopRequest::kEnd);
    takeRest(group, seen);

    EXPECT_TRUE(still_reads);
    EXPECT_FALSE(saw_end);
}

TEST(ProcessGroupTest, ASignalThatEndsAStepIsInItsResult) {
    const TempDir dir;
    ProcessGroup group(kLongGrace);
    Seen seen;

    group.start(findShell(), "kill -TERM $$", dir.path(), {});
    group.start(findShell(), "kill -INT $$", dir.path(), {});
    takeUntilEnded(group, seen, 2);

    EXPECT_EQ(seen.ended[0][0].end, End::kSignaled);
    EXPECT_EQ(seen.ended[0][0].code, SIGTERM);
    EXPECT_EQ(seen.ended[1][0].end, End::kInterrupted);
    EXPECT_EQ(seen.ended[1][0].code, 0);
    EXPECT_EQ(seen.interrupted, 0);
}

TEST(ProcessGroupTest, AskingToEndSendsSigtermToTheShellAndItsChildren) {
    const TempDir dir;
    ProcessGroup group(kLongGrace);
    Seen seen;

    group.start(findShell(), "sleep 60 & echo $!; wait", dir.path(), {});
    takeUntil(group, seen, [&] { return hasLine(seen.out[0]); });
    group.askToStop(StopRequest::kEnd);
    takeRest(group, seen);

    EXPECT_EQ(seen.ended[0][0].end, End::kSignaled);
    EXPECT_EQ(seen.ended[0][0].code, SIGTERM);
    EXPECT_TRUE(seen.killed.empty());
    EXPECT_TRUE(endsSoon(pidIn(seen.out[0])));
}

TEST(ProcessGroupTest, AskingToInterruptSendsSigint) {
    const TempDir dir;
    ProcessGroup group(kLongGrace);
    Seen seen;

    group.start(findShell(), "echo ready; exec sleep 60", dir.path(), {});
    takeUntil(group, seen, [&] { return hasLine(seen.out[0]); });
    group.askToStop(StopRequest::kInterrupt);
    takeRest(group, seen);

    EXPECT_EQ(seen.ended[0][0].end, End::kInterrupted);
    EXPECT_TRUE(seen.killed.empty());
}

TEST(ProcessGroupTest, WhatAnEndedShellLeftBehindRunsOnUntilTheStop) {
    const TempDir dir;
    ProcessGroup group(kLongGrace);
    Seen seen;

    group.start(findShell(), "(until [ -e go ]; do sleep 0.01; done; echo late; exec sleep 60) & echo $!", dir.path(), {});
    takeUntilEnded(group, seen, 1);
    const pid_t child = pidIn(seen.out_at_end[0]);
    dir.write("go", "");
    takeUntil(group, seen, [&] { return seen.out[0].find("late\n") != std::string::npos; });
    const bool ran_before = kill(child, 0) == 0;
    group.askToStop(StopRequest::kEnd);
    takeRest(group, seen);

    EXPECT_TRUE(ran_before);
    EXPECT_EQ(seen.ended[0].size(), 1u);
    EXPECT_TRUE(seen.killed.empty());
    EXPECT_TRUE(endsSoon(child));
}

TEST(ProcessGroupTest, OutputWrittenWhileStoppingIsGiven) {
    const TempDir dir;
    ProcessGroup group(kLongGrace);
    Seen seen;

    // The loop starts no sleep: the stop would end that too, and dash can report
    // that on stderr.
    group.start(findShell(), "trap 'echo bye; echo sorry >&2; exit 0' TERM; echo ready; while :; do :; done", dir.path(), {});
    takeUntil(group, seen, [&] { return hasLine(seen.out[0]); });
    group.askToStop(StopRequest::kEnd);
    takeRest(group, seen);

    EXPECT_EQ(seen.out_at_end[0], "ready\nbye\n");
    EXPECT_EQ(seen.err[0], "sorry\n");
    EXPECT_EQ(seen.ended[0][0].end, End::kExited);
    EXPECT_EQ(seen.ended[0][0].code, 0);
    EXPECT_TRUE(seen.killed.empty());
}

TEST(ProcessGroupTest, WhatIgnoresTheRequestIsKilledAfterTheGracePeriodInStartOrder) {
    const TempDir dir;
    const std::string stubborn = "trap '' TERM; echo ready; while :; do sleep 0.01; done";
    ProcessGroup group(kShortGrace);
    Seen seen;

    group.start(findShell(), stubborn, dir.path(), {});
    group.start(findShell(), "echo ready; exec sleep 60", dir.path(), {});
    group.start(findShell(), stubborn, dir.path(), {});
    takeUntil(group, seen, [&] { return hasLine(seen.out[0]) && hasLine(seen.out[1]) && hasLine(seen.out[2]); });
    const Clock::time_point asked = Clock::now();
    group.askToStop(StopRequest::kEnd);
    takeRest(group, seen);

    EXPECT_GE(Clock::now() - asked, kShortGrace);
    EXPECT_EQ(seen.killed, (std::vector<StepId>{0, 2}));
    ASSERT_EQ(seen.ended.size(), 3u);
    EXPECT_EQ(seen.ended[0][0].end, End::kSignaled);
    EXPECT_EQ(seen.ended[0][0].code, SIGKILL);
    EXPECT_EQ(seen.ended[1][0].code, SIGTERM);
}

TEST(ProcessGroupTest, AStubbornChildOfAnEndedShellIsKilledOnce) {
    const TempDir dir;
    ProcessGroup group(kShortGrace);
    Seen seen;

    group.start(findShell(), "trap '' TERM; sleep 60 & echo $!", dir.path(), {});
    takeUntilEnded(group, seen, 1);
    group.askToStop(StopRequest::kEnd);
    takeRest(group, seen);

    EXPECT_EQ(seen.killed, std::vector<StepId>{0});
    EXPECT_EQ(seen.ended[0].size(), 1u);
    EXPECT_TRUE(endsSoon(pidIn(seen.out[0])));
}

TEST(ProcessGroupTest, NoGracePeriodKillsAtOnce) {
    const TempDir dir;
    ProcessGroup group(0ms);
    Seen seen;

    group.start(findShell(), "trap '' TERM; echo ready; while :; do sleep 0.01; done", dir.path(), {});
    takeUntil(group, seen, [&] { return hasLine(seen.out[0]); });
    group.askToStop(StopRequest::kEnd);
    takeRest(group, seen);

    EXPECT_EQ(seen.killed, std::vector<StepId>{0});
}

TEST(ProcessGroupTest, ASecondRequestToStopDoesNothing) {
    const TempDir dir;
    ProcessGroup group(kLongGrace);
    Seen seen;

    // Starts no program while the SIGINT can come: bash 3.2, the sh of macOS, loses one that
    // comes just as a program it waited for ended, and then never runs the trap.
    group.start(findShell(), "trap 'echo int' INT; trap 'echo term; exit 0' TERM; echo ready; until [ -e go ]; do :; done; sleep 0.1; echo done",
                dir.path(), {});
    takeUntil(group, seen, [&] { return hasLine(seen.out[0]); });
    group.askToStop(StopRequest::kInterrupt);
    takeUntil(group, seen, [&] { return seen.out[0] == "ready\nint\n"; });
    group.askToStop(StopRequest::kEnd);
    dir.write("go", "");
    takeRest(group, seen);

    EXPECT_EQ(seen.out[0], "ready\nint\ndone\n");
}

TEST(ProcessGroupTest, KillAllDuringTheGracePeriodKillsAtOnceWithoutKilled) {
    const TempDir dir;
    ProcessGroup group(kLongGrace);
    Seen seen;

    group.start(findShell(), "trap '' TERM; (echo $(exec sh -c 'echo $PPID'); while :; do sleep 0.01; done) & wait", dir.path(), {});
    takeUntil(group, seen, [&] { return hasLine(seen.out[0]); });
    const Clock::time_point asked = Clock::now();
    group.askToStop(StopRequest::kEnd);
    group.killAll();
    group.killAll();
    takeRest(group, seen);

    EXPECT_LT(Clock::now() - asked, kLongGrace);
    EXPECT_TRUE(seen.killed.empty());
    ASSERT_EQ(seen.ended[0].size(), 1u);
    EXPECT_EQ(seen.ended[0][0].code, SIGKILL);
    EXPECT_TRUE(endsSoon(pidIn(seen.out[0])));
}

TEST(ProcessGroupTest, KillAllWithoutARequestGivesTheOutputThatIsLeft) {
    const TempDir dir;
    ProcessGroup group(kLongGrace);
    Seen seen;

    group.start(findShell(), "echo text; touch written; exec sleep 60", dir.path(), {});
    while (!std::filesystem::exists(dir.path() / "written")) {
        std::this_thread::sleep_for(2ms);
    }
    group.killAll();
    group.askToStop(StopRequest::kEnd);
    takeRest(group, seen);

    EXPECT_EQ(seen.out_at_end[0], "text\n");
    EXPECT_TRUE(seen.killed.empty());
}

TEST(ProcessGroupTest, AStopWithNothingLeftReturnsAtOnceAndKeepsGivingNothing) {
    const TempDir dir;
    ProcessGroup group(kLongGrace);
    Seen seen;

    group.start(findShell(), "exit 0", dir.path(), {});
    takeUntilEnded(group, seen, 1);
    const Clock::time_point asked = Clock::now();
    group.askToStop(StopRequest::kEnd);

    EXPECT_EQ(group.next(), std::nullopt);
    EXPECT_EQ(group.next(), std::nullopt);
    EXPECT_LT(Clock::now() - asked, kLongGrace / 2);
}

TEST(ProcessGroupTest, AGroupWithoutStepsStops) {
    ProcessGroup group(kLongGrace);

    group.askToStop(StopRequest::kEnd);

    EXPECT_EQ(group.next(), std::nullopt);
}

TEST(ProcessGroupTest, AProcessThatLeftTheGroupIsNotWaitedFor) {
    const TempDir dir;
    ProcessGroup group(kLongGrace);
    Seen seen;

    // With job control on, bash gives what it starts with & a process group of its
    // own. That keeps stdout open. Not every sh can do this: some versions of dash
    // turn job control off without a terminal.
    group.start(findShell(), "exec bash -c 'set -m; sleep 60 & echo $!'", dir.path(), {});
    takeUntilEnded(group, seen, 1);
    const pid_t daemon = pidIn(seen.out[0]);
    ASSERT_GT(daemon, 1);
    ASSERT_EQ(getpgid(daemon), daemon) << "it is still in the group of the Step";
    const Clock::time_point asked = Clock::now();
    group.askToStop(StopRequest::kEnd);
    takeRest(group, seen);
    const bool still_runs = kill(daemon, 0) == 0;
    kill(daemon, SIGKILL);

    EXPECT_LT(Clock::now() - asked, kLongGrace / 2);
    EXPECT_TRUE(still_runs);
    EXPECT_TRUE(seen.killed.empty());
}

TEST(ProcessGroupTest, NextGivesTimedOutOnceTheMomentHasPassed) {
    ProcessGroup group(kLongGrace);

    const Clock::time_point until = Clock::now() + 50ms;
    const std::optional<ProcessGroup::Event> event = group.next(until);

    ASSERT_TRUE(event.has_value());
    EXPECT_TRUE(std::holds_alternative<ProcessGroup::TimedOut>(*event));
    EXPECT_GE(Clock::now(), until);
}

TEST(ProcessGroupTest, WhatHappensBeforeTheMomentIsGivenWithoutWaitingForIt) {
    const TempDir dir;
    ProcessGroup group(kLongGrace);
    Seen seen;

    const Clock::time_point until = Clock::now() + kLongGrace;
    group.start(findShell(), "echo text; exit 3", dir.path(), {});
    while (seen.ended.empty() && seen.timed_out == 0) {
        seen.add(group.next(until).value());
    }

    EXPECT_EQ(seen.timed_out, 0);
    EXPECT_EQ(seen.out_at_end[0], "text\n");
    EXPECT_LT(Clock::now(), until);
}

TEST(ProcessGroupTest, AMomentInThePastGivesEverythingThatIsThereBeforeTimedOut) {
    const TempDir dir;
    ProcessGroup group(kLongGrace);
    Seen seen;

    group.start(findShell(), "echo one; echo problem >&2; touch first; until [ -e go ]; do sleep 0.01; done; echo two; touch second; exec sleep 60",
                dir.path(), {});
    waitForFile(dir.path() / "first");
    kill(getpid(), SIGINT);
    takeWhatIsThere(group, seen);

    EXPECT_EQ(seen.out[0], "one\n");
    EXPECT_EQ(seen.err[0], "problem\n");
    EXPECT_EQ(seen.interrupted, 1);

    dir.write("go", "");
    waitForFile(dir.path() / "second");
    takeWhatIsThere(group, seen);

    EXPECT_EQ(seen.out[0], "one\ntwo\n");
}

TEST(ProcessGroupTest, AMomentInThePastLooksAgainAfterACallWithAnotherMoment) {
    ProcessGroup group(kLongGrace);

    for (const std::optional<Clock::time_point> earlier : {std::optional<Clock::time_point>(), std::optional(Clock::now() + kLongGrace)}) {
        kill(getpid(), SIGINT);
        const std::optional<ProcessGroup::Event> first = group.next(earlier);
        kill(getpid(), SIGINT);
        const std::optional<ProcessGroup::Event> second = group.next(Clock::time_point::min());

        EXPECT_TRUE(first && std::holds_alternative<ProcessGroup::Interrupted>(*first));
        EXPECT_TRUE(second && std::holds_alternative<ProcessGroup::Interrupted>(*second));
    }
}

TEST(ProcessGroupTest, AStepThatNeverStopsWritingDoesNotHoldTimedOutUp) {
    const TempDir dir;
    ProcessGroup group(kLongGrace);
    Seen seen;

    group.start(findShell(), "exec cat /dev/zero", dir.path(), {});
    takeUntil(group, seen, [&] { return !seen.out[0].empty(); });
    const Clock::time_point until = Clock::now() + 50ms;
    int events_after = 0;
    while (seen.timed_out == 0 && events_after < 100) {
        const bool has_passed = Clock::now() >= until;
        seen.add(group.next(until).value());
        if (has_passed) {
            ++events_after;
        }
    }

    EXPECT_EQ(seen.timed_out, 1);
    EXPECT_LE(events_after, 5);
}

TEST(ProcessGroupTest, ACtrlCEndsTheWaitForAMoment) {
    const TempDir dir;
    ProcessGroup group(kLongGrace);

    const Clock::time_point until = Clock::now() + kLongGrace;
    group.start(findShell(), "sleep 0.05; kill -INT $PPID; exec sleep 60", dir.path(), {});
    const std::optional<ProcessGroup::Event> event = group.next(until);

    ASSERT_TRUE(event.has_value());
    EXPECT_TRUE(std::holds_alternative<ProcessGroup::Interrupted>(*event));
    EXPECT_LT(Clock::now(), until);
}

TEST(ProcessGroupTest, TimedOutIsGivenDuringAStopAndNotAfterIt) {
    const TempDir dir;
    ProcessGroup group(kLongGrace);
    Seen seen;

    group.start(findShell(), "trap '' TERM; echo ready; until [ -e go ]; do sleep 0.01; done", dir.path(), {});
    takeUntil(group, seen, [&] { return hasLine(seen.out[0]); });
    group.askToStop(StopRequest::kEnd);
    takeWhatIsThere(group, seen);
    dir.write("go", "");
    takeRest(group, seen);

    EXPECT_EQ(seen.timed_out, 1);
    EXPECT_EQ(seen.ended[0].size(), 1u);
    EXPECT_EQ(group.next(Clock::time_point::min()), std::nullopt);
}

TEST(ProcessGroupTest, TheGracePeriodEndsAlsoWhileNextWaitsForALaterMoment) {
    const TempDir dir;
    ProcessGroup group(kShortGrace);
    Seen seen;

    group.start(findShell(), "trap '' TERM; echo ready; while :; do sleep 0.01; done", dir.path(), {});
    takeUntil(group, seen, [&] { return hasLine(seen.out[0]); });
    const Clock::time_point until = Clock::now() + kLongGrace;
    group.askToStop(StopRequest::kEnd);
    while (const std::optional<ProcessGroup::Event> event = group.next(until)) {
        seen.add(*event);
    }

    EXPECT_EQ(seen.killed, std::vector<StepId>{0});
    EXPECT_EQ(seen.timed_out, 0);
}

TEST(ProcessGroupTest, DiscardKillsARunningStepAndItsChildrenAndGivesNoEventsForIt) {
    const TempDir dir;
    ProcessGroup group(kLongGrace);
    Seen seen;

    const StepId discarded = group.start(findShell(), "trap '' TERM; sleep 60 & echo $$ $!; wait", dir.path(), {});
    takeUntil(group, seen, [&] { return hasLine(seen.out[discarded]); });
    const std::string pids = seen.out[discarded];
    const pid_t shell = pidIn(pids);
    const pid_t child = pidIn(pids.substr(pids.find(' ')));
    group.discard(discarded);
    const bool shell_is_gone = kill(shell, 0) != 0 && errno == ESRCH;
    const StepId next = group.start(findShell(), "echo next", dir.path(), {});
    takeUntilEnded(group, seen, 1);
    group.askToStop(StopRequest::kEnd);
    takeRest(group, seen);

    EXPECT_TRUE(shell_is_gone);
    EXPECT_TRUE(endsSoon(child));
    EXPECT_EQ(next, 1u);
    EXPECT_EQ(seen.out[next], "next\n");
    EXPECT_EQ(seen.ended.count(discarded), 0u);
    EXPECT_TRUE(seen.killed.empty());
}

TEST(ProcessGroupTest, DiscardDropsTheEventsOfThatStepOnly) {
    const TempDir dir;
    const std::string step = "echo out; echo err >&2; touch $NAME; exec sleep 60";
    ProcessGroup group(kLongGrace);
    Seen seen;

    group.start(findShell(), step, dir.path(), {{"NAME", "a"}});
    group.start(findShell(), step, dir.path(), {{"NAME", "b"}});
    waitForFile(dir.path() / "a");
    waitForFile(dir.path() / "b");
    seen.add(group.next().value());
    ASSERT_EQ(seen.out[0], "out\n");
    group.discard(0);
    group.askToStop(StopRequest::kEnd);
    takeRest(group, seen);

    EXPECT_EQ(seen.err.count(0), 0u);
    EXPECT_EQ(seen.ended.count(0), 0u);
    EXPECT_EQ(seen.out[1], "out\n");
    EXPECT_EQ(seen.err[1], "err\n");
    EXPECT_EQ(seen.ended[1].size(), 1u);
}

TEST(ProcessGroupTest, DiscardKillsWhatAnEndedShellLeftBehindWhileAnotherStepRunsOn) {
    const TempDir dir;
    ProcessGroup group(kLongGrace);
    Seen seen;

    group.start(findShell(), "echo ready; until [ -e go ]; do sleep 0.01; done; echo on", dir.path(), {});
    group.start(findShell(), "trap '' TERM; sleep 60 & echo $!", dir.path(), {});
    takeUntil(group, seen, [&] { return hasLine(seen.out[0]) && seen.ended.count(1) == 1; });
    group.discard(1);
    const bool child_ended = endsSoon(pidIn(seen.out[1]));
    dir.write("go", "");
    takeUntilEnded(group, seen, 2);
    group.askToStop(StopRequest::kEnd);
    takeRest(group, seen);

    EXPECT_TRUE(child_ended);
    EXPECT_EQ(seen.out[0], "ready\non\n");
    EXPECT_EQ(seen.ended[0][0].code, 0);
    EXPECT_EQ(seen.ended[1].size(), 1u);
    EXPECT_TRUE(seen.killed.empty());
}

TEST(ProcessGroupTest, ASecondDiscardDoesNothing) {
    const TempDir dir;
    ProcessGroup group(kLongGrace);
    Seen seen;

    group.start(findShell(), "exec sleep 60", dir.path(), {});
    group.discard(0);
    group.discard(0);
    group.start(findShell(), "echo fine", dir.path(), {});
    group.discard(0);
    takeUntilEnded(group, seen, 1);
    group.askToStop(StopRequest::kEnd);
    takeRest(group, seen);
    group.discard(0);

    EXPECT_EQ(seen.out[1], "fine\n");
    EXPECT_EQ(seen.ended.count(0), 0u);
    EXPECT_EQ(group.next(), std::nullopt);
}

TEST(ProcessGroupTest, DiscardDuringAStopLeavesNothingToWaitFor) {
    const TempDir dir;
    ProcessGroup group(kLongGrace);
    Seen seen;

    group.start(findShell(), "trap '' TERM; echo $$; while :; do sleep 0.01; done", dir.path(), {});
    group.start(findShell(), "trap '' TERM; sleep 60 & echo $!", dir.path(), {});
    takeUntil(group, seen, [&] { return hasLine(seen.out[0]) && seen.ended.count(1) == 1; });
    const Clock::time_point asked = Clock::now();
    group.askToStop(StopRequest::kEnd);
    takeWhatIsThere(group, seen);
    group.discard(0);
    group.discard(1);
    takeRest(group, seen);

    EXPECT_LT(Clock::now() - asked, kLongGrace / 2);
    EXPECT_EQ(seen.ended.count(0), 0u);
    EXPECT_TRUE(seen.killed.empty());
    EXPECT_TRUE(endsSoon(pidIn(seen.out[0])));
    EXPECT_TRUE(endsSoon(pidIn(seen.out[1])));
}

TEST(ProcessGroupTest, DiscardedStepsLeaveNoZombiesAndNoDescriptorsWhileAnotherRunsOn) {
    const TempDir dir;
    ProcessGroup group(kLongGrace);
    Seen seen;

    group.start(findShell(), "echo ready; until [ -e go ]; do sleep 0.01; done; echo on", dir.path(), {});
    takeUntil(group, seen, [&] { return hasLine(seen.out[0]); });
    const int before = openDescriptors();
    for (int i = 0; i < 100; ++i) {
        const bool ends_first = i % 2 == 0;
        const StepId id = group.start(findShell(), ends_first ? "exit 0" : "exec sleep 60", dir.path(), {});
        if (ends_first) {
            takeUntil(group, seen, [&] { return seen.ended.count(id) == 1; });
        }
        group.discard(id);
    }
    const int after = openDescriptors();
    const bool has_zombie = hasZombieChild();
    dir.write("go", "");
    takeUntil(group, seen, [&] { return seen.ended.count(0) == 1; });

    EXPECT_EQ(after, before);
    EXPECT_FALSE(has_zombie);
    EXPECT_EQ(seen.out[0], "ready\non\n");
}

TEST(ProcessGroupTest, EverySigintIsAnInterruptAndStopsNothing) {
    const TempDir dir;
    ProcessGroup group(kLongGrace);
    Seen seen;

    group.start(findShell(), "echo ready; until [ -e go ]; do sleep 0.01; done; echo on", dir.path(), {});
    takeUntil(group, seen, [&] { return hasLine(seen.out[0]); });
    kill(getpid(), SIGINT);
    kill(getpid(), SIGINT);
    takeUntil(group, seen, [&] { return seen.interrupted == 2; });
    dir.write("go", "");
    takeUntilEnded(group, seen, 1);
    group.askToStop(StopRequest::kEnd);
    kill(getpid(), SIGINT);
    takeRest(group, seen);

    EXPECT_EQ(seen.out[0], "ready\non\n");
    EXPECT_EQ(seen.interrupted, 3);
    EXPECT_EQ(seen.end_requested, 0);
}

TEST(ProcessGroupTest, SigtermSighupAndSigquitAreRequestsToEnd) {
    const ScopedSignalAction hangup(SIGHUP, SIG_DFL);
    ProcessGroup group(kLongGrace);
    Seen seen;

    for (const int signal : {SIGTERM, SIGHUP, SIGQUIT}) {
        kill(getpid(), signal);
        const std::optional<ProcessGroup::Event> event = group.next();

        ASSERT_TRUE(event.has_value());
        EXPECT_TRUE(std::holds_alternative<ProcessGroup::EndRequested>(*event)) << signal;
    }
}

TEST(ProcessGroupTest, AnIgnoredSighupStaysIgnoredAlsoInTheSteps) {
    const TempDir dir;
    const ScopedSignalAction ignored(SIGHUP, SIG_IGN);
    ProcessGroup group(kLongGrace);
    Seen seen;

    kill(getpid(), SIGHUP);
    group.start(findShell(), "kill -HUP $$; echo survived", dir.path(), {});
    takeUntilEnded(group, seen, 1);
    group.askToStop(StopRequest::kEnd);
    takeRest(group, seen);

    EXPECT_EQ(seen.end_requested, 0);
    EXPECT_EQ(seen.out[0], "survived\n");
}

TEST(ProcessGroupTest, StepsStartWithTheSignalHandlingNotchHad) {
    const TempDir dir;
    const ScopedSignalAction hangup(SIGHUP, SIG_DFL);
    const ScopedSignalAction closed_pipe(SIGPIPE, SIG_DFL);
    const ScopedSignalAction handled(SIGTERM, countSignal);
    ProcessGroup group(kLongGrace);
    Seen seen;

    // sleep is what gets the signal, since bash ignores SIGQUIT itself. It is sent
    // until sleep has taken the place of the Shell.
    const std::vector<int> signals = {SIGINT, SIGQUIT, SIGTERM, SIGHUP, SIGPIPE};
    for (const int signal : signals) {
        group.start(findShell(), "(while :; do sleep 0.01; kill -" + std::to_string(signal) + " $$; done) & exec sleep 5", dir.path(), {});
    }
    takeUntilEnded(group, seen, signals.size());

    EXPECT_EQ(seen.ended[0][0].end, End::kInterrupted);
    for (StepId id = 1; id < signals.size(); ++id) {
        EXPECT_EQ(seen.ended[id][0].end, End::kSignaled) << signals[id];
        EXPECT_EQ(seen.ended[id][0].code, signals[id]);
    }
}

TEST(ProcessGroupTest, AStepInheritsAnIgnoredSigpipeAndABlockedSignal) {
    const TempDir dir;
    const ScopedSignalAction ignored(SIGPIPE, SIG_IGN);
    const ScopedBlockedSignal blocked(SIGUSR1);
    ProcessGroup group(kLongGrace);
    Seen seen;

    group.start(findShell(), "kill -PIPE $$; kill -USR1 $$; echo survived", dir.path(), {});
    takeUntilEnded(group, seen, 1);

    EXPECT_EQ(seen.out[0], "survived\n");
}

TEST(ProcessGroupTest, StepsAreSeenToEndWhenSigchldWasBlocked) {
    const TempDir dir;
    const ScopedBlockedSignal blocked(SIGCHLD);
    Seen seen;

    {
        ProcessGroup group(kLongGrace);
        group.start(findShell(), "exec >&- 2>&-; sleep 0.05", dir.path(), {});
        takeUntilEnded(group, seen, 1);
    }

    sigset_t mask;
    sigprocmask(SIG_BLOCK, nullptr, &mask);
    EXPECT_EQ(sigismember(&mask, SIGCHLD), 1);
}

TEST(ProcessGroupTest, WritingToAClosedPipeIsAnError) {
    const ProcessGroup group(kLongGrace);
    int fds[2];
    ASSERT_EQ(pipe(fds), 0);
    close(fds[0]);

    const ssize_t written = write(fds[1], "x", 1);
    const int error = errno;
    close(fds[1]);

    EXPECT_EQ(written, -1);
    EXPECT_EQ(error, EPIPE);
}

TEST(ProcessGroupTest, DestroyingItKillsWhatStillRuns) {
    const TempDir dir;
    Seen seen;

    {
        ProcessGroup group(kLongGrace);
        group.start(findShell(), "trap '' TERM; echo $$; while :; do sleep 0.01; done", dir.path(), {});
        group.start(findShell(), "trap '' TERM; sleep 60 & echo $!", dir.path(), {});
        takeUntil(group, seen, [&] { return hasLine(seen.out[0]) && seen.ended.count(1) == 1; });
    }

    EXPECT_TRUE(endsSoon(pidIn(seen.out[0])));
    EXPECT_TRUE(endsSoon(pidIn(seen.out[1])));
}

TEST(ProcessGroupTest, DestroyingItRestoresTheSignalHandling) {
    const std::vector<int> signals = {SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGCHLD, SIGPIPE};
    const ScopedSignalAction handled(SIGINT, countSignal);
    std::vector<void (*)(int)> before;
    for (const int signal : signals) {
        before.push_back(handlerOf(signal));
    }

    {
        const ProcessGroup group(kLongGrace);
    }

    for (std::size_t i = 0; i < signals.size(); ++i) {
        EXPECT_EQ(handlerOf(signals[i]), before[i]) << signals[i];
    }
}

TEST(ProcessGroupTest, DestroyingItRaisesOnlyTheSignalsThatWereNotReported) {
    const ScopedSignalAction interrupt(SIGINT, countSignal);
    const ScopedSignalAction terminate(SIGTERM, countSignal);
    signals_caught = 0;

    {
        ProcessGroup group(kLongGrace);
        kill(getpid(), SIGTERM);
        EXPECT_TRUE(group.next().has_value());
        kill(getpid(), SIGINT);
        kill(getpid(), SIGINT);
        EXPECT_TRUE(group.next().has_value());
        EXPECT_EQ(signals_caught, 0);
    }

    EXPECT_EQ(signals_caught, 1);
}

TEST(ProcessGroupTest, EndNotchEndsItByTheSignalOfTheLastRequest) {
    const int status = statusOfFork([] {
        ProcessGroup group(kLongGrace);
        kill(getpid(), SIGHUP);
        group.next();
        kill(getpid(), SIGTERM);
        group.next();
        group.askToStop(StopRequest::kEnd);
        group.next();
        group.endNotch();
    });

    ASSERT_TRUE(WIFSIGNALED(status));
    EXPECT_EQ(WTERMSIG(status), SIGTERM);
}

#ifdef __linux__

// Runs child in a fork as statusOfFork does, and ends it by SIGALRM when it takes
// too long. Expects that child returns true.
void expectInFork(const std::function<bool()> &child) {
    const int status = statusOfFork([&] {
        alarm(30);
        _exit(child() ? 0 : 1);
    });

    EXPECT_TRUE(WIFEXITED(status)) << "ended by signal " << WTERMSIG(status);
    EXPECT_EQ(WEXITSTATUS(status), 0);
}

// From here on, no process can be signalled by this one: kill fails with EPERM, as
// it does for a process of another user. Returns false when that can't be arranged.
bool forbidKill() {
    sock_filter instructions[] = {
            BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)),
            BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_kill, 0, 1),
            BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM),
            BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    const sock_fprog filter{sizeof(instructions) / sizeof(instructions[0]), instructions};

    return prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0 && prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &filter) == 0;
}

// Whether forbidKill works here, tried in a process of its own.
bool canForbidKill() {
    const int status = statusOfFork([] { _exit(forbidKill() && kill(getpid(), 0) != 0 && errno == EPERM ? 0 : 1); });
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

// A Step that goes on until the file go is there, for at most half a minute.
const std::string kUntilGo = "n=0; while [ ! -e go ] && [ $n -lt 600 ]; do sleep 0.05; n=$((n+1)); done";

TEST(ProcessGroupTest, EndedProcessesThatNobodyReapsAreNotWaitedFor) {
    const TempDir dir;

    // The fork gets the orphans of its Steps and doesn't wait for them, like a
    // process 1 that doesn't in a container.
    expectInFork([&] {
        if (prctl(PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0) != 0) return false;

        ProcessGroup group(kLongGrace);
        Seen seen;
        group.start(findShell(), "sleep 60 & echo $!", dir.path(), {});
        takeUntilEnded(group, seen, 1);
        const Clock::time_point asked = Clock::now();
        group.askToStop(StopRequest::kEnd);
        takeRest(group, seen);

        const bool is_zombie = kill(pidIn(seen.out[0]), 0) == 0;
        return is_zombie && seen.killed.empty() && Clock::now() - asked < kLongGrace / 2;
    });
}

TEST(ProcessGroupTest, AProcessThatStillRunsIsKilledAlsoNextToEndedOnesThatNobodyReaps) {
    const TempDir dir;

    expectInFork([&] {
        if (prctl(PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0) != 0) return false;

        ProcessGroup group(kShortGrace);
        Seen seen;
        group.start(findShell(), "sleep 60 & trap '' TERM; sleep 60 & echo ready", dir.path(), {});
        takeUntilEnded(group, seen, 1);
        group.askToStop(StopRequest::kEnd);
        takeRest(group, seen);

        return seen.killed == std::vector<StepId>{0};
    });
}

TEST(ProcessGroupTest, AShellThatNotchMayNotSignalIsNotWaitedForAfterTheGracePeriod) {
    if (!canForbidKill()) GTEST_SKIP() << "seccomp filters don't work here";
    const TempDir dir;

    expectInFork([&] {
        ProcessGroup group(kShortGrace);
        Seen seen;
        group.start(findShell(), "echo ready; " + kUntilGo, dir.path(), {});
        takeUntil(group, seen, [&] { return hasLine(seen.out[0]); });
        if (!forbidKill()) return false;

        const Clock::time_point asked = Clock::now();
        group.askToStop(StopRequest::kEnd);
        takeRest(group, seen);

        return seen.killed.empty() && seen.ended.empty() && Clock::now() - asked >= kShortGrace;
    });
    dir.write("go", "");
}

TEST(ProcessGroupTest, KillAllDoesNotWaitForAShellThatNotchMayNotSignal) {
    if (!canForbidKill()) GTEST_SKIP() << "seccomp filters don't work here";
    const TempDir dir;

    expectInFork([&] {
        ProcessGroup group(kLongGrace);
        Seen seen;
        group.start(findShell(), "echo ready; " + kUntilGo, dir.path(), {});
        takeUntil(group, seen, [&] { return hasLine(seen.out[0]); });
        if (!forbidKill()) return false;

        group.askToStop(StopRequest::kEnd);
        group.killAll();
        takeRest(group, seen);

        return seen.killed.empty() && seen.ended.empty();
    });
    dir.write("go", "");
}

TEST(ProcessGroupTest, WhatNotchMayNotSignalGetsTheGracePeriodToEndByItself) {
    if (!canForbidKill()) GTEST_SKIP() << "seccomp filters don't work here";
    const TempDir dir;

    // After forbidKill a group that is gone also gives EPERM. As an orphan that nobody
    // reaps, the ended process can still be seen to have ended.
    expectInFork([&] {
        if (prctl(PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0) != 0) return false;

        ProcessGroup group(kLongGrace);
        Seen seen;
        group.start(findShell(), "(" + kUntilGo + "; echo last) & echo first", dir.path(), {});
        takeUntilEnded(group, seen, 1);
        if (!forbidKill()) return false;

        const Clock::time_point asked = Clock::now();
        group.askToStop(StopRequest::kEnd);
        dir.write("go", "");
        takeRest(group, seen);

        return seen.killed.empty() && seen.out[0] == "first\nlast\n" && Clock::now() - asked < kLongGrace / 2;
    });
}

TEST(ProcessGroupTest, WhatNotchMayNotSignalIsNotReportedAsKilled) {
    if (!canForbidKill()) GTEST_SKIP() << "seccomp filters don't work here";
    const TempDir dir;

    expectInFork([&] {
        ProcessGroup group(kShortGrace);
        Seen seen;
        group.start(findShell(), "(" + kUntilGo + ") & echo ready", dir.path(), {});
        takeUntilEnded(group, seen, 1);
        if (!forbidKill()) return false;

        const Clock::time_point asked = Clock::now();
        group.askToStop(StopRequest::kEnd);
        takeRest(group, seen);

        return seen.killed.empty() && Clock::now() - asked >= kShortGrace;
    });
    dir.write("go", "");
}

TEST(ProcessGroupTest, DiscardDoesNotWaitForAShellThatNotchMayNotSignalAndFreesItOnceItEnds) {
    if (!canForbidKill()) GTEST_SKIP() << "seccomp filters don't work here";
    const TempDir dir;

    expectInFork([&] {
        ProcessGroup group(kLongGrace);
        Seen seen;
        const int before = openDescriptors();
        group.start(findShell(), "echo ready; " + kUntilGo, dir.path(), {});
        takeUntil(group, seen, [&] { return hasLine(seen.out[0]); });
        if (!forbidKill()) return false;

        group.discard(0);
        siginfo_t info{};
        const bool still_runs = waitid(P_ALL, 0, &info, WEXITED | WNOHANG | WNOWAIT) == 0 && info.si_pid == 0;
        const bool is_closed = openDescriptors() == before;

        // Without any child left, waitid fails.
        dir.write("go", "");
        const Clock::time_point deadline = Clock::now() + kLongGrace;
        while (waitid(P_ALL, 0, &info, WEXITED | WNOHANG | WNOWAIT) == 0 && Clock::now() < deadline) {
            seen.add(group.next(Clock::now() + 10ms).value());
        }

        return still_runs && is_closed && Clock::now() < deadline && seen.ended.empty();
    });
}

TEST(ProcessGroupTest, NeitherAStopNorTheDestructorWaitsForADiscardedShellThatNotchMayNotSignal) {
    if (!canForbidKill()) GTEST_SKIP() << "seccomp filters don't work here";
    const TempDir dir;

    expectInFork([&] {
        const Clock::time_point started = Clock::now();
        {
            ProcessGroup group(kLongGrace);
            Seen seen;
            group.start(findShell(), "echo ready; " + kUntilGo, dir.path(), {});
            takeUntil(group, seen, [&] { return hasLine(seen.out[0]); });
            if (!forbidKill()) return false;

            group.discard(0);
            group.askToStop(StopRequest::kEnd);
            takeRest(group, seen);
        }

        return Clock::now() - started < kLongGrace / 2;
    });
    dir.write("go", "");
}

#endif

TEST(ProcessGroupTest, StepsInheritNoDescriptorsOfTheGroup) {
    const TempDir dir;
    const std::string step = "for fd in 3 4 5 6 7 8 9; do if (: >&$fd) 2>/dev/null || (: <&$fd) 2>/dev/null; then echo $fd; fi; done";
    std::string expected;
    for (int fd = 3; fd <= 9; ++fd) {
        const int flags = fcntl(fd, F_GETFD);
        if (flags >= 0 && (flags & FD_CLOEXEC) == 0) {
            expected += std::to_string(fd) + "\n";
        }
    }
    ProcessGroup group(kLongGrace);
    Seen seen;

    group.start(findShell(), step, dir.path(), {});
    group.start(findShell(), step, dir.path(), {});
    takeUntilEnded(group, seen, 2);

    EXPECT_EQ(seen.out[0], expected);
    EXPECT_EQ(seen.out[1], expected);
}

TEST(ProcessGroupTest, ItClosesItsDescriptors) {
    const TempDir dir;
    const int before = openDescriptors();

    {
        ProcessGroup group(kLongGrace);
        Seen seen;
        group.start(findShell(), "echo text", dir.path(), {});
        EXPECT_THROW(group.start(findShell(), "exit 0", dir.path() / "missing", {}), StepStartError);
        takeUntilEnded(group, seen, 1);
        group.start(findShell(), "sleep 60", dir.path(), {});
    }

    EXPECT_EQ(openDescriptors(), before);
}

TEST(ProcessGroupTest, MoreStepsCanRunInTurnThanDescriptorsMayBeOpen) {
    constexpr std::size_t kLimit = 64;
    constexpr std::size_t kSteps = 2 * kLimit;
    const TempDir dir;
    const ScopedDescriptorLimit limit(kLimit);
    ASSERT_TRUE(limit.ok());
    ProcessGroup group(kLongGrace);
    Seen seen;

    for (std::size_t count = 1; count <= kSteps; ++count) {
        ASSERT_NO_THROW(group.start(findShell(), "exit 0", dir.path(), {})) << "Step " << count;
        takeUntilEnded(group, seen, count);
    }

    EXPECT_EQ(seen.ended.size(), kSteps);
}

}  // namespace
}  // namespace notch
