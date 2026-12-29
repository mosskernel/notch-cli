#include "notch/ready_check.h"

#include <chrono>
#include <cstddef>
#include <string>

#include <gtest/gtest.h>

#include "notch/process.h"
#include "notch/step_report.h"

namespace notch {
namespace {

using namespace std::chrono_literals;

using Action = ReadyCheck::Action;

// When the last Step of the Service started, in every test.
constexpr ReadyCheck::Clock::time_point kStarted{1000s};

StepResult exitedWith(int code) {
    return {.end = StepResult::End::kExited, .code = code};
}

// A Service with a time limit of 60 seconds, whose first check runs.
ReadyCheck withRunningCheck() {
    ReadyCheck check(kStarted, 60s);
    check.checkStarted();

    return check;
}

TEST(ReadyCheckTest, TheFirstCheckIsDueAtOnce) {
    const ReadyCheck check(kStarted, 60s);

    EXPECT_EQ(check.dueAt(kStarted), Action::kStartCheck);
    EXPECT_LE(check.nextMoment(), kStarted);
}

TEST(ReadyCheckTest, AskingWhatIsDueChangesNothing) {
    const ReadyCheck check(kStarted, 60s);

    EXPECT_EQ(check.dueAt(kStarted), Action::kStartCheck);
    EXPECT_EQ(check.dueAt(kStarted), Action::kStartCheck);
}

TEST(ReadyCheckTest, NoCheckIsDueWhileOneRuns) {
    const ReadyCheck check = withRunningCheck();

    EXPECT_EQ(check.dueAt(kStarted), Action::kWait);
    EXPECT_EQ(check.dueAt(kStarted + 60s - 1ns), Action::kWait);
    EXPECT_EQ(check.nextMoment(), kStarted + 60s);
}

TEST(ReadyCheckTest, TheNextCheckIsDue200MillisecondsAfterTheLastOneEnded) {
    ReadyCheck check = withRunningCheck();
    const auto ended = kStarted + 5s;

    EXPECT_FALSE(check.checkEnded(exitedWith(1), ended));

    EXPECT_EQ(check.dueAt(ended), Action::kWait);
    EXPECT_EQ(check.dueAt(ended + 200ms - 1ns), Action::kWait);
    EXPECT_EQ(check.dueAt(ended + 200ms), Action::kStartCheck);
    EXPECT_EQ(check.dueAt(ended + 201ms), Action::kStartCheck);
    EXPECT_EQ(check.nextMoment(), ended + 200ms);
}

TEST(ReadyCheckTest, ACheckThatExitsWithZeroMakesTheServiceReady) {
    ReadyCheck check = withRunningCheck();

    EXPECT_TRUE(check.checkEnded(exitedWith(0), kStarted + 1s));
}

TEST(ReadyCheckTest, ACheckThatFailsTwiceAndThenSucceedsRunsThreeTimes) {
    ReadyCheck check = withRunningCheck();

    EXPECT_FALSE(check.checkEnded(exitedWith(1), kStarted + 1s));
    ASSERT_EQ(check.dueAt(kStarted + 2s), Action::kStartCheck);
    check.checkStarted();
    EXPECT_FALSE(check.checkEnded(exitedWith(1), kStarted + 3s));
    ASSERT_EQ(check.dueAt(kStarted + 4s), Action::kStartCheck);
    check.checkStarted();

    EXPECT_TRUE(check.checkEnded(exitedWith(0), kStarted + 5s));
}

TEST(ReadyCheckTest, ACheckEndedByASignalOrAnInterruptDoesNotMakeTheServiceReady) {
    ReadyCheck signaled = withRunningCheck();
    ReadyCheck interrupted = withRunningCheck();

    EXPECT_FALSE(signaled.checkEnded({.end = StepResult::End::kSignaled, .code = 9}, kStarted + 1s));
    EXPECT_FALSE(interrupted.checkEnded({.end = StepResult::End::kInterrupted, .code = 0}, kStarted + 1s));
}

TEST(ReadyCheckTest, TheTimeLimitPassesWhileACheckRuns) {
    const ReadyCheck check = withRunningCheck();

    EXPECT_EQ(check.dueAt(kStarted + 60s), Action::kGiveUp);
    EXPECT_EQ(check.dueAt(kStarted + 61s), Action::kGiveUp);
}

TEST(ReadyCheckTest, TheTimeLimitGoesBeforeACheckThatIsDue) {
    const ReadyCheck never_checked(kStarted, 1s);
    ReadyCheck check = withRunningCheck();
    check.checkEnded(exitedWith(1), kStarted + 1s);

    EXPECT_EQ(never_checked.dueAt(kStarted + 1s), Action::kGiveUp);
    EXPECT_EQ(check.dueAt(kStarted + 60s - 1ns), Action::kStartCheck);
    EXPECT_EQ(check.dueAt(kStarted + 60s), Action::kGiveUp);
}

TEST(ReadyCheckTest, TheTimeLimitIsTheNextMomentWhenItComesBeforeTheNextCheck) {
    ReadyCheck check = withRunningCheck();
    check.checkEnded(exitedWith(1), kStarted + 60s - 100ms);

    EXPECT_EQ(check.nextMoment(), kStarted + 60s);
    EXPECT_EQ(check.dueAt(kStarted + 60s - 1ns), Action::kWait);
    EXPECT_EQ(check.dueAt(kStarted + 60s), Action::kGiveUp);
}

TEST(ReadyCheckTest, ACheckThatSucceedsAfterTheTimeLimitStillMakesTheServiceReady) {
    ReadyCheck check = withRunningCheck();

    EXPECT_TRUE(check.checkEnded(exitedWith(0), kStarted + 61s));
}

TEST(ReadyCheckTest, TheLastCheckIsTheRunningOneWhenNoneHasEnded) {
    const ReadyCheck check = withRunningCheck();

    const LastCheck last = check.lastCheck();

    EXPECT_FALSE(last.result.has_value());
    EXPECT_EQ(last.out, "");
    EXPECT_EQ(last.err, "");
}

TEST(ReadyCheckTest, TheLastCheckIsTheOneThatEndedWhenNoneRuns) {
    ReadyCheck check = withRunningCheck();
    check.addOutput(OutputStream::kOut, "tried ");
    check.addOutput(OutputStream::kErr, "refused");
    check.addOutput(OutputStream::kOut, "once");
    check.checkEnded(exitedWith(7), kStarted + 1s);

    const LastCheck last = check.lastCheck();

    ASSERT_TRUE(last.result.has_value());
    EXPECT_EQ(last.result->end, StepResult::End::kExited);
    EXPECT_EQ(last.result->code, 7);
    EXPECT_EQ(last.out, "tried once");
    EXPECT_EQ(last.err, "refused");
}

TEST(ReadyCheckTest, TheLastCheckIsTheEndedOneWhileTheRunningOneWroteNothing) {
    ReadyCheck check = withRunningCheck();
    check.addOutput(OutputStream::kErr, "refused");
    check.checkEnded(exitedWith(7), kStarted + 1s);
    check.checkStarted();
    check.addOutput(OutputStream::kOut, "");

    const LastCheck last = check.lastCheck();

    ASSERT_TRUE(last.result.has_value());
    EXPECT_EQ(last.result->code, 7);
    EXPECT_EQ(last.err, "refused");
}

TEST(ReadyCheckTest, TheLastCheckIsTheRunningOneOnceItWroteToEitherStream) {
    for (const OutputStream stream : {OutputStream::kOut, OutputStream::kErr}) {
        ReadyCheck check = withRunningCheck();
        check.addOutput(OutputStream::kOut, "old");
        check.addOutput(OutputStream::kErr, "old");
        check.checkEnded(exitedWith(7), kStarted + 1s);
        check.checkStarted();
        check.addOutput(stream, "new");

        const LastCheck last = check.lastCheck();

        EXPECT_FALSE(last.result.has_value());
        EXPECT_EQ(last.out + last.err, "new");
    }
}

TEST(ReadyCheckTest, TheOutputOfAnEarlierCheckIsDroppedWhenTheNextOneEnds) {
    ReadyCheck check = withRunningCheck();
    check.addOutput(OutputStream::kOut, "old");
    check.checkEnded(exitedWith(7), kStarted + 1s);
    check.checkStarted();
    check.checkEnded(exitedWith(8), kStarted + 2s);

    const LastCheck last = check.lastCheck();

    ASSERT_TRUE(last.result.has_value());
    EXPECT_EQ(last.result->code, 8);
    EXPECT_EQ(last.out, "");
}

TEST(ReadyCheckTest, OutputIsKeptByteForByte) {
    const std::string bytes("a\0b\r\n\xFF", 6);
    ReadyCheck check = withRunningCheck();

    check.addOutput(OutputStream::kOut, bytes);

    EXPECT_EQ(check.lastCheck().out, bytes);
}

TEST(ReadyCheckTest, OnlyTheLast64KiBOfAStreamAreKept) {
    const std::string rest(kMaxCheckOutput - 1, 'x');

    for (const std::string start : {"", "a", "ab", "abc"}) {
        ReadyCheck check = withRunningCheck();
        check.addOutput(OutputStream::kOut, start + rest);
        check.addOutput(OutputStream::kErr, "short");

        const std::string kept = start.empty() ? rest : start.back() + rest;
        EXPECT_EQ(check.lastCheck().out, kept) << start;
        EXPECT_EQ(check.lastCheck().err, "short") << start;

        check.checkEnded(exitedWith(1), kStarted + 1s);
        EXPECT_EQ(check.lastCheck().out, kept) << start;
    }
}

TEST(ReadyCheckTest, OnlyTheLast64KiBAreKeptOfOutputThatComesInPieces) {
    ReadyCheck check = withRunningCheck();
    std::string written;

    for (int number = 0; written.size() < 5 * kMaxCheckOutput; ++number) {
        const std::string piece = std::to_string(number) + std::string(static_cast<std::size_t>(number % 7) * 1000, '.') + "\n";
        check.addOutput(OutputStream::kErr, piece);
        written += piece;

        const std::size_t dropped = written.size() > kMaxCheckOutput ? written.size() - kMaxCheckOutput : 0;
        ASSERT_EQ(check.lastCheck().err, written.substr(dropped)) << "after piece " << number;
    }
}

}  // namespace
}  // namespace notch
