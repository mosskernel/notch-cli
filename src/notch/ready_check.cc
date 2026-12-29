#include "notch/ready_check.h"

#include <chrono>
#include <string_view>

#include "notch/process.h"
#include "notch/step_report.h"

namespace notch {

ReadyCheck::ReadyCheck(Clock::time_point started, std::chrono::seconds timeout)
    : give_up_at_(started + timeout), next_check_(started) {
}

// A stub: it always waits.
ReadyCheck::Action ReadyCheck::dueAt(Clock::time_point /*now*/) const {
    return Action::kWait;
}

ReadyCheck::Clock::time_point ReadyCheck::nextMoment() const {
    return Clock::time_point::max();
}

void ReadyCheck::checkStarted() {
}

void ReadyCheck::addOutput(OutputStream /*stream*/, std::string_view /*bytes*/) {
}

bool ReadyCheck::checkEnded(const StepResult & /*result*/, Clock::time_point /*now*/) {
    return false;
}

LastCheck ReadyCheck::lastCheck() const {
    return {};
}

}  // namespace notch
