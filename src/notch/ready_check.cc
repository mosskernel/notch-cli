#include "notch/ready_check.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

#include "notch/process.h"
#include "notch/step_report.h"

namespace notch {
namespace {

// Drops all but the last size bytes of text.
void keepLast(std::string &text, std::size_t size) {
    if (text.size() > size) {
        text.erase(0, text.size() - size);
    }
}

// Appends bytes to kept, of which only the last kMaxCheckOutput bytes matter. Lets it grow
// to twice that before it drops the rest, so that many small writes stay cheap.
void appendOutput(std::string &kept, std::string_view bytes) {
    if (bytes.size() > kMaxCheckOutput) {
        bytes.remove_prefix(bytes.size() - kMaxCheckOutput);
    }

    if (kept.size() + bytes.size() > 2 * kMaxCheckOutput) {
        keepLast(kept, kMaxCheckOutput - bytes.size());
    }

    kept.append(bytes);
}

// Drops what appendOutput kept too much.
void trimOutput(LastCheck &check) {
    keepLast(check.out, kMaxCheckOutput);
    keepLast(check.err, kMaxCheckOutput);
}

}  // namespace

ReadyCheck::ReadyCheck(Clock::time_point started, std::chrono::seconds timeout)
    : give_up_at_(started + timeout), next_check_(started) {
}

ReadyCheck::Action ReadyCheck::dueAt(Clock::time_point now) const {
    if (now >= give_up_at_) return Action::kGiveUp;
    if (!running_ && now >= next_check_) return Action::kStartCheck;

    return Action::kWait;
}

ReadyCheck::Clock::time_point ReadyCheck::nextMoment() const {
    if (running_) return give_up_at_;

    return std::min(next_check_, give_up_at_);
}

void ReadyCheck::checkStarted() {
    running_.emplace();
}

void ReadyCheck::addOutput(OutputStream stream, std::string_view bytes) {
    appendOutput(stream == OutputStream::kOut ? running_->out : running_->err, bytes);
}

bool ReadyCheck::checkEnded(const StepResult &result, Clock::time_point now) {
    trimOutput(*running_);
    ended_ = std::move(running_);
    ended_->result = result;
    running_.reset();
    next_check_ = now + kReadyCheckInterval;

    return result.end == StepResult::End::kExited && result.code == 0;
}

LastCheck ReadyCheck::lastCheck() const {
    const bool show_running = running_ && (!ended_ || !running_->out.empty() || !running_->err.empty());
    LastCheck last = show_running ? *running_ : *ended_;
    trimOutput(last);

    return last;
}

}  // namespace notch
