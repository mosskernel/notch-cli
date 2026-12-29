#ifndef NOTCH_TESTS_TARGET_CHECK_TEST_SUPPORT_H_
#define NOTCH_TESTS_TARGET_CHECK_TEST_SUPPORT_H_

// Header-only TargetChecks for the tests of what uses one.

#include <ostream>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "notch/project.h"
#include "notch/step_report.h"
#include "notch/target_check.h"

namespace notch {

// Lets every Target run, as if none has inputs. Writes nothing.
class AlwaysRun : public TargetCheck {
public:
    TargetTurn begin(const Target & /*target*/) override { return TargetTurn::kRun; }

    void finish(const Target & /*target*/, bool /*succeeded*/) override {}
};

// Is told which Targets are up to date, and records every call.
class RecordingCheck : public TargetCheck {
public:
    // up_to_date holds the names of the Targets that are up to date, as in Target::name.
    // Their up-to-date lines go to log, with those names, as a real one writes them. log
    // must outlive this object.
    RecordingCheck(std::set<std::string> up_to_date, std::ostream &log)
        : up_to_date_(std::move(up_to_date)), log_(log) {}

    TargetTurn begin(const Target &target) override {
        calls_.push_back("begin " + target.name);
        if (!up_to_date_.contains(target.name)) return TargetTurn::kRun;

        writeUpToDate(log_, target.name);
        return TargetTurn::kUpToDate;
    }

    void finish(const Target &target, bool succeeded) override {
        calls_.push_back((succeeded ? "succeeded " : "failed ") + target.name);
    }

    // Every call so far, in order: "begin <name>" for begin, and "succeeded <name>" or
    // "failed <name>" for finish.
    const std::vector<std::string> &calls() const { return calls_; }

private:
    std::set<std::string> up_to_date_;
    std::ostream &log_;
    std::vector<std::string> calls_;
};

}  // namespace notch

#endif  // NOTCH_TESTS_TARGET_CHECK_TEST_SUPPORT_H_
