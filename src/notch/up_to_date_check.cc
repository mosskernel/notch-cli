#include "notch/up_to_date_check.h"

#include <ostream>
#include <vector>

#include "notch/process.h"
#include "notch/project.h"
#include "notch/target_check.h"

namespace notch {

struct UpToDateCheck::Impl {};

UpToDateCheck::UpToDateCheck(std::vector<CheckedTarget> /*targets*/, bool /*force*/, ShellKind /*shell*/, std::ostream & /*log*/) {
}

UpToDateCheck::~UpToDateCheck() = default;

TargetTurn UpToDateCheck::begin(const Target & /*target*/) {
    return TargetTurn::kRun;
}

void UpToDateCheck::finish(const Target & /*target*/, bool /*succeeded*/) {
}

}  // namespace notch
