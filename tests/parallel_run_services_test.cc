#include "notch/parallel_run.h"

#ifndef _WIN32
#include <signal.h>
#endif

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "notch/cli.h"
#include "notch/process.h"
#include "notch/project.h"
#include "parallel_run_test_support.h"
#include "target_check_test_support.h"
#include "test_support.h"

namespace notch {
namespace {

using namespace std::chrono_literals;

// Runs Services that the run needs, and what needs them.
class ParallelRunServicesTest : public ParallelRunTest {};

TEST_F(ParallelRunServicesTest, AServiceThatExitsWithZeroBeforeItIsReadyFails) {
    addService("mail", {"true"}, "false");
    addTarget("seed", {"touch seed.txt"});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"mail"}}, {{"seed"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(log(), "notch: target 'mail' failed: it ended while other targets need it\n");
    EXPECT_FALSE(exists("seed.txt"));
}

TEST_F(ParallelRunServicesTest, AServiceThatFailsBeforeItIsReadyGivesTheLineOfItsStep) {
    addService("mail", {"true", "exit 3"}, "false");
    addTarget("seed", {"touch seed.txt"});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"mail"}}, {{"seed"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(log(), "notch: target 'mail' failed: step 2 exited with 3\n");
    EXPECT_FALSE(exists("seed.txt"));
}

TEST_F(ParallelRunServicesTest, AFirstStepThatFailsKeepsTheCheckFromRunning) {
    addService("mail", {"exit 3", "true"}, "touch checked.txt");
    addTarget("seed", {"true"});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"mail"}}, {{"seed"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(log(), "notch: target 'mail' failed: step 1 exited with 3\n");
    EXPECT_FALSE(exists("checked.txt"));
}

TEST_F(ParallelRunServicesTest, AServiceThatCannotStartFails) {
    addService("mail", {"true"}, "true");
    targets_.back().cwd = "missing";
    addTarget("seed", {"touch seed.txt"});
    letNeed("seed", {"mail"});
    WritingCheck check({}, log_);

    const ParallelResult result = runStagesWith(check, {{{"mail"}}, {{"seed"}}}, keepGoing(1));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(log().find("notch: target 'mail' failed: cannot run step 1: "), 0U) << log();
    EXPECT_EQ(check.calls(), (Names{"begin mail", "failed mail"}));
    EXPECT_EQ(namesOf(result.skipped), Names{"seed"});
}

TEST_F(ParallelRunServicesTest, AServiceThatNothingNeedsIsAnOrdinaryTarget) {
    addService("mail", {"true"}, "touch checked.txt; false", 1s);
    RecordingCheck check({}, log_);

    const ParallelResult result = runStagesWith(check, {{{"mail"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(log(), "");
    EXPECT_EQ(check.calls(), (Names{"begin mail", "succeeded mail"}));
    EXPECT_FALSE(exists("checked.txt"));
}

// The other tests stop a Service that goes on, which needs signals, as in
// parallel_run_test.cc.
#ifndef _WIN32

// A Step of a Service that creates <name>.txt and its process id in <name>.pid, and goes
// on until it is stopped.
std::string serve(const std::string &name) {
    return "echo $$ > " + name + ".pid; touch " + name + ".txt; " + kIdle;
}

// A ready check that passes once file exists.
std::string whenThere(const std::string &file) {
    return "test -f " + file;
}

// A command for a ready check of which only the first run does step, which exits. Each later
// one goes on without output until it is stopped, so at the time limit the first is the last
// that has something to show. The process id of the latest is in check.pid.
std::string onlyFirstCheck(const std::string &step) {
    return "echo $$ > check.pid; [ ! -f checked.txt ] || exec sleep 60; touch checked.txt; " + step;
}

// A Step that fails unless the process whose id is in file runs.
std::string isRunning(const std::string &file) {
    return "kill -0 $(cat " + file + ")";
}

// Waiting

TEST_F(ParallelRunServicesTest, WhatNeedsAServiceStartsAfterItsCheckPassedWhileItRuns) {
    addService("mail", {serve("mail")}, "[ -f mail.txt ] && touch passed.txt");
    addTarget("seed", {"[ -f passed.txt ] && " + isRunning("mail.pid")});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"mail"}}, {{"seed"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(echoedNames(), (Names{"mail", "seed"}));
    EXPECT_EQ(log(), "");
    EXPECT_TRUE(isGone(read("mail.pid")));
}

TEST_F(ParallelRunServicesTest, AFailingCheckIsRepeatedUntilItPassesAndNotAfterThat) {
    addService("mail", {serve("mail")}, "echo x >> checks.txt; [ $(wc -l < checks.txt) -ge 3 ]");
    addTarget("seed", {"sleep 0.6"});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"mail"}}, {{"seed"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitOk) << log();
    EXPECT_EQ(read("checks.txt"), "x\nx\nx\n");
}

TEST_F(ParallelRunServicesTest, TheCheckStartsWithTheLastStepSoAnOldFileDoesNotCount) {
    root_.write("mail.txt", "old");
    addService("mail", {"rm mail.txt; [ ! -f checked.txt ]", "touch second.txt; " + serve("mail")}, "touch checked.txt; test -f mail.txt");
    addTarget("seed", {"[ -f second.txt ]"});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"mail"}}, {{"seed"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitOk) << log();
}

TEST_F(ParallelRunServicesTest, TheCheckHasTheFolderAndEnvOfItsServiceAndIsNotShown) {
    root_.mkdir("server");
    addService("mail", {serve("mail")}, "echo noise; echo noise >&2; [ \"$NOTCH_MODE\" = dev ] && test -f mail.txt");
    targets_.back().cwd = "server";
    targets_.back().env = {{"NOTCH_MODE", "dev"}};
    addTarget("seed", {"[ -f server/mail.txt ]"});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"mail"}}, {{"seed"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(out(), "");
    EXPECT_EQ(log_buffer_.str(), "> mail: " + serve("mail") + "\n> seed: [ -f server/mail.txt ]\n");
}

TEST_F(ParallelRunServicesTest, TheTargetArgumentsGoToTheServiceAndNotToItsCheck) {
    addService("mail", {"idle() { touch \"$1\"; " + kIdle + "; }; idle"}, "[ $# -eq 0 ] && test -f given.txt");
    addTarget("seed", {"true"});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"mail"}}, {{"seed"}}}, withJobs(1), "mail", {"given.txt"});

    EXPECT_EQ(result.exit_code, kExitOk) << log();
}

TEST_F(ParallelRunServicesTest, ACheckThatReadsStdinGetsNeitherInputNorItsEnd) {
    addService("mail", {serve("mail")}, "read -r line; touch returned.txt", 1s);
    addTarget("seed", {"true"});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"mail"}}, {{"seed"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(log(), "notch: target 'mail' failed: not ready after 1 seconds\nnotch: the last ready check of 'mail' was still running\n");
    EXPECT_FALSE(exists("returned.txt"));
}

TEST_F(ParallelRunServicesTest, TargetsThatNeedTheSameServiceShareIt) {
    addService("mail", {"echo x >> starts.txt; " + serve("mail")}, whenThere("mail.txt"));
    addTarget("a", {"touch a.txt; " + waitFor("b.txt")});
    addTarget("b", {"touch b.txt; " + waitFor("a.txt")});
    letNeed("a", {"mail"});
    letNeed("b", {"mail"});

    const ParallelResult result = runStages({{{"mail"}}, {{"a"}}, {{"b"}}}, withJobs(2));

    EXPECT_EQ(result.exit_code, kExitOk) << log();
    EXPECT_EQ(read("starts.txt"), "x\n");
}

TEST_F(ParallelRunServicesTest, AServiceThatNeedsAnotherStartsAfterThatOneIsReady) {
    addService("db", {serve("db")}, "[ -f db.txt ] && touch passed.txt");
    addService("mail", {"[ -f passed.txt ] || exit 1; " + serve("mail")}, whenThere("mail.txt"));
    addTarget("seed", {isRunning("db.pid") + " && " + isRunning("mail.pid")});
    letNeed("mail", {"db"});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"db"}}, {{"mail"}}, {{"seed"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitOk) << log();
    EXPECT_TRUE(isGone(read("db.pid")));
    EXPECT_TRUE(isGone(read("mail.pid")));
}

TEST_F(ParallelRunServicesTest, WhatNeedsTwoServicesOfAStageStartsWhenBothAreReady) {
    addService("api", {serve("api")}, "[ -f api.txt ] && touch api.passed");
    addService("web", {waitFor("api.passed") + "; " + serve("web")}, "[ -f web.txt ] && touch web.passed");
    addTarget("test", {"[ -f api.passed ] && [ -f web.passed ]"});
    letNeed("test", {"api", "web"});

    const ParallelResult result = runStages({{{"api", "web"}}, {{"test"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitOk) << log();
}

TEST_F(ParallelRunServicesTest, AnUpToDateTargetNeedsItsServiceNoLongerAndTheServiceNeverSucceeds) {
    addService("mail", {serve("mail")}, whenThere("mail.txt"));
    addTarget("seed", {"false"});
    letNeed("seed", {"mail"});
    RecordingCheck check({"seed"}, log_);

    const ParallelResult result = runStagesWith(check, {{{"mail"}}, {{"seed"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(check.calls(), (Names{"begin mail", "begin seed", "failed mail"}));
}

TEST_F(ParallelRunServicesTest, AStageWithoutTargetsHoldsItsServiceOnlyUntilItsTurnCame) {
    addService("mail", {serve("mail")}, "[ -f mail.txt ] && touch passed.txt");

    const ParallelResult result = runStages({{{"mail"}}, {{}, {}, {"mail"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_TRUE(exists("passed.txt"));
    EXPECT_TRUE(isGone(read("mail.pid")));
}

TEST_F(ParallelRunServicesTest, AStageNeedsItsServiceUntilItsTargetsEnded) {
    addService("mail", {"touch mail.txt; " + waitFor("a.txt")}, whenThere("mail.txt"));
    addTarget("a", {"touch a.txt; " + kIdle});

    const ParallelResult result = runStages({{{"mail"}}, {{"a"}, {}, {"mail"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(log(), "notch: target 'mail' failed: it ended while other targets need it\nnotch: stopping 'a'\n");
}

TEST_F(ParallelRunServicesTest, AStageWithOnlyServicesDoesNotKeepTheRunFromEnding) {
    addService("db", {serve("db")}, whenThere("db.txt"));
    addService("mail", {serve("mail")}, whenThere("mail.txt"));
    addTarget("seed", {"true"});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"db"}}, {{"mail"}, {}, {"db"}}, {{"seed"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(log(), "");
}

// Jobs

TEST_F(ParallelRunServicesTest, AServiceHoldsItsJobUntilItIsReady) {
    addService("mail", {serve("mail")}, "[ -f mail.txt ] && touch passed.txt");
    addTarget("other", {"[ -f passed.txt ]"});
    addTarget("seed", {"true"});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"mail"}}, {{"other"}}, {{"seed"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitOk) << log();
    EXPECT_EQ(echoedNames(), (Names{"mail", "other", "seed"}));
}

TEST_F(ParallelRunServicesTest, AReadyServiceLeavesEveryJobToOthersButNoMore) {
    addService("mail", {serve("mail")}, whenThere("mail.txt"));
    addTarget("a", {whileRunning("a", "touch a.txt; " + waitFor("b.txt") + "; " + kCountRunning)});
    addTarget("b", {whileRunning("b", "touch b.txt; " + waitFor("a.txt") + "; " + kCountRunning)});
    addTarget("c", {whileRunning("c", kCountRunning)});
    for (const char *name : {"a", "b", "c"}) {
        letNeed(name, {"mail"});
    }

    const ParallelResult result = runStages({{{"mail"}}, {{"a"}}, {{"b"}}, {{"c"}}}, withJobs(2));

    EXPECT_EQ(result.exit_code, kExitOk) << log();
    EXPECT_LE(highestCount(), 2);
}

TEST_F(ParallelRunServicesTest, AStageGivesItsJobBackWhenItsServiceIsReadyAndTheOthersEnded) {
    addService("mail", {serve("mail")}, whenThere("mail.txt"));
    addTarget("a", {waitFor("mail.txt") + "; sleep 0.5; touch a.txt"});
    addTarget("seed", {"[ -f a.txt ]"});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"mail", "a"}}, {{"seed"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitOk) << log();
}

// Failure

TEST_F(ParallelRunServicesTest, AReadyServiceThatEndsWhileItIsNeededFailsTheRun) {
    addService("mail", {"touch mail.txt; " + waitFor("seed.txt")}, whenThere("mail.txt"));
    addTarget("seed", {"echo $$ > seed.pid; touch seed.txt; " + kIdle});
    letNeed("seed", {"mail"});
    WritingCheck check({}, log_);

    const ParallelResult result = runStagesWith(check, {{{"mail"}}, {{"seed"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(log(), "notch: target 'mail' failed: it ended while other targets need it\nnotch: stopping 'seed'\n(failed mail)\n(failed seed)\n");
    EXPECT_TRUE(isGone(read("seed.pid")));
}

TEST_F(ParallelRunServicesTest, AReadyServiceThatCrashesWhileItIsNeededGivesTheLineOfItsStep) {
    addService("mail", {"touch mail.txt; " + waitFor("seed.txt") + "; exit 4"}, whenThere("mail.txt"));
    addTarget("seed", {"touch seed.txt; " + kIdle});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"mail"}}, {{"seed"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(log(), "notch: target 'mail' failed: step 1 exited with 4\nnotch: stopping 'seed'\n");
}

TEST_F(ParallelRunServicesTest, AServiceThatCrashesWhenNothingNeedsItAnyMoreIsIgnored) {
    for (const std::string &end : Names{"exit 7", "kill -INT $$"}) {
        SCOPED_TRACE(end);
        addService("mail", {"touch mail.txt; " + waitFor("other.txt") + "; " + end}, whenThere("mail.txt"));
        addTarget("seed", {"touch seed.txt"});
        addTarget("other", {waitFor("mail.txt") + "; " + waitFor("finished.txt")});
        letNeed("seed", {"mail"});
        WritingCheck check({}, log_);
        log_buffer_.whenShown({"(succeeded seed)"}, [this] { root_.write("other.txt", ""); });
        log_buffer_.whenShown({"(failed mail)"}, [this] { root_.write("finished.txt", ""); });

        const ParallelResult result = runStagesWith(check, {{{"mail"}}, {{"seed"}}, {{"other"}}}, withJobs(2));

        EXPECT_EQ(result.exit_code, kExitOk);
        EXPECT_EQ(check.calls().back(), "succeeded other");
        EXPECT_EQ(linesOfNotch(), "");

        targets_.clear();
        for (const char *file : {"mail.txt", "seed.txt", "other.txt", "finished.txt"}) {
            std::filesystem::remove(root_.path() / file);
        }
        log_buffer_.str("");
    }
}

TEST_F(ParallelRunServicesTest, AServiceThatIsNotReadyInTimeFailsWithItsLastCheckBeforeTheStoppingLine) {
    addTarget("long-other", {kIdle});
    addService("mail", {serve("mail")}, onlyFirstCheck("echo no; printf why >&2; exit 7"), 1s);
    addTarget("seed", {"touch seed.txt"});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"long-other"}}, {{"mail"}}, {{"seed"}}}, withJobs(3));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(log(),
              "notch: target 'mail' failed: not ready after 1 seconds\n"
              "notch: the last ready check of 'mail' exited with 7\n"
              "mail       | no\n"
              "mail       | why\n"
              "notch: stopping 'long-other'\n");
    EXPECT_EQ(out(), "");
    EXPECT_FALSE(exists("seed.txt"));
    EXPECT_TRUE(isGone(read("mail.pid")));
    EXPECT_TRUE(isGone(read("check.pid")));
}

TEST_F(ParallelRunServicesTest, AHangingCheckDoesNotExtendTheTimeLimitAndIsKilled) {
    addService("mail", {serve("mail")}, "echo $$ > check.pid; trap '' TERM INT; echo hanging; " + kIdle, 1s);
    addTarget("seed", {"true"});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"mail"}}, {{"seed"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(log(),
              "notch: target 'mail' failed: not ready after 1 seconds\n"
              "notch: the last ready check of 'mail' was still running\n"
              "mail | hanging\n");
    EXPECT_TRUE(isGone(read("check.pid")));
}

TEST_F(ParallelRunServicesTest, AServiceThatNeverStopsWritingStillReachesItsTimeLimit) {
    addService("mail", {"while :; do echo busy; done"}, "false", 1s);
    addTarget("seed", {"true"});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"mail"}}, {{"seed"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(log(), "notch: target 'mail' failed: not ready after 1 seconds\nnotch: the last ready check of 'mail' exited with 1\n");
}

TEST_F(ParallelRunServicesTest, ASlowFirstStepDoesNotCountTowardsTheTimeLimit) {
    addService("mail", {"sleep 1.5", serve("mail")}, whenThere("mail.txt"), 1s);
    addTarget("seed", {"true"});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"mail"}}, {{"seed"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitOk) << log();
}

TEST_F(ParallelRunServicesTest, ACheckThatCannotStartFailsItsService) {
    root_.mkdir("server");
    addService("mail", {waitFor("../checked.txt") + "; cd ..; echo $$ > mail.pid; rm -r server; " + kIdle}, "touch ../checked.txt; false");
    targets_.back().cwd = "server";
    addTarget("seed", {"true"});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"mail"}}, {{"seed"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(log().find("notch: target 'mail' failed: cannot run its ready check: "), 0U) << log();
    EXPECT_EQ(log().find('\n'), log().size() - 1) << log();
    EXPECT_TRUE(isGone(read("mail.pid")));
}

TEST_F(ParallelRunServicesTest, TheStoppingLineNamesReadyServicesInStageOrder) {
    addService("db", {serve("db")}, whenThere("db.txt"));
    addService("mail", {serve("mail")}, whenThere("mail.txt"));
    addTarget("seed", {"exit 5"});
    letNeed("mail", {"db"});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"db"}}, {{"mail"}}, {{"seed"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(log(), "notch: target 'seed' failed: step 1 exited with 5\nnotch: stopping 'db', 'mail'\n");
}

// Failure with keep_going

TEST_F(ParallelRunServicesTest, KeepGoingSkipsWhatNeedsAFailedServiceAndRunsTheRest) {
    addService("mail", {"exit 3"}, "false");
    addTarget("seed", {"touch seed.txt"});
    addTarget("after", {"touch after.txt"});
    addTarget("other", {"touch other.txt"});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"mail"}}, {{"seed"}}, {{"after"}, {"seed"}}, {{"other"}}}, keepGoing(1));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(namesOf(result.failed), Names{"mail"});
    EXPECT_EQ(namesOf(result.skipped), (Names{"seed", "after"}));
    EXPECT_EQ(log(), "notch: target 'mail' failed: step 1 exited with 3\n");
    EXPECT_TRUE(exists("other.txt"));
    EXPECT_FALSE(exists("seed.txt"));
}

TEST_F(ParallelRunServicesTest, KeepGoingLeavesTargetsThatNeedACrashedServiceRunning) {
    addService("mail", {"touch mail.txt; " + waitFor("seed.txt")}, whenThere("mail.txt"));
    addTarget("seed", {"touch seed.txt; " + waitFor("go.txt") + "; touch done.txt"});
    letNeed("seed", {"mail"});
    log_buffer_.whenShown({"it ended while"}, [this] { root_.write("go.txt", ""); });

    const ParallelResult result = runStages({{{"mail"}}, {{"seed"}}}, keepGoing(1));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(namesOf(result.failed), Names{"mail"});
    EXPECT_TRUE(result.skipped.empty());
    EXPECT_TRUE(exists("done.txt"));
}

TEST_F(ParallelRunServicesTest, KeepGoingGivesTheStagesWithoutTargetsWhoseTurnNeverCame) {
    addService("mail", {"touch mail.txt; " + waitFor("seed.txt")}, whenThere("mail.txt"));
    addTarget("seed", {"touch seed.txt; " + waitFor("go.txt")});
    letNeed("seed", {"mail"});
    log_buffer_.whenShown({"it ended while"}, [this] { root_.write("go.txt", ""); });

    // The turn of the second stage comes once mail is ready, and that of the last after seed.
    const ParallelResult result = runStages({{{"mail"}}, {{}, {}, {"mail"}}, {{"seed"}}, {{}, {"seed"}, {"mail"}}, {{}, {"seed"}}}, keepGoing(1));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(namesOf(result.failed), Names{"mail"});
    EXPECT_TRUE(result.skipped.empty());
    EXPECT_EQ(result.skipped_empty_stages, std::vector<std::size_t>{3});
}

TEST_F(ParallelRunServicesTest, KeepGoingLetsAServiceThatWasNotReadyInTimeRunUntilTheEnd) {
    addService("mail", {serve("mail")}, "false", 1s);
    addTarget("seed", {"true"});
    addTarget("other", {isRunning("mail.pid")});
    letNeed("seed", {"mail"});
    RecordingCheck check({}, log_);

    // With one Job, other only starts because the failed Service gives it back.
    const ParallelResult result = runStagesWith(check, {{{"mail"}}, {{"seed"}}, {{"other"}}}, keepGoing(1));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(namesOf(result.failed), Names{"mail"});
    EXPECT_EQ(namesOf(result.skipped), Names{"seed"});
    EXPECT_EQ(log(), "notch: target 'mail' failed: not ready after 1 seconds\nnotch: the last ready check of 'mail' exited with 1\n");
    EXPECT_EQ(check.calls(), (Names{"begin mail", "begin other", "succeeded other", "failed mail"}));
    EXPECT_TRUE(isGone(read("mail.pid")));
}

TEST_F(ParallelRunServicesTest, KeepGoingOnlyFinishesAFailedServiceWhenItEndsLater) {
    for (const std::string &end : Names{"exit 5", "kill -INT $$"}) {
        SCOPED_TRACE(end);
        addService("mail", {waitFor("failed.txt") + "; " + end}, "false", 1s);
        addTarget("seed", {"true"});
        addTarget("other", {waitFor("finished.txt")});
        letNeed("seed", {"mail"});
        WritingCheck check({}, log_);
        log_buffer_.whenShown({"not ready after"}, [this] { root_.write("failed.txt", ""); });
        log_buffer_.whenShown({"(failed mail)"}, [this] { root_.write("finished.txt", ""); });

        const ParallelResult result = runStagesWith(check, {{{"mail"}}, {{"seed"}}, {{"other"}}}, keepGoing(2));

        EXPECT_EQ(namesOf(result.failed), Names{"mail"});
        EXPECT_EQ(check.calls(), (Names{"begin mail", "begin other", "failed mail", "succeeded other"}));
        EXPECT_EQ(linesOfNotch(), "notch: target 'mail' failed: not ready after 1 seconds\nnotch: the last ready check of 'mail' exited with 1\n");

        targets_.clear();
        std::filesystem::remove(root_.path() / "failed.txt");
        std::filesystem::remove(root_.path() / "finished.txt");
        log_buffer_.str("");
    }
}

TEST_F(ParallelRunServicesTest, KeepGoingLetsAServiceWhoseCheckCannotStartRunUntilTheEnd) {
    root_.mkdir("server");
    addService("mail", {waitFor("../checked.txt") + "; cd ..; echo $$ > mail.pid; rm -r server; " + kIdle}, "touch ../checked.txt; false");
    targets_.back().cwd = "server";
    addTarget("seed", {"true"});
    addTarget("other", {isRunning("mail.pid")});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"mail"}}, {{"seed"}}, {{"other"}}}, keepGoing(1));

    EXPECT_EQ(namesOf(result.failed), Names{"mail"});
    EXPECT_EQ(namesOf(result.skipped), Names{"seed"});
    EXPECT_TRUE(isGone(read("mail.pid")));
}

// Not needed any more

TEST_F(ParallelRunServicesTest, AServiceThatIsNotNeededAnyMoreBeforeItsTurnNeverStarts) {
    addTarget("broken", {"exit 1"});
    addService("mail", {"touch mail.txt"}, "true");
    addTarget("seed", {"true"});
    letNeed("seed", {"mail"});
    RecordingCheck check({}, log_);

    const ParallelResult result = runStagesWith(check, {{{"broken"}}, {{"mail"}}, {{"seed"}, {"broken"}}}, keepGoing(1));

    EXPECT_EQ(namesOf(result.failed), Names{"broken"});
    EXPECT_EQ(namesOf(result.skipped), (Names{"mail", "seed"}));
    EXPECT_EQ(check.calls(), (Names{"begin broken", "failed broken"}));
    EXPECT_FALSE(exists("mail.txt"));
}

TEST_F(ParallelRunServicesTest, AServiceThatNeverStartsDoesNotHoldUpWhatDoesNotNeedIt) {
    addTarget("broken", {"exit 1"});
    addService("db", {serve("db")}, whenThere("db.txt"));
    addTarget("a", {"touch a.txt"});
    addService("mail", {serve("mail")}, whenThere("mail.txt"));
    addTarget("seed", {"true"});
    letNeed("mail", {"db"});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"broken"}}, {{"db"}}, {{"a", "mail"}}, {{"seed"}, {"broken"}}}, keepGoing(1));

    EXPECT_EQ(namesOf(result.failed), Names{"broken"});
    EXPECT_EQ(namesOf(result.skipped), (Names{"db", "mail", "seed"}));
    EXPECT_TRUE(exists("a.txt"));
    EXPECT_FALSE(exists("db.txt"));
    EXPECT_FALSE(exists("mail.txt"));
}

TEST_F(ParallelRunServicesTest, AnEarlierStageStartsWhenALaterFailureEndsTheNeedThatHeldItUp) {
    addService("db", {serve("db")}, "false");
    addTarget("a", {"touch a.txt"});
    addService("mail", {serve("mail")}, whenThere("mail.txt"));
    addTarget("broken", {"true"}, "missing");
    addTarget("seed", {"true"});
    letNeed("mail", {"db"});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"db"}}, {{"a", "mail"}}, {{"broken"}}, {{"seed"}, {"broken"}}}, keepGoing(2));

    EXPECT_EQ(namesOf(result.failed), Names{"broken"});
    EXPECT_EQ(namesOf(result.skipped), (Names{"mail", "seed"}));
    EXPECT_TRUE(exists("a.txt"));
}

TEST_F(ParallelRunServicesTest, AServiceWhoseNeedEndsWithinItsOwnStageDoesNotStart) {
    addTarget("broken", {"true"}, "missing");
    addService("mail", {"touch mail.txt; " + kIdle}, "true");
    addTarget("seed", {"true"});
    letNeed("seed", {"mail"});
    RecordingCheck check({}, log_);

    const ParallelResult result = runStagesWith(check, {{{"broken", "mail"}}, {{"seed"}, {"broken"}}}, keepGoing(1));

    EXPECT_EQ(namesOf(result.failed), Names{"broken"});
    EXPECT_EQ(namesOf(result.skipped), Names{"seed"});
    EXPECT_EQ(check.calls(), (Names{"begin broken", "begin mail", "failed broken", "failed mail"}));
    EXPECT_FALSE(exists("mail.txt"));
}

TEST_F(ParallelRunServicesTest, AServiceThatIsNotNeededAnyMoreBeforeItIsReadyCannotFailAndFreesItsJob) {
    addService("mail", {serve("mail")}, "echo $$ > check.pid; " + kIdle, 2s);
    addTarget("broken", {waitFor("check.pid") + "; " + waitFor("mail.pid") + "; exit 1"});
    addTarget("seed", {"true"});
    addTarget("a", {"touch a.txt; " + waitFor("b.txt") + "; sleep 2.5; " + isRunning("mail.pid") + " && ! kill -0 $(cat check.pid)"});
    addTarget("b", {"touch b.txt; " + waitFor("a.txt")});
    letNeed("seed", {"mail"});

    // a and b only run at once when mail has given its Job back.
    const ParallelResult result = runStages({{{"mail"}}, {{"broken"}}, {{"seed"}, {"broken"}}, {{"a"}}, {{"b"}}}, keepGoing(2));

    EXPECT_EQ(namesOf(result.failed), Names{"broken"});
    EXPECT_EQ(namesOf(result.skipped), Names{"seed"});
    EXPECT_EQ(linesOfNotch(), "notch: target 'broken' failed: step 1 exited with 1\n");
    EXPECT_TRUE(isGone(read("mail.pid")));
}

TEST_F(ParallelRunServicesTest, NoFurtherStepStartsOfAServiceThatIsNotNeededAnyMore) {
    addService("mail", {"touch first.txt; " + waitFor("go.txt"), "touch second.txt"}, "true");
    addTarget("broken", {waitFor("first.txt") + "; exit 1"});
    addTarget("seed", {"true"});
    addTarget("other", {waitFor("finished.txt")});
    letNeed("seed", {"mail"});
    log_buffer_.whenShown({"(failed broken)"}, [this] { root_.write("go.txt", ""); });
    log_buffer_.whenShown({"(failed mail)"}, [this] { root_.write("finished.txt", ""); });
    WritingCheck check({}, log_);

    const ParallelResult result = runStagesWith(check, {{{"mail"}}, {{"broken"}}, {{"seed"}, {"broken"}}, {{"other"}}}, keepGoing(2));

    EXPECT_EQ(namesOf(result.failed), Names{"broken"});
    EXPECT_FALSE(exists("second.txt"));
}

// Stopping

TEST_F(ParallelRunServicesTest, HowAServiceEndsWhenItIsStoppedDoesNotCount) {
    addService("mail", {kSilent + "trap 'echo bye; exit 1' TERM; touch mail.txt; " + kIdle}, whenThere("mail.txt"));
    addTarget("seed", {"true"});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"mail"}}, {{"seed"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(out(), "mail | bye\n");
    EXPECT_EQ(log(), "");
}

TEST_F(ParallelRunServicesTest, AServiceThatIgnoresTheRequestIsKilledAfterTheGracePeriod) {
    addService("mail", {"echo $$ > mail.pid; " + kStubborn}, whenThere("stubborn.txt"));
    addTarget("seed", {"true"});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"mail"}}, {{"seed"}}}, {1, false, 100ms});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(log(), "notch: killed 'mail': still running after 0 seconds\n");
    EXPECT_TRUE(isGone(read("mail.pid")));
}

TEST_F(ParallelRunServicesTest, CtrlCWhileAServiceIsNotReadyStopsItAndItsCheck) {
    out_buffer_.whenShown({"mail | ready"}, [] { raise(SIGINT); });
    addService("mail", {waitFor("check.pid") + "; echo $$ > mail.pid; " + stopsOn("INT")}, "trap '' INT TERM; echo $$ > check.pid; " + kIdle);
    addTarget("seed", {"touch seed.txt"});
    letNeed("seed", {"mail"});
    WritingCheck check({}, log_);

    const ParallelResult result = runStagesWith(check, {{{"mail"}}, {{"seed"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitInterrupted);
    EXPECT_TRUE(log().ends_with("notch: interrupted\n(failed mail)\n")) << log();
    EXPECT_EQ(linesOfNotch(), "notch: interrupted\n");
    EXPECT_FALSE(exists("seed.txt"));
    EXPECT_TRUE(isGone(read("mail.pid")));
    EXPECT_TRUE(isGone(read("check.pid")));
}

TEST_F(ParallelRunServicesTest, CtrlCWhileServicesStopAtTheEndIsAnInterrupt) {
    out_buffer_.whenShown({"mail | stopping"}, [] { raise(SIGINT); });
    addService("mail", {kSilent + "trap 'echo stopping' TERM; touch mail.txt; " + kIdle}, whenThere("mail.txt"));
    addTarget("seed", {"true"});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"mail"}}, {{"seed"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitInterrupted);
    EXPECT_EQ(log(), "notch: interrupted\n");
}

TEST_F(ParallelRunServicesTest, ARequestToEndStopsAServiceAndItsCheck) {
    out_buffer_.whenShown({"mail | checking"}, [] { raise(SIGTERM); });
    addService("mail", {waitFor("check.pid") + "; echo $$ > mail.pid; echo checking; " + kIdle}, "trap '' INT TERM; echo $$ > check.pid; " + kIdle);
    addTarget("seed", {"true"});
    letNeed("seed", {"mail"});

    EXPECT_EXIT(runStages({{{"mail"}}, {{"seed"}}}, withJobs(1)), ::testing::KilledBySignal(SIGTERM), "");

    EXPECT_TRUE(isGone(read("mail.pid")));
    EXPECT_TRUE(isGone(read("check.pid")));
}

TEST_F(ParallelRunServicesTest, ANeededServiceEndedByAnInterruptInterruptsTheRun) {
    addService("mail", {"touch mail.txt; " + waitFor("ready.txt") + "; kill -INT $$"}, whenThere("mail.txt"));
    addTarget("seed", {stopsOn("INT")});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"mail"}}, {{"seed"}}}, keepGoing(1));

    EXPECT_EQ(result.exit_code, kExitInterrupted);
    EXPECT_EQ(linesOfNotch(), "notch: interrupted\n");
}

TEST_F(ParallelRunServicesTest, ACheckEndedByAnInterruptOnlyFailed) {
    addService("mail", {serve("mail")}, "[ -f again.txt ] && exit 0; touch again.txt; kill -INT $$");
    addTarget("seed", {"true"});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"mail"}}, {{"seed"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(log(), "");
}

TEST_F(ParallelRunServicesTest, WhatACheckLeavesBehindIsKilledWhenItEnds) {
    // The second check gives a killed process a moment to disappear.
    addService("mail", {serve("mail")},
               "if [ -f left.pid ]; then n=0; while kill -0 $(cat left.pid) && [ $n -lt 100 ]; do sleep 0.02; n=$((n+1)); done; "
               "[ $n -lt 100 ] || touch alive.txt; exit 0; fi; "
               "{ " +
                       kIdle + "; } & echo $! > left.pid; exit 1");
    addTarget("seed", {"true"});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"mail"}}, {{"seed"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitOk) << log();
    EXPECT_FALSE(exists("alive.txt"));
}

TEST_F(ParallelRunServicesTest, AServiceThatEndsTakesItsCheckWithIt) {
    addService("mail", {waitFor("check.pid") + "; exit 3"}, "trap '' INT TERM; echo $$ > check.pid; " + kIdle);
    addTarget("seed", {"true"});
    addTarget("other", {"n=0; while kill -0 $(cat check.pid) 2>/dev/null && [ $n -lt 100 ]; do sleep 0.02; n=$((n+1)); done; [ $n -lt 100 ]"});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"mail"}}, {{"seed"}}, {{"other"}}}, keepGoing(1));

    EXPECT_EQ(namesOf(result.failed), Names{"mail"});
}

TEST_F(ParallelRunServicesTest, OutputThatCannotBeWrittenStopsAServiceAndItsCheck) {
    out_buffer_.whenShown({"mail | lost"}, [this] { out_buffer_.breakDown(); });
    addService("mail", {waitFor("check.pid") + "; echo $$ > mail.pid; echo lost; " + kIdle}, "trap '' INT TERM; echo $$ > check.pid; " + kIdle);
    addTarget("seed", {"true"});
    letNeed("seed", {"mail"});

    const ParallelResult result = runStages({{{"mail"}}, {{"seed"}}}, withJobs(1));

    EXPECT_EQ(result.exit_code, kExitTargetFailed);
    EXPECT_EQ(log(), "");
    EXPECT_TRUE(isGone(read("mail.pid")));
    EXPECT_TRUE(isGone(read("check.pid")));
}

#endif

}  // namespace
}  // namespace notch
