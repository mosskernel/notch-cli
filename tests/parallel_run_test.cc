#include "notch/parallel_run.h"

#ifndef _WIN32
#include <errno.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/types.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "notch/cli.h"
#include "notch/process.h"
#include "notch/project.h"
#include "test_support.h"

namespace notch {
namespace {

using namespace std::chrono_literals;

// So long that a test in which it runs out fails or is noticed.
constexpr std::chrono::milliseconds kLongGrace = 20s;

// A Step that runs for a minute, unless it is stopped.
const std::string kIdle = "n=0; while [ $n -lt 1200 ]; do sleep 0.05; n=$((n+1)); done";

// A Step that ends once file exists, or fails when that takes too long.
std::string waitFor(const std::string &file) {
    return "n=0; while [ ! -f " + file + " ] && [ $n -lt 400 ]; do sleep 0.05; n=$((n+1)); done; [ -f " + file + " ]";
}

// Keeps what is written, and does something once certain texts have been flushed.
class WatchedBuffer : public std::stringbuf {
public:
    // Does action once everything in shown is there. Several are done in the order added.
    void whenShown(std::vector<std::string> shown, std::function<void()> action) {
        reactions_.push_back({std::move(shown), std::move(action)});
    }

    // Makes every later flush fail.
    void breakDown() { broken_ = true; }

protected:
    int sync() override {
        while (!broken_ && !reactions_.empty() && isShown(reactions_.front().shown)) {
            const std::function<void()> action = std::move(reactions_.front().action);
            reactions_.pop_front();
            action();
        }

        return broken_ ? -1 : 0;
    }

private:
    struct Reaction {
        std::vector<std::string> shown;
        std::function<void()> action;
    };

    bool isShown(const std::vector<std::string> &texts) const {
        const std::string content = str();
        return std::all_of(texts.begin(), texts.end(), [&](const std::string &text) { return content.find(text) != std::string::npos; });
    }

    std::deque<Reaction> reactions_;
    bool broken_ = false;
};

// Runs Targets at the same time, in a TempDir, through the real Shell.
class ParallelRunTest : public ::testing::Test {
protected:
    void SetUp() override {
        if (findShell().kind == ShellKind::kCmd) GTEST_SKIP() << "these Steps use sh syntax";
    }

    void addTarget(const std::string &name, const std::vector<std::string> &steps,
                   const std::filesystem::path &cwd = {}, const std::map<std::string, std::string> &env = {}) {
        targets_.push_back(Target{name, "", steps, cwd, env, {}});
    }

    // Runs every Target that was added, and returns the exit code.
    int runAll(std::chrono::milliseconds grace_period = kLongGrace) {
        ParallelStage stage;
        std::size_t width = 0;
        for (const Target &target : targets_) {
            stage.targets.push_back({target.name, &target, root_.path()});
            width = std::max(width, target.name.size());
        }

        ParallelOptions options;
        options.grace_period = grace_period;

        return runParallel({&stage, 1}, width, options, findShell(), out_, log_).exit_code;
    }

    // The content of file in the folder, or empty when it can't be read.
    std::string read(const std::string &file) const {
        std::ifstream stream(root_.path() / file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    }

    bool exists(const std::string &file) const { return std::filesystem::exists(root_.path() / file); }

    std::string out() const { return out_buffer_.str(); }

    // The log without the echo lines, which repeat whole Steps.
    std::string log() const {
        std::istringstream lines(log_buffer_.str());
        std::string rest;
        for (std::string line; std::getline(lines, line);) {
            if (!line.starts_with("> ")) {
                rest += line + '\n';
            }
        }

        return rest;
    }

    // The lines of the log that notch itself wrote, without the echo lines.
    std::string linesOfNotch() const {
        std::istringstream lines(log());
        std::string own;
        for (std::string line; std::getline(lines, line);) {
            if (line.starts_with("notch: ")) {
                own += line + '\n';
            }
        }

        return own;
    }

    TempDir root_;
    std::deque<Target> targets_;
    WatchedBuffer out_buffer_;
    WatchedBuffer log_buffer_;
    std::ostream out_{&out_buffer_};
    std::ostream log_{&log_buffer_};
};

TEST_F(ParallelRunTest, TargetsThatWaitForEachOtherBothSucceed) {
    addTarget("a", {"touch a.txt; " + waitFor("b.txt")});
    addTarget("b", {"touch b.txt; " + waitFor("a.txt")});

    const int code = runAll();

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(log(), "");
}

TEST_F(ParallelRunTest, EveryStepIsEchoedAndTheFirstOnesInListOrder) {
    addTarget("b", {"true"});
    addTarget("a", {"true"});

    const int code = runAll();

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(log_buffer_.str(), "> b: true\n> a: true\n");
}

TEST_F(ParallelRunTest, OneTargetRunsItsStepsInOrderWhileAnotherRuns) {
    addTarget("a", {"echo 1 >> order.txt", "echo 2 >> order.txt; touch done.txt"});
    addTarget("b", {waitFor("done.txt")});

    const int code = runAll();

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(read("order.txt"), "1\n2\n");
}

TEST_F(ParallelRunTest, ASingleTargetStillGetsPrefixes) {
    addTarget("only", {"echo hello"});

    const int code = runAll();

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(out(), "only | hello\n");
}

TEST_F(ParallelRunTest, EachTargetHasItsOwnCwdAndEnv) {
    root_.mkdir("one");
    root_.mkdir("two");
    addTarget("a", {"echo \"$NOTCH_A-$NOTCH_B\" > env.txt"}, "one", {{"NOTCH_A", "a"}});
    addTarget("b", {"echo \"$NOTCH_A-$NOTCH_B\" > env.txt"}, "two", {{"NOTCH_B", "b"}});

    const int code = runAll();

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(read("one/env.txt"), "a-\n");
    EXPECT_EQ(read("two/env.txt"), "-b\n");
}

TEST_F(ParallelRunTest, StdoutAndStderrStayApartWithPaddedPrefixes) {
    addTarget("api", {"echo to-out; echo to-err >&2"});
    addTarget("frontend", {"true"});

    const int code = runAll();

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(out(), "api      | to-out\n");
    EXPECT_EQ(log(), "api      | to-err\n");
}

TEST_F(ParallelRunTest, ALastLineWithoutNewlineAndAnEmptyLineAreShown) {
    addTarget("a", {"echo; printf first", "printf second"});

    const int code = runAll();

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(out(), "a | \na | first\na | second\n");
}

TEST_F(ParallelRunTest, LinesOfTwoBusyTargetsStayWholeAndInOrder) {
    const std::string step = "i=0; while [ $i -lt 10000 ]; do echo \"line $i\"; i=$((i+1)); done";
    addTarget("a", {step});
    addTarget("b", {step});

    const int code = runAll();

    EXPECT_EQ(code, kExitOk);
    std::map<std::string, int> next;
    std::istringstream lines(out());
    for (std::string line; std::getline(lines, line);) {
        const std::string name = line.substr(0, 1);
        ASSERT_EQ(line, name + " | line " + std::to_string(next[name]));
        ++next[name];
    }
    EXPECT_EQ(next, (std::map<std::string, int>{{"a", 10000}, {"b", 10000}}));
}

TEST_F(ParallelRunTest, ALineIsShownWhileItsProcessStillRuns) {
    out_buffer_.whenShown({"a | ready\n"}, [this] { root_.write("shown.txt", ""); });
    addTarget("a", {"echo ready; " + waitFor("shown.txt")});

    const int code = runAll();

    EXPECT_EQ(code, kExitOk);
    EXPECT_TRUE(exists("shown.txt"));
}

TEST_F(ParallelRunTest, WhenTheLastTargetFailsThereIsNoStoppingLine) {
    addTarget("a", {"touch a.txt"});
    addTarget("b", {"true", waitFor("a.txt") + "; sleep 1; printf oops >&2; exit 3"});

    const int code = runAll();

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(log(), "b | oops\nnotch: target 'b' failed: step 2 exited with 3\n");
}

TEST_F(ParallelRunTest, AFirstTargetThatCannotStartKeepsTheOthersFromStarting) {
    addTarget("a", {"true"}, "missing");
    addTarget("b", {"touch b.txt"});
    addTarget("c", {"touch c.txt"});

    const int code = runAll();

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(log_buffer_.str().find("> a: true\nnotch: target 'a' failed: cannot run step 1: "), 0U);
    EXPECT_TRUE(log().ends_with("\nnotch: stopping 'b', 'c'\n")) << log();
    EXPECT_FALSE(exists("b.txt"));
    EXPECT_FALSE(exists("c.txt"));
}

TEST_F(ParallelRunTest, ALogThatCannotBeWrittenKeepsEverythingFromStarting) {
    log_buffer_.breakDown();
    addTarget("a", {"touch a.txt"});

    const int code = runAll();

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_FALSE(exists("a.txt"));
}

TEST_F(ParallelRunTest, OutputOfTheLastStepThatCannotBeWrittenIsAFailure) {
    log_buffer_.whenShown({"a | now"}, [this] { out_buffer_.breakDown(); });
    addTarget("a", {"echo now >&2; printf lost"});

    const int code = runAll();

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(log(), "a | now\n");
}

// What stops processes that go on needs signals: on Windows, sh.exe only takes part
// in that when the tests run on a console.
#ifndef _WIN32

// Goes before a trap for SIGTERM: a Shell may write to stderr that its sleep was
// terminated too.
const std::string kSilent = "exec 2>/dev/null; ";

// A Step that says "ready", and on signal "stopping" before it exits with 0.
std::string stopsOn(const std::string &signal) {
    return kSilent + "trap 'echo stopping; exit 0' " + signal + "; echo ready; touch ready.txt; " + kIdle;
}

// A Step that says "ready", and ignores every request to stop.
const std::string kStubborn = "trap '' TERM INT; echo ready; touch stubborn.txt; " + kIdle;

// Starts step in the background of a Shell that then ends, once file exists.
std::string leaveBehind(const std::string &step, const std::string &file) {
    return "{ " + step + "; } & echo $! > left.pid; " + waitFor(file);
}

// Whether the process whose id is in text ends soon: a killed one that isn't
// notch's own child may take a moment to disappear.
bool isGone(const std::string &text) {
    if (text.empty()) {
        ADD_FAILURE() << "there is no process id";
        return false;
    }

    const auto pid = static_cast<pid_t>(std::stol(text));
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (kill(pid, 0) == 0) {
        if (std::chrono::steady_clock::now() > deadline) return false;

        std::this_thread::sleep_for(2ms);
    }

    return errno == ESRCH;
}

TEST_F(ParallelRunTest, AFailureStopsTheOthersInListOrder) {
    addTarget("a", {"echo $$ > a.pid; " + kIdle});
    addTarget("b", {waitFor("a.pid") + "; " + waitFor("c.pid") + "; exit 3"});
    addTarget("c", {"echo $$ > c.pid; " + kIdle});

    const int code = runAll();

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(log(), "notch: target 'b' failed: step 1 exited with 3\nnotch: stopping 'a', 'c'\n");
    EXPECT_TRUE(isGone(read("a.pid")));
    EXPECT_TRUE(isGone(read("c.pid")));
}

TEST_F(ParallelRunTest, AStepKilledByASignalIsAFailure) {
    addTarget("a", {"kill -TERM $$"});

    const int code = runAll();

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(log(), "notch: target 'a' failed: step 1 was killed by signal 15\n");
}

TEST_F(ParallelRunTest, AFinishedTargetIsNotNamedInTheStoppingLine) {
    addTarget("a", {"touch a.txt"});
    addTarget("b", {"touch ready.txt; " + kIdle});
    addTarget("c", {waitFor("a.txt") + "; " + waitFor("ready.txt") + "; sleep 1; exit 1"});

    const int code = runAll();

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(log(), "notch: target 'c' failed: step 1 exited with 1\nnotch: stopping 'b'\n");
}

TEST_F(ParallelRunTest, ALaterTargetThatCannotStartStopsTheRunningOnes) {
    addTarget("a", {kIdle});
    addTarget("b", {"true"}, "missing");

    const int code = runAll();

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(log().find("notch: target 'b' failed: cannot run step 1: "), 0U);
    EXPECT_TRUE(log().ends_with("\nnotch: stopping 'a'\n")) << log();
}

TEST_F(ParallelRunTest, NoFurtherStepStartsAfterAFailure) {
    addTarget("a", {stopsOn("TERM"), "touch second.txt"});
    addTarget("b", {waitFor("ready.txt") + "; exit 1"});

    const int code = runAll();

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_FALSE(exists("second.txt"));
    EXPECT_EQ(out(), "a | ready\na | stopping\n");
    EXPECT_EQ(log(), "notch: target 'b' failed: step 1 exited with 1\nnotch: stopping 'a'\n");
}

TEST_F(ParallelRunTest, OnlyTheFirstFailureIsReported) {
    addTarget("a", {kSilent + "trap 'printf bye; exit 5' TERM; touch ready.txt; " + kIdle});
    addTarget("b", {waitFor("ready.txt") + "; exit 1"});

    const int code = runAll();

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(out(), "a | bye\n");
    EXPECT_EQ(log(), "notch: target 'b' failed: step 1 exited with 1\nnotch: stopping 'a'\n");
}

TEST_F(ParallelRunTest, WhatIgnoresTheRequestIsKilledAfterTheGracePeriod) {
    addTarget("a", {"echo $$ > a.pid; " + kStubborn});
    addTarget("b", {waitFor("stubborn.txt") + "; exit 1"});

    const int code = runAll(1s);

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(log(),
              "notch: target 'b' failed: step 1 exited with 1\n"
              "notch: stopping 'a'\n"
              "notch: killed 'a': still running after 1 seconds\n");
    EXPECT_TRUE(isGone(read("a.pid")));
}

TEST_F(ParallelRunTest, WhatASuccessfulTargetLeftBehindIsStopped) {
    addTarget("a", {leaveBehind("touch started.txt; " + kIdle, "started.txt")});

    const int code = runAll();

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(log(), "");
    EXPECT_TRUE(isGone(read("left.pid")));
}

TEST_F(ParallelRunTest, ATargetIsReportedAsKilledOnlyOnce) {
    const std::string stubborn = leaveBehind(kStubborn, "stubborn.txt");
    addTarget("a", {stubborn, "rm stubborn.txt; " + stubborn});

    const int code = runAll(100ms);

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(log(), "notch: killed 'a': still running after 0 seconds\n");
}

TEST_F(ParallelRunTest, LastWordsOfWhatWasLeftBehindAreShown) {
    addTarget("a", {leaveBehind(kSilent + "trap 'printf bye; exit' TERM; touch started.txt; " + kIdle, "started.txt")});

    const int code = runAll();

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(out(), "a | bye\n");
}

TEST_F(ParallelRunTest, LastWordsThatCannotBeWrittenAreAFailure) {
    log_buffer_.whenShown({"a | stopping"}, [this] { out_buffer_.breakDown(); });
    addTarget("a", {leaveBehind("trap 'echo stopping >&2; printf lost; exit' TERM; touch started.txt; " + kIdle, "started.txt")});

    const int code = runAll();

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(log().find("notch: "), std::string::npos) << log();
}

TEST_F(ParallelRunTest, StdinGivesNeitherInputNorItsEnd) {
    addTarget("a", {"touch reading.txt; read -r line; echo returned"});
    addTarget("b", {waitFor("reading.txt") + "; sleep 0.3; exit 1"});

    const int code = runAll();

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(out(), "");
}

TEST_F(ParallelRunTest, OutputThatCannotBeWrittenStopsEverythingWithoutALine) {
    out_buffer_.whenShown({"a | lost"}, [this] { out_buffer_.breakDown(); });
    addTarget("a", {"echo $$ > a.pid; echo lost; " + kIdle});

    const int code = runAll();

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(log(), "");
    EXPECT_TRUE(isGone(read("a.pid")));
}

TEST_F(ParallelRunTest, AStepEndedByAnInterruptStopsTheOthersWithAnInterrupt) {
    addTarget("a", {stopsOn("INT")});
    addTarget("b", {waitFor("ready.txt") + "; kill -INT $$"});

    const int code = runAll();

    EXPECT_EQ(code, kExitInterrupted);
    EXPECT_EQ(out(), "a | ready\na | stopping\n");
    EXPECT_EQ(log(), "notch: interrupted\n");
}

TEST_F(ParallelRunTest, TheFirstCtrlCAfterAStepEndedByAnotherInterruptKillsAtOnce) {
    out_buffer_.whenShown({"a | asked"}, [] { raise(SIGINT); });
    addTarget("a", {"trap 'echo asked' INT; touch ready.txt; " + kIdle});
    addTarget("b", {waitFor("ready.txt") + "; kill -INT $$"});

    const int code = runAll();

    EXPECT_EQ(code, kExitInterrupted);
    EXPECT_EQ(linesOfNotch(), "notch: interrupted\n");
}

TEST_F(ParallelRunTest, CtrlCStopsEverythingAlsoWhenTheProcessesExitWithZero) {
    out_buffer_.whenShown({"a | ready", "b | ready"}, [] { raise(SIGINT); });
    addTarget("a", {stopsOn("INT"), "touch second.txt"});
    addTarget("b", {stopsOn("INT")});

    const int code = runAll();

    EXPECT_EQ(code, kExitInterrupted);
    EXPECT_EQ(log(), "notch: interrupted\n");
    EXPECT_FALSE(exists("second.txt"));
}

TEST_F(ParallelRunTest, LastWordsThatCannotBeWrittenAfterCtrlCAreStillAnInterrupt) {
    out_buffer_.whenShown({"a | ready"}, [] { raise(SIGINT); });
    log_buffer_.whenShown({"a | stopping"}, [this] { out_buffer_.breakDown(); });
    addTarget("a", {"trap 'echo stopping >&2; printf lost; exit' INT; echo ready; " + kIdle});

    const int code = runAll();

    EXPECT_EQ(code, kExitInterrupted);
    EXPECT_EQ(linesOfNotch(), "notch: interrupted\n");
}

TEST_F(ParallelRunTest, ASecondCtrlCKillsAtOnce) {
    out_buffer_.whenShown({"a | ready", "b | ready"}, [] { raise(SIGINT); });
    out_buffer_.whenShown({"b | stopping"}, [] { raise(SIGINT); });
    addTarget("a", {"echo $$ > a.pid; " + kStubborn});
    addTarget("b", {stopsOn("INT")});

    const int code = runAll();

    EXPECT_EQ(code, kExitInterrupted);
    EXPECT_EQ(log(), "notch: interrupted\n");
    EXPECT_TRUE(isGone(read("a.pid")));
}

TEST_F(ParallelRunTest, CtrlCAfterAFailureKillsAtOnceAndStaysAFailure) {
    out_buffer_.whenShown({"b | stopping"}, [] { raise(SIGINT); });
    addTarget("a", {"echo $$ > a.pid; " + kStubborn});
    addTarget("b", {stopsOn("TERM")});
    addTarget("c", {waitFor("stubborn.txt") + "; " + waitFor("ready.txt") + "; exit 3"});

    const int code = runAll();

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(log(), "notch: target 'c' failed: step 1 exited with 3\nnotch: stopping 'a', 'b'\n");
    EXPECT_TRUE(isGone(read("a.pid")));
}

TEST_F(ParallelRunTest, CtrlCWhileLeftoversAreStoppedIsAnInterrupt) {
    out_buffer_.whenShown({"a | stopping"}, [] { raise(SIGINT); });
    addTarget("a", {leaveBehind(kSilent + "trap 'echo stopping' TERM; touch started.txt; " + kIdle, "started.txt")});

    const int code = runAll();

    EXPECT_EQ(code, kExitInterrupted);
    EXPECT_EQ(log(), "notch: interrupted\n");
    EXPECT_TRUE(isGone(read("left.pid")));
}

TEST_F(ParallelRunTest, ARequestToEndStopsEverythingAndThenEndsNotchByItsSignal) {
    out_buffer_.whenShown({"a | ready"}, [] { raise(SIGTERM); });
    addTarget("a", {"trap 'touch stopped.txt; exit 0' TERM; echo ready; " + kIdle});

    EXPECT_EXIT(runAll(), ::testing::KilledBySignal(SIGTERM), "");

    EXPECT_TRUE(exists("stopped.txt"));
}

TEST_F(ParallelRunTest, ARequestToEndWhileStoppingDoesNotKillAtOnce) {
    out_buffer_.whenShown({"a | stopping"}, [] { raise(SIGTERM); });
    addTarget("a", {"trap 'echo stopping; sleep 0.3; touch stopped.txt; exit 0' TERM; touch ready.txt; " + kIdle});
    addTarget("b", {waitFor("ready.txt") + "; exit 1"});

    EXPECT_EXIT(runAll(), ::testing::KilledBySignal(SIGTERM), "");

    EXPECT_TRUE(exists("stopped.txt"));
}

TEST_F(ParallelRunTest, AGroupThatCannotBeSetUpFailsTheFirstStep) {
    rlimit old_limit{};
    ASSERT_EQ(getrlimit(RLIMIT_NOFILE, &old_limit), 0);
    addTarget("a", {"touch a.txt"});
    addTarget("b", {"touch b.txt"});

    // Without descriptors there can be no pipe.
    rlimit no_descriptors = old_limit;
    no_descriptors.rlim_cur = 0;
    ASSERT_EQ(setrlimit(RLIMIT_NOFILE, &no_descriptors), 0);
    const int code = runAll();
    ASSERT_EQ(setrlimit(RLIMIT_NOFILE, &old_limit), 0);

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(log_buffer_.str().find("> a: touch a.txt\nnotch: target 'a' failed: cannot run step 1: "), 0U);
    EXPECT_TRUE(log().ends_with("\nnotch: stopping 'b'\n")) << log();
    EXPECT_FALSE(exists("a.txt"));
}

#endif

}  // namespace
}  // namespace notch
