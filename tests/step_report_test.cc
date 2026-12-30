#include "notch/step_report.h"

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <ostream>
#include <sstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "notch/process.h"

namespace notch {
namespace {

using Names = std::vector<std::string>;

// Keeps only what has been flushed, as a reader of notch's stderr sees it.
class FlushedBuffer : public std::stringbuf {
public:
    const std::string &flushed() const { return flushed_; }

protected:
    int sync() override {
        flushed_ = str();
        return 0;
    }

private:
    std::string flushed_;
};

std::string stoppingLine(const Names &shown_names) {
    FlushedBuffer buffer;
    std::ostream log(&buffer);
    writeStopping(log, shown_names);

    return buffer.flushed();
}

std::string summary(const Names &failed, const Names &skipped) {
    FlushedBuffer buffer;
    std::ostream log(&buffer);
    writeSummary(log, failed, skipped);

    return buffer.flushed();
}

// What write_lines writes to the log it gets, as far as that was flushed.
std::string linesOf(const std::function<void(std::ostream &)> &write_lines) {
    FlushedBuffer buffer;
    std::ostream log(&buffer);
    write_lines(log);

    return buffer.flushed();
}

// The lines about the last ready check of 'mail'.
std::string lastCheckLines(const LastCheck &check, std::size_t name_width = 0) {
    return linesOf([&](std::ostream &log) { writeLastCheck(log, "mail", name_width, check); });
}

TEST(StepReportTest, AnUpToDateTargetGivesOneLine) {
    EXPECT_EQ(linesOf([](std::ostream &log) { writeUpToDate(log, "core/build"); }), "> core/build: up to date\n");
}

TEST(StepReportTest, AnInputWithoutAMatchIsNamedAsWritten) {
    EXPECT_EQ(linesOf([](std::ostream &log) { writeUnmatchedInput(log, "build", "./src/**/*.ts"); }),
              "notch: warning: input './src/**/*.ts' of target 'build' matches no file, so it always runs\n");
}

TEST(StepReportTest, ASharedInputWithoutAMatchIsNamedAsWrittenWithItsProject) {
    EXPECT_EQ(linesOf([](std::ostream &log) { writeUnmatchedSharedInput(log, "contracts", "./src/**/*.ts"); }),
              "notch: warning: input './src/**/*.ts' of project 'contracts' matches no file, so targets that use it always run\n");
}

TEST(StepReportTest, AnUnreadableInputIsNamedWithTheReason) {
    EXPECT_EQ(linesOf([](std::ostream &log) { writeUnreadableInput(log, "api/build", "../secret", "Permission denied"); }),
              "notch: warning: cannot read input '../secret' of target 'api/build': Permission denied\n");
}

TEST(StepReportTest, AStoreProblemNamesThePathInUtf8) {
    std::filesystem::path path = std::filesystem::path("work") / u8"caf\u00e9" / ".notch";
    path.make_preferred();
    const std::string separator(1, static_cast<char>(std::filesystem::path::preferred_separator));

    EXPECT_EQ(linesOf([&](std::ostream &log) { writeStoreProblem(log, path, "Read-only file system"); }),
              "notch: warning: cannot update work" + separator + "caf\xC3\xA9" + separator + ".notch: Read-only file system\n");
}

TEST(StepReportTest, AServiceThatEndedWhileNeededGivesOneLine) {
    EXPECT_EQ(linesOf([](std::ostream &log) { writeEndedWhileNeeded(log, "core/mail"); }),
              "notch: target 'core/mail' failed: it ended while other targets need it\n");
}

TEST(StepReportTest, AServiceThatIsNotReadyInTimeIsNamedWithItsTimeLimit) {
    EXPECT_EQ(linesOf([](std::ostream &log) { writeNotReady(log, "mail", std::chrono::seconds(60)); }),
              "notch: target 'mail' failed: not ready after 60 seconds\n");
    EXPECT_EQ(linesOf([](std::ostream &log) { writeNotReady(log, "mail", std::chrono::seconds(1)); }),
              "notch: target 'mail' failed: not ready after 1 seconds\n");
}

TEST(StepReportTest, AReadyCheckThatCannotStartIsNamedWithTheReason) {
    EXPECT_EQ(linesOf([](std::ostream &log) { writeCheckStartFailure(log, "mail", StepStartError("Permission denied")); }),
              "notch: target 'mail' failed: cannot run its ready check: Permission denied\n");
}

TEST(StepReportTest, ALastCheckThatExitedGivesItsCode) {
    EXPECT_EQ(lastCheckLines({.result = StepResult{.end = StepResult::End::kExited, .code = 7}, .out = "", .err = ""}),
              "notch: the last ready check of 'mail' exited with 7\n");
}

TEST(StepReportTest, ALastCheckThatASignalEndedGivesTheSignal) {
    EXPECT_EQ(lastCheckLines({.result = StepResult{.end = StepResult::End::kSignaled, .code = 9}, .out = "", .err = ""}),
              "notch: the last ready check of 'mail' was killed by signal 9\n");
}

TEST(StepReportTest, ALastCheckThatAnInterruptEndedIsKilledBySignal2) {
    EXPECT_EQ(lastCheckLines({.result = StepResult{.end = StepResult::End::kInterrupted, .code = 0}, .out = "", .err = ""}),
              "notch: the last ready check of 'mail' was killed by signal 2\n");
}

TEST(StepReportTest, ALastCheckWithoutAResultWasStillRunning) {
    EXPECT_EQ(lastCheckLines({.result = std::nullopt, .out = "", .err = ""}),
              "notch: the last ready check of 'mail' was still running\n");
}

TEST(StepReportTest, TheOutputOfTheLastCheckIsPrefixedWithStdoutFirst) {
    EXPECT_EQ(lastCheckLines({.result = std::nullopt, .out = "one\n\ntwo", .err = "refused\nagain\n"}, 6),
              "notch: the last ready check of 'mail' was still running\n"
              "mail   | one\n"
              "mail   | \n"
              "mail   | two\n"
              "mail   | refused\n"
              "mail   | again\n");
}

TEST(StepReportTest, OnlyStderrOfTheLastCheckIsShownWhenStdoutIsEmpty) {
    EXPECT_EQ(lastCheckLines({.result = std::nullopt, .out = "", .err = "refused"}),
              "notch: the last ready check of 'mail' was still running\n"
              "mail | refused\n");
}

TEST(StepReportTest, StoppingNamesOneTarget) {
    EXPECT_EQ(stoppingLine({"frontend"}), "notch: stopping 'frontend'\n");
}

TEST(StepReportTest, StoppingNamesSeveralTargetsInTheOrderGiven) {
    EXPECT_EQ(stoppingLine({"web/dev", "api/dev", "docs"}), "notch: stopping 'web/dev', 'api/dev', 'docs'\n");
}

TEST(StepReportTest, StoppingNothingWritesNothing) {
    EXPECT_EQ(stoppingLine({}), "");
}

TEST(StepReportTest, ASummaryWithoutSkippedTargetsHasOnlyTheFailedLine) {
    EXPECT_EQ(summary({"core/build"}, {}), "notch: failed: 'core/build'\n");
}

TEST(StepReportTest, ASummaryNamesFailedAndThenSkippedTargetsInTheOrderGiven) {
    EXPECT_EQ(summary({"web/lint", "core/build"}, {"core/test", "app/test"}),
              "notch: failed: 'web/lint', 'core/build'\n"
              "notch: skipped: 'core/test', 'app/test'\n");
}

}  // namespace
}  // namespace notch
