#include "notch/step_report.h"

#include <filesystem>
#include <functional>
#include <ostream>
#include <sstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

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

TEST(StepReportTest, AnUpToDateTargetGivesOneLine) {
    EXPECT_EQ(linesOf([](std::ostream &log) { writeUpToDate(log, "core/build"); }), "> core/build: up to date\n");
}

TEST(StepReportTest, AnInputWithoutAMatchIsNamedAsWritten) {
    EXPECT_EQ(linesOf([](std::ostream &log) { writeUnmatchedInput(log, "build", "./src/**/*.ts"); }),
              "notch: warning: input './src/**/*.ts' of target 'build' matches no file, so it always runs\n");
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
