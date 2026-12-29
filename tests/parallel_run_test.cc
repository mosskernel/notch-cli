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
#include <set>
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
#include "notch/target_arguments.h"
#include "target_check_test_support.h"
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

// Lets a Target take part in counting how many run at once: name is there while step
// runs. Give each Target its own name.
std::string whileRunning(const std::string &name, const std::string &step) {
    return "touch run." + name + "; " + step + "; rm run." + name;
}

// Adds a line to counts.txt with how many Steps in whileRunning run now.
const std::string kCountRunning = "set -- run.*; echo $# >> counts.txt";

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

// Also writes a line to the log for every finish: "(succeeded <name>)" or "(failed <name>)",
// so that the log shows what came before it.
class WritingCheck : public RecordingCheck {
public:
    WritingCheck(std::set<std::string> up_to_date, std::ostream &log)
        : RecordingCheck(std::move(up_to_date), log), log_(log) {}

    void finish(const Target &target, bool succeeded) override {
        RecordingCheck::finish(target, succeeded);
        log_ << '(' << calls().back() << ")\n"
             << std::flush;
    }

private:
    std::ostream &log_;
};

// The names of the Targets in a stage, and of those that it waits for.
struct StageNames {
    std::vector<std::string> targets;
    std::vector<std::string> waits_for = {};
};

using Names = std::vector<std::string>;

ParallelOptions withJobs(std::size_t jobs) {
    return {jobs, false, kLongGrace};
}

ParallelOptions keepGoing(std::size_t jobs, std::chrono::milliseconds grace_period = kLongGrace) {
    return {jobs, true, grace_period};
}

Names namesOf(const std::vector<const Target *> &targets) {
    Names names;
    for (const Target *target : targets) {
        names.push_back(target->name);
    }

    return names;
}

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

        AlwaysRun check;
        return runParallel({&stage, 1}, width, options, check, findShell(), out_, log_).exit_code;
    }

    // Runs the Targets that were added, in stages. args are those of the Target
    // called args_target.
    ParallelResult runStages(const std::vector<StageNames> &names, const ParallelOptions &options,
                             const std::string &args_target = "", const std::vector<std::string> &args = {}) {
        AlwaysRun check;
        return runStagesWith(check, names, options, args_target, args);
    }

    // Like runStages, with check.
    ParallelResult runStagesWith(TargetCheck &check, const std::vector<StageNames> &names, const ParallelOptions &options,
                                 const std::string &args_target = "", const std::vector<std::string> &args = {}) {
        std::vector<ParallelStage> stages;
        std::size_t width = 0;
        for (const StageNames &stage_names : names) {
            ParallelStage &stage = stages.emplace_back();
            for (const std::string &name : stage_names.targets) {
                stage.targets.push_back({name, targetNamed(name), root_.path()});
                if (name == args_target) {
                    stage.targets.back().args = args;
                }
                width = std::max(width, name.size());
            }
            for (const std::string &name : stage_names.waits_for) {
                stage.waits_for.push_back(targetNamed(name));
            }
        }

        return runParallel(stages, width, options, check, findShell(), out_, log_);
    }

    const Target *targetNamed(const std::string &name) const {
        const auto found = std::find_if(targets_.begin(), targets_.end(), [&](const Target &target) { return target.name == name; });
        return &*found;
    }

    // The names of the Targets whose Steps were echoed, one for each Step, in order.
    std::vector<std::string> echoedNames() const {
        std::istringstream lines(log_buffer_.str());
        std::vector<std::string> names;
        for (std::string line; std::getline(lines, line);) {
            if (line.starts_with("> ")) {
                names.push_back(line.substr(2, line.find(':') - 2));
            }
        }

        return names;
    }

    // The highest number in counts.txt, or 0 when there is none.
    int highestCount() const {
        std::istringstream counts(read("counts.txt"));
        int highest = 0;
        for (int count = 0; counts >> count;) {
            highest = std::max(highest, count);
        }

        return highest;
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

TEST_F(ParallelRunTest, StagesRunAtTheSameTimeWithEnoughJobs) {
    addTarget("a", {"touch a.txt; " + waitFor("b.txt")});
    addTarget("b", {"touch b.txt; " + waitFor("a.txt")});

    const ParallelResult result = runStages({{{"a"}}, {{"b"}}}, withJobs(2));

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(log(), "");
}

TEST_F(ParallelRunTest, NoMoreStagesRunAtOnceThanThereAreJobs) {
    // Every Target waits until its partner runs too, so two at once are needed.
    const std::vector<std::pair<std::string, std::string>> partners = {{"a", "b"}, {"b", "a"}, {"c", "d"}, {"d", "c"}};
    for (const auto &[name, partner] : partners) {
        addTarget(name, {whileRunning(name, "touch in." + name + "; " + waitFor("in." + partner) + "; sleep 0.2; " + kCountRunning)});
    }

    const ParallelResult result = runStages({{{"a"}}, {{"b"}}, {{"c"}}, {{"d"}}}, withJobs(2));

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(highestCount(), 2);
    EXPECT_EQ(echoedNames(), (Names{"a", "b", "c", "d"}));
}

TEST_F(ParallelRunTest, WithOneJobTheStagesRunOneByOneInOrder) {
    for (const std::string name : {"c", "a", "b"}) {
        addTarget(name, {whileRunning(name, "echo " + name + " >> order.txt; sleep 0.1; " + kCountRunning)});
    }

    const ParallelResult result = runStages({{{"c"}}, {{"a"}}, {{"b"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(highestCount(), 1);
    EXPECT_EQ(read("order.txt"), "c\na\nb\n");
}

TEST_F(ParallelRunTest, ThereMayBeMoreJobsThanStages) {
    addTarget("a", {"touch a.txt"});
    addTarget("b", {"touch b.txt"});

    const ParallelResult result = runStages({{{"a"}}, {{"b"}}}, withJobs(8));

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_TRUE(exists("a.txt"));
    EXPECT_TRUE(exists("b.txt"));
}

TEST_F(ParallelRunTest, AFreedJobGoesToTheFirstReadyStage) {
    // When b ends, c still waits for a, so d is first. When a ends, c comes before e.
    addTarget("a", {waitFor("d.txt")});
    addTarget("b", {"true"});
    addTarget("c", {"touch c.txt"});
    addTarget("d", {"touch d.txt; " + waitFor("c.txt")});
    addTarget("e", {"true"});

    const ParallelResult result = runStages({{{"a"}}, {{"b"}}, {{"c"}, {"a"}}, {{"d"}}, {{"e"}}}, withJobs(2));

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(echoedNames(), (Names{"a", "b", "d", "c", "e"}));
}

TEST_F(ParallelRunTest, ADiamondRunsItsSidesTogetherBetweenItsEnds) {
    addTarget("d", {"sleep 0.1; echo d >> d.txt"});
    addTarget("b", {"[ -f d.txt ] && touch b.txt; " + waitFor("c.txt") + "; sleep 0.1; touch b.done"});
    addTarget("c", {"[ -f d.txt ] && touch c.txt; " + waitFor("b.txt") + "; sleep 0.2; touch c.done"});
    addTarget("a", {"[ -f b.done ] && [ -f c.done ]"});

    const ParallelResult result = runStages({{{"d"}}, {{"b"}, {"d"}}, {{"c"}, {"d"}}, {{"a"}, {"b", "c"}}}, withJobs(8));

    EXPECT_EQ(result.exit_code, kExitOk) << log();
    EXPECT_EQ(read("d.txt"), "d\n");
    EXPECT_EQ(echoedNames(), (Names{"d", "b", "c", "a"}));
}

TEST_F(ParallelRunTest, ATargetKeepsItsJobBetweenItsSteps) {
    addTarget("a", {"true", "true"});
    addTarget("b", {"true"});

    const ParallelResult result = runStages({{{"a"}}, {{"b"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(echoedNames(), (Names{"a", "a", "b"}));
}

TEST_F(ParallelRunTest, TheTargetArgumentsGoToTheLastStepOfTheirTargetOnly) {
    addTarget("a", {"echo first"});
    addTarget("b", {"echo one", "echo two"});

    const ParallelResult result = runStages({{{"a"}}, {{"b"}}}, withJobs(1), "b", {"x y"});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(out(), "a | first\nb | one\nb | two x y\n");
    const std::string last_step = appendArguments(findShell().kind, "echo two", std::vector<std::string>{"x y"});
    EXPECT_EQ(log_buffer_.str(), "> a: echo first\n> b: echo one\n> b: " + last_step + "\n");
}

TEST_F(ParallelRunTest, TheTargetsOfAStageStartTogetherWithOneJob) {
    addTarget("a", {"touch a.txt; " + waitFor("b.txt") + "; " + waitFor("c.txt")});
    addTarget("b", {"touch b.txt; " + waitFor("a.txt") + "; " + waitFor("c.txt")});
    addTarget("c", {"touch c.txt; " + waitFor("a.txt") + "; " + waitFor("b.txt")});

    const ParallelResult result = runStages({{{"a", "b", "c"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitOk);
}

TEST_F(ParallelRunTest, AStageOfSeveralTargetsRunsNextToOneOtherWithTwoJobs) {
    addTarget("a", {"touch a.txt; " + waitFor("c.txt") + "; sleep 0.2; touch a.done"});
    addTarget("b", {"touch b.txt; " + waitFor("c.txt") + "; sleep 0.2; touch b.done"});
    addTarget("c", {"touch c.txt; " + waitFor("a.txt") + "; " + waitFor("b.txt") + "; sleep 0.2; touch c.done"});
    addTarget("d", {"[ -f c.done ] || { [ -f a.done ] && [ -f b.done ]; }"});

    const ParallelResult result = runStages({{{"a", "b"}}, {{"c"}}, {{"d"}}}, withJobs(2));

    EXPECT_EQ(result.exit_code, kExitOk) << log();
}

TEST_F(ParallelRunTest, AStageKeepsItsJobUntilAllItsTargetsEnded) {
    addTarget("a", {"touch a.txt"});
    addTarget("b", {waitFor("a.txt") + "; sleep 0.3; touch b.done"});
    addTarget("c", {"[ -f b.done ]"});

    const ParallelResult result = runStages({{{"a", "b"}}, {{"c"}, {"a"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitOk) << log();
}

TEST_F(ParallelRunTest, WhatWaitsForOneTargetOfAStageStartsWhileTheOthersRun) {
    addTarget("a", {"true"});
    addTarget("b", {waitFor("c.txt") + "; sleep 0.1; touch b.done"});
    addTarget("c", {"touch c.txt"});
    addTarget("d", {"[ -f b.done ]"});

    const ParallelResult result = runStages({{{"a", "b"}}, {{"d"}, {"a", "b"}}, {{"c"}, {"a"}}}, withJobs(4));

    EXPECT_EQ(result.exit_code, kExitOk) << log();
    EXPECT_EQ(echoedNames(), (Names{"a", "b", "c", "d"}));
}

TEST_F(ParallelRunTest, AFailureWithoutKeepGoingStartsNoOtherStage) {
    addTarget("a", {"exit 4"});
    addTarget("b", {"touch b.txt"});

    const ParallelResult result = runStages({{{"a"}}, {{"b"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_TRUE(result.failed.empty());
    EXPECT_EQ(log(), "notch: target 'a' failed: step 1 exited with 4\n");
    EXPECT_FALSE(exists("b.txt"));
}

TEST_F(ParallelRunTest, KeepGoingRunsEverythingThatDoesNotWaitForAFailure) {
    addTarget("a", {"exit 2"});
    addTarget("direct", {"touch direct.txt"});
    addTarget("indirect", {"touch indirect.txt"});
    addTarget("other", {"touch other.txt"});
    addTarget("last", {"touch last.txt"});

    const ParallelResult result = runStages({{{"a"}}, {{"direct"}, {"a"}}, {{"indirect"}, {"direct"}}, {{"other"}}, {{"last"}, {"other"}}}, keepGoing(1));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(namesOf(result.failed), Names{"a"});
    EXPECT_FALSE(result.interrupted_while_stopping);
    EXPECT_EQ(echoedNames(), (Names{"a", "other", "last"}));
    EXPECT_EQ(log(), "notch: target 'a' failed: step 1 exited with 2\n");
}

TEST_F(ParallelRunTest, KeepGoingLeavesRunningTargetsAloneAndListsFailuresInStageOrder) {
    addTarget("a", {waitFor("c.txt") + "; sleep 0.2; exit 1", "touch second.txt"});
    addTarget("b", {waitFor("c.txt") + "; sleep 0.1; touch b.done"});
    addTarget("c", {"touch c.txt; exit 3"});

    const ParallelResult result = runStages({{{"a"}}, {{"b"}}, {{"c"}}}, keepGoing(3));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(namesOf(result.failed), (Names{"a", "c"}));
    EXPECT_EQ(log(), "notch: target 'c' failed: step 1 exited with 3\nnotch: target 'a' failed: step 1 exited with 1\n");
    EXPECT_TRUE(exists("b.done"));
    EXPECT_FALSE(exists("second.txt"));
}

TEST_F(ParallelRunTest, KeepGoingLetsTheOthersOfTheSameStageEnd) {
    addTarget("a", {"touch a.txt; exit 1"});
    addTarget("b", {waitFor("a.txt") + "; sleep 0.2", "touch b.done"});
    addTarget("both", {"true"});
    addTarget("only-b", {"true"});

    const ParallelResult result = runStages({{{"a", "b"}}, {{"both"}, {"a", "b"}}, {{"only-b"}, {"b"}}}, keepGoing(1));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(namesOf(result.failed), Names{"a"});
    EXPECT_TRUE(exists("b.done"));
    EXPECT_EQ(echoedNames(), (Names{"a", "b", "b", "only-b"}));
}

TEST_F(ParallelRunTest, KeepGoingGoesOnAfterTargetsThatCannotStart) {
    addTarget("a", {"true", "true"}, "missing");
    addTarget("b", {"true"}, "missing");
    addTarget("c", {"touch c.txt"});
    addTarget("d", {"true"}, "missing");

    const ParallelResult result = runStages({{{"a"}}, {{"b", "c"}}, {{"d"}}}, keepGoing(1));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(namesOf(result.failed), (Names{"a", "b", "d"}));
    EXPECT_EQ(echoedNames(), (Names{"a", "b", "c", "d"}));
    EXPECT_TRUE(exists("c.txt"));
    EXPECT_EQ(log().find("notch: stopping"), std::string::npos) << log();
}

TEST_F(ParallelRunTest, KeepGoingEndsWhenNoTargetCanStart) {
    addTarget("a", {"true"}, "missing");
    addTarget("b", {"true"});

    const ParallelResult result = runStages({{{"a"}}, {{"b"}, {"a"}}}, keepGoing(2));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(namesOf(result.failed), Names{"a"});
    EXPECT_EQ(echoedNames(), Names{"a"});
}

TEST_F(ParallelRunTest, KeepGoingWithoutAFailureSucceeds) {
    addTarget("a", {"true"});
    addTarget("b", {"true"});

    const ParallelResult result = runStages({{{"a"}}, {{"b"}, {"a"}}}, keepGoing(2));

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_TRUE(result.failed.empty());
    EXPECT_FALSE(result.interrupted_while_stopping);
    EXPECT_EQ(log(), "");
}

TEST_F(ParallelRunTest, KeepGoingEndsWhenAFailureLineCannotBeWritten) {
    out_buffer_.whenShown({"a | now"}, [this] { log_buffer_.breakDown(); });
    addTarget("a", {"echo now; exit 1"});
    addTarget("b", {"touch b.txt"});

    const ParallelResult result = runStages({{{"a"}}, {{"b"}}}, keepGoing(1));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_TRUE(result.failed.empty());
    EXPECT_FALSE(exists("b.txt"));
}

TEST_F(ParallelRunTest, WhenEverythingIsUpToDateNothingRunsAndTheLinesAreInStageOrder) {
    for (const std::string name : {"d", "b", "c", "a"}) {
        addTarget(name, {"touch ran.txt"});
    }

    for (const std::size_t jobs : std::vector<std::size_t>{1, 4}) {
        log_buffer_.str("");
        RecordingCheck check({"a", "b", "c", "d"}, log_);

        const ParallelResult result = runStagesWith(check, {{{"d"}}, {{"b", "c"}, {"d"}}, {{"a"}, {"b", "c"}}}, withJobs(jobs));

        EXPECT_EQ(result.exit_code, kExitOk);
        EXPECT_EQ(log_buffer_.str(), "> d: up to date\n> b: up to date\n> c: up to date\n> a: up to date\n");
        EXPECT_EQ(check.calls(), (Names{"begin d", "begin b", "begin c", "begin a"}));
        EXPECT_FALSE(exists("ran.txt"));
    }
}

TEST_F(ParallelRunTest, ATargetFinishesAfterItsLastStepAndBeforeWhatWaitsForItBegins) {
    addTarget("a", {"echo one", "echo two"});
    addTarget("b", {"true"});
    WritingCheck check({}, log_);

    const ParallelResult result = runStagesWith(check, {{{"a"}}, {{"b"}, {"a"}}}, withJobs(2));

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(check.calls(), (Names{"begin a", "succeeded a", "begin b", "succeeded b"}));
    EXPECT_EQ(log_buffer_.str(), "> a: echo one\n> a: echo two\n(succeeded a)\n> b: true\n(succeeded b)\n");
}

TEST_F(ParallelRunTest, AllTargetsOfAStageBeginBeforeTheOnesThatRunStart) {
    addTarget("a", {"touch a.txt"});
    addTarget("b", {"touch b.txt"});
    addTarget("c", {"touch c.txt; " + waitFor("e.txt")});
    addTarget("d", {"touch d.txt"});
    addTarget("e", {"touch e.txt; " + waitFor("c.txt")});
    RecordingCheck check({"a", "b", "d"}, log_);

    const ParallelResult result = runStagesWith(check, {{{"a", "c", "b", "e", "d"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(echoedNames(), (Names{"a", "b", "d", "c", "e"}));
    ASSERT_EQ(check.calls().size(), 7U);
    const Names begun(check.calls().begin(), check.calls().begin() + 5);
    EXPECT_EQ(begun, (Names{"begin a", "begin c", "begin b", "begin e", "begin d"}));
    EXPECT_FALSE(exists("a.txt"));
    EXPECT_FALSE(exists("b.txt"));
    EXPECT_FALSE(exists("d.txt"));
}

TEST_F(ParallelRunTest, AnUpToDateStageTakesNoJob) {
    addTarget("a", {"touch a.txt; " + waitFor("c.txt")});
    addTarget("b", {"false"});
    addTarget("c", {"touch c.txt; " + waitFor("a.txt")});
    RecordingCheck check({"b"}, log_);

    const ParallelResult result = runStagesWith(check, {{{"a"}}, {{"b"}}, {{"c"}, {"b"}}}, withJobs(2));

    EXPECT_EQ(result.exit_code, kExitOk) << log();
    EXPECT_EQ(echoedNames(), (Names{"a", "b", "c"}));
}

TEST_F(ParallelRunTest, AStageBeginsOnlyWhenAJobIsFree) {
    addTarget("a", {"true"});
    addTarget("b", {"true"});
    RecordingCheck check({"b"}, log_);

    const ParallelResult result = runStagesWith(check, {{{"a"}}, {{"b"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(check.calls(), (Names{"begin a", "succeeded a", "begin b"}));
}

TEST_F(ParallelRunTest, AStageWithAnUpToDateTargetKeepsItsJobUntilTheOthersEnded) {
    addTarget("a", {"false"});
    addTarget("b", {"sleep 0.2; touch b.done"});
    addTarget("c", {"[ -f b.done ]"});
    RecordingCheck check({"a"}, log_);

    const ParallelResult result = runStagesWith(check, {{{"a", "b"}}, {{"c"}, {"a"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitOk) << log();
    EXPECT_EQ(check.calls(), (Names{"begin a", "begin b", "succeeded b", "begin c", "succeeded c"}));
}

TEST_F(ParallelRunTest, WhatWaitsForAnUpToDateTargetStartsWhileTheOthersOfItsStageRun) {
    addTarget("a", {"false"});
    addTarget("b", {waitFor("c.txt")});
    addTarget("c", {"touch c.txt"});
    RecordingCheck check({"a"}, log_);

    const ParallelResult result = runStagesWith(check, {{{"a", "b"}}, {{"c"}, {"a"}}}, withJobs(2));

    EXPECT_EQ(result.exit_code, kExitOk) << log();
}

TEST_F(ParallelRunTest, ATargetThatCannotStartFinishesAfterTheStoppingLineWhichLeavesOutUpToDateTargets) {
    addTarget("a", {"true"}, "missing");
    addTarget("b", {"touch b.txt"});
    addTarget("c", {"touch c.txt"});
    addTarget("later", {"true"});
    WritingCheck check({"b"}, log_);

    const ParallelResult result = runStagesWith(check, {{{"a", "b", "c"}}, {{"later"}}}, withJobs(4));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(check.calls(), (Names{"begin a", "begin b", "begin c", "failed a", "failed c"}));
    EXPECT_TRUE(log().ends_with("\nnotch: stopping 'c'\n(failed a)\n(failed c)\n")) << log();
    EXPECT_FALSE(exists("c.txt"));
}

TEST_F(ParallelRunTest, WithKeepGoingAFailedTargetFinishesAfterItsLineAndBeforeTheNextBegins) {
    addTarget("a", {"exit 2", "true"});
    addTarget("dependent", {"true"});
    addTarget("b", {"false"});
    addTarget("c", {"true"});
    WritingCheck check({"b"}, log_);

    const ParallelResult result = runStagesWith(check, {{{"a"}}, {{"dependent"}, {"a"}}, {{"b"}}, {{"c"}, {"b"}}}, keepGoing(1));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(namesOf(result.failed), Names{"a"});
    EXPECT_EQ(check.calls(), (Names{"begin a", "failed a", "begin b", "begin c", "succeeded c"}));
    EXPECT_EQ(log_buffer_.str(),
              "> a: exit 2\nnotch: target 'a' failed: step 1 exited with 2\n(failed a)\n"
              "> b: up to date\n> c: true\n(succeeded c)\n");
}

TEST_F(ParallelRunTest, WithKeepGoingATargetThatCannotStartFinishesOnce) {
    addTarget("a", {"true"}, "missing");
    addTarget("b", {"true"});
    WritingCheck check({}, log_);

    const ParallelResult result = runStagesWith(check, {{{"a", "b"}}}, keepGoing(1));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(check.calls(), (Names{"begin a", "begin b", "failed a", "succeeded b"}));
}

TEST_F(ParallelRunTest, AnUpToDateLineThatCannotBeWrittenEndsTheRun) {
    log_buffer_.whenShown({"> b: up to date"}, [this] { log_buffer_.breakDown(); });
    addTarget("a", {"touch a.txt"});
    addTarget("b", {"true"});
    addTarget("c", {"touch c.txt"});
    addTarget("d", {"touch d.txt"});
    RecordingCheck check({"b"}, log_);

    const ParallelResult result = runStagesWith(check, {{{"a", "b", "c"}}, {{"d"}}}, keepGoing(4));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_TRUE(result.failed.empty());
    EXPECT_EQ(check.calls(), (Names{"begin a", "begin b", "failed a"}));
    EXPECT_FALSE(exists("a.txt"));
    EXPECT_FALSE(exists("c.txt"));
    EXPECT_FALSE(exists("d.txt"));
}

TEST_F(ParallelRunTest, ALineAfterTheLastTargetThatCannotBeWrittenIsAFailure) {
    log_buffer_.whenShown({"(succeeded a)"}, [this] { log_buffer_.breakDown(); });
    addTarget("a", {"true"});
    WritingCheck check({}, log_);

    const ParallelResult result = runStagesWith(check, {{{"a"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(check.calls(), (Names{"begin a", "succeeded a"}));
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

TEST_F(ParallelRunTest, AFailureNamesTheUnfinishedTargetsOfAllStartedStages) {
    addTarget("done", {"touch done.txt"});
    addTarget("a", {"touch a.txt; " + kIdle});
    addTarget("b", {waitFor("done.txt") + "; " + waitFor("a.txt") + "; " + waitFor("c.txt") + "; sleep 0.5; exit 3"});
    addTarget("c", {"touch c.txt; " + kIdle});
    addTarget("later", {"touch later.txt"});

    const ParallelResult result = runStages({{{"done", "a"}}, {{"b"}}, {{"c"}}, {{"later"}}}, withJobs(3));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_TRUE(result.failed.empty());
    EXPECT_EQ(log(), "notch: target 'b' failed: step 1 exited with 3\nnotch: stopping 'a', 'c'\n");
    EXPECT_FALSE(exists("later.txt"));
}

TEST_F(ParallelRunTest, WhatAStepLeftBehindRunsUntilTheLastStageEnded) {
    addTarget("a", {leaveBehind("touch started.txt; " + waitFor("ask.txt") + "; touch answer.txt; " + kIdle, "started.txt")});
    addTarget("b", {"touch ask.txt; " + waitFor("answer.txt") + "; kill -0 $(cat left.pid)"});

    const ParallelResult result = runStages({{{"a"}}, {{"b"}, {"a"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitOk) << log();
    EXPECT_TRUE(isGone(read("left.pid")));
}

TEST_F(ParallelRunTest, CtrlCStopsAllStagesAndStartsNoOther) {
    out_buffer_.whenShown({"a | ready", "b | ready"}, [] { raise(SIGINT); });
    addTarget("a", {stopsOn("INT")});
    addTarget("b", {stopsOn("INT")});
    addTarget("c", {"touch c.txt"});

    const ParallelResult result = runStages({{{"a"}}, {{"b"}}, {{"c"}}}, withJobs(2));

    EXPECT_EQ(result.exit_code, kExitInterrupted);
    EXPECT_EQ(log(), "notch: interrupted\n");
    EXPECT_FALSE(exists("c.txt"));
}

TEST_F(ParallelRunTest, CtrlCAfterAFailureThatKeepGoingLetPassIsAnInterrupt) {
    log_buffer_.whenShown({"notch: target 'a' failed"}, [] { raise(SIGINT); });
    addTarget("a", {waitFor("ready.txt") + "; exit 1"});
    addTarget("b", {stopsOn("INT")});
    addTarget("c", {"touch c.txt"});

    const ParallelResult result = runStages({{{"a", "b"}}, {{"c"}}}, keepGoing(1));

    EXPECT_EQ(result.exit_code, kExitInterrupted);
    EXPECT_TRUE(result.failed.empty());
    EXPECT_FALSE(result.interrupted_while_stopping);
    EXPECT_EQ(log(), "notch: target 'a' failed: step 1 exited with 1\nnotch: interrupted\n");
    EXPECT_FALSE(exists("c.txt"));
}

TEST_F(ParallelRunTest, ASecondCtrlCWithKeepGoingKillsAtOnce) {
    out_buffer_.whenShown({"a | ready", "b | ready"}, [] { raise(SIGINT); });
    out_buffer_.whenShown({"b | stopping"}, [] { raise(SIGINT); });
    addTarget("a", {kStubborn});
    addTarget("b", {stopsOn("INT")});

    const ParallelResult result = runStages({{{"a"}}, {{"b"}}}, keepGoing(2));

    EXPECT_EQ(result.exit_code, kExitInterrupted);
    EXPECT_FALSE(result.interrupted_while_stopping);
    EXPECT_EQ(log(), "notch: interrupted\n");
}

TEST_F(ParallelRunTest, AStepEndedByAnInterruptEndsARunThatKeepsGoing) {
    addTarget("a", {"kill -INT $$"});
    addTarget("b", {"touch b.txt"});

    const ParallelResult result = runStages({{{"a"}}, {{"b"}}}, keepGoing(1));

    EXPECT_EQ(result.exit_code, kExitInterrupted);
    EXPECT_TRUE(result.failed.empty());
    EXPECT_EQ(log(), "notch: interrupted\n");
    EXPECT_FALSE(exists("b.txt"));
}

TEST_F(ParallelRunTest, KeepGoingOnlyReportsACtrlCWhileLeftoversAreStopped) {
    out_buffer_.whenShown({"a | stopping"}, [] { raise(SIGINT); });
    addTarget("a", {leaveBehind(kSilent + "trap 'echo stopping' TERM; touch started.txt; " + kIdle, "started.txt")});

    const ParallelResult result = runStages({{{"a"}}}, keepGoing(1));

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_TRUE(result.failed.empty());
    EXPECT_TRUE(result.interrupted_while_stopping);
    EXPECT_EQ(log(), "");
    EXPECT_TRUE(isGone(read("left.pid")));
}

TEST_F(ParallelRunTest, KeepGoingStillGivesTheFailuresAfterACtrlCWhileLeftoversAreStopped) {
    out_buffer_.whenShown({"a | stopping"}, [] { raise(SIGINT); });
    addTarget("a", {leaveBehind(kSilent + "trap 'echo stopping' TERM; touch started.txt; " + kIdle, "started.txt")});
    addTarget("b", {"exit 1"});

    const ParallelResult result = runStages({{{"a"}}, {{"b"}}}, keepGoing(1));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(namesOf(result.failed), Names{"b"});
    EXPECT_TRUE(result.interrupted_while_stopping);
    EXPECT_EQ(log(), "notch: target 'b' failed: step 1 exited with 1\n");
    EXPECT_TRUE(isGone(read("left.pid")));
}

TEST_F(ParallelRunTest, KeepGoingFailsWhenOutputCannotBeWrittenAfterACtrlCWhileLeftoversAreStopped) {
    // The text without a newline is only written once everything has ended.
    log_buffer_.whenShown({"a | stopping"}, [this] {
        out_buffer_.breakDown();
        raise(SIGINT);
    });
    addTarget("a", {leaveBehind("trap 'printf lost; sleep 0.3; echo stopping >&2' TERM; touch started.txt; " + kIdle, "started.txt")});

    const ParallelResult result = runStages({{{"a"}}}, keepGoing(1));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_TRUE(result.failed.empty());
    EXPECT_TRUE(result.interrupted_while_stopping);
    EXPECT_EQ(linesOfNotch(), "");
}

TEST_F(ParallelRunTest, KeepGoingGivesNoFailuresWhenLastWordsCannotBeWritten) {
    log_buffer_.whenShown({"a | stopping"}, [this] { out_buffer_.breakDown(); });
    addTarget("a", {leaveBehind("trap 'echo stopping >&2; printf lost; exit' TERM; touch started.txt; " + kIdle, "started.txt")});
    addTarget("b", {"exit 1"});

    const ParallelResult result = runStages({{{"a"}}, {{"b"}}}, keepGoing(1));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_TRUE(result.failed.empty());
    EXPECT_EQ(linesOfNotch(), "notch: target 'b' failed: step 1 exited with 1\n");
}

TEST_F(ParallelRunTest, OutputThatCannotBeWrittenEndsARunThatKeepsGoing) {
    out_buffer_.whenShown({"b | lost"}, [this] { out_buffer_.breakDown(); });
    addTarget("a", {"exit 1"});
    addTarget("b", {"echo $$ > b.pid; echo lost; " + kIdle});
    addTarget("c", {"touch c.txt"});

    const ParallelResult result = runStages({{{"a"}}, {{"b"}}, {{"c"}}}, keepGoing(1));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_TRUE(result.failed.empty());
    EXPECT_EQ(log(), "notch: target 'a' failed: step 1 exited with 1\n");
    EXPECT_FALSE(exists("c.txt"));
    EXPECT_TRUE(isGone(read("b.pid")));
}

TEST_F(ParallelRunTest, WhatAFailedTargetLeftBehindIsKilledAfterTheGracePeriod) {
    addTarget("a", {leaveBehind(kStubborn, "stubborn.txt") + "; exit 1"});

    const ParallelResult result = runStages({{{"a"}}}, keepGoing(1, 100ms));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(namesOf(result.failed), Names{"a"});
    EXPECT_EQ(log(), "notch: target 'a' failed: step 1 exited with 1\nnotch: killed 'a': still running after 0 seconds\n");
}

TEST_F(ParallelRunTest, ARequestToEndEndsARunThatKeepsGoing) {
    out_buffer_.whenShown({"b | ready"}, [] { raise(SIGTERM); });
    addTarget("a", {"exit 1"});
    addTarget("b", {"trap 'touch stopped.txt; exit 0' TERM; echo ready; " + kIdle});
    addTarget("c", {"touch c.txt"});

    EXPECT_EXIT(runStages({{{"a"}}, {{"b"}}, {{"c"}}}, keepGoing(1)), ::testing::KilledBySignal(SIGTERM), "");

    EXPECT_TRUE(exists("stopped.txt"));
    EXPECT_FALSE(exists("c.txt"));
}

TEST_F(ParallelRunTest, AGroupThatCannotBeSetUpEndsARunThatKeepsGoing) {
    rlimit old_limit{};
    ASSERT_EQ(getrlimit(RLIMIT_NOFILE, &old_limit), 0);
    addTarget("a", {"touch"});
    addTarget("b", {"touch b.txt"});
    addTarget("c", {"touch c.txt"});

    // Without descriptors there can be no pipe.
    rlimit no_descriptors = old_limit;
    no_descriptors.rlim_cur = 0;
    ASSERT_EQ(setrlimit(RLIMIT_NOFILE, &no_descriptors), 0);
    const ParallelResult result = runStages({{{"a", "b"}}, {{"c"}}}, keepGoing(2), "a", {"a.txt"});
    ASSERT_EQ(setrlimit(RLIMIT_NOFILE, &old_limit), 0);

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_TRUE(result.failed.empty());
    const std::string echo = "> a: " + appendArguments(ShellKind::kSh, "touch", std::vector<std::string>{"a.txt"}) + "\n";
    EXPECT_EQ(log_buffer_.str().find(echo + "notch: target 'a' failed: cannot run step 1: "), 0U) << log_buffer_.str();
    EXPECT_TRUE(log().ends_with("\nnotch: stopping 'b'\n")) << log();
    EXPECT_FALSE(exists("c.txt"));
}

TEST_F(ParallelRunTest, ATargetThatAFailureStoppedFinishesAsFailedOnceEverythingStopped) {
    addTarget("a", {stopsOn("TERM")});
    addTarget("b", {waitFor("ready.txt") + "; exit 3"});
    addTarget("c", {"false"});
    out_buffer_.whenShown({"a | stopping"}, [this] { log_ << "(a stops)\n"; });
    WritingCheck check({"c"}, log_);

    const ParallelResult result = runStagesWith(check, {{{"a"}}, {{"c"}}, {{"b"}}}, withJobs(2));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(log(),
              "notch: target 'b' failed: step 1 exited with 3\nnotch: stopping 'a'\n(failed b)\n"
              "(a stops)\n(failed a)\n");
}

TEST_F(ParallelRunTest, AfterCtrlCEveryUnfinishedTargetFinishesAsFailedInStageOrder) {
    // They exit with 0, but may not have done all their work.
    out_buffer_.whenShown({"b | ready", "c | ready"}, [] { raise(SIGINT); });
    addTarget("a", {"false"});
    addTarget("b", {"trap 'sleep 0.3; exit 0' INT; echo ready; " + kIdle});
    addTarget("c", {stopsOn("INT")});
    addTarget("d", {"true"});
    WritingCheck check({"a"}, log_);

    const ParallelResult result = runStagesWith(check, {{{"a", "b"}}, {{"c"}}, {{"d"}}}, withJobs(2));

    EXPECT_EQ(result.exit_code, kExitInterrupted);
    EXPECT_EQ(check.calls(), (Names{"begin a", "begin b", "begin c", "failed b", "failed c"}));
    EXPECT_TRUE(log().ends_with("notch: interrupted\n(failed b)\n(failed c)\n")) << log();
}

TEST_F(ParallelRunTest, AfterARequestToEndTargetsFinishBeforeNotchEnds) {
    out_buffer_.whenShown({"a | ready"}, [] { raise(SIGTERM); });
    log_buffer_.whenShown({"(failed a)"}, [this] { root_.write("finished.txt", ""); });
    addTarget("a", {stopsOn("TERM")});
    WritingCheck check({}, log_);

    EXPECT_EXIT(runStagesWith(check, {{{"a"}}}, withJobs(1)), ::testing::KilledBySignal(SIGTERM), "");

    EXPECT_TRUE(exists("finished.txt"));
}

TEST_F(ParallelRunTest, WhenTheGroupCannotBeSetUpNoTargetBegins) {
    rlimit old_limit{};
    ASSERT_EQ(getrlimit(RLIMIT_NOFILE, &old_limit), 0);
    addTarget("a", {"true"});
    RecordingCheck check({"a"}, log_);

    // Without descriptors there can be no pipe.
    rlimit no_descriptors = old_limit;
    no_descriptors.rlim_cur = 0;
    ASSERT_EQ(setrlimit(RLIMIT_NOFILE, &no_descriptors), 0);
    const ParallelResult result = runStagesWith(check, {{{"a"}}}, withJobs(1));
    ASSERT_EQ(setrlimit(RLIMIT_NOFILE, &old_limit), 0);

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(check.calls(), Names{});
}

#endif

}  // namespace
}  // namespace notch
