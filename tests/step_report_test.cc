#include "notch/step_report.h"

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
