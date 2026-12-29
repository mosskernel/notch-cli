#ifndef NOTCH_READY_CHECK_H_
#define NOTCH_READY_CHECK_H_

// Internal to notch_core: when the ready check of a Service runs, and what it said. It
// starts no processes and reads no clock: the caller does both, and tells it.

#include <chrono>
#include <cstddef>
#include <optional>
#include <string_view>

#include "notch/process.h"
#include "notch/step_report.h"

namespace notch {

// How long after a ready check ended the next one is due.
constexpr std::chrono::milliseconds kReadyCheckInterval{200};

// How much of each output stream of a ready check is kept, in bytes: the last ones.
constexpr std::size_t kMaxCheckOutput = 64 * 1024;

// The ready checks of one Service, from the start of its last Step until it is ready or
// its time limit passes. One check runs at a time. Make one when the last Step has
// started, and don't use it any more once checkEnded returned true.
//
// Every moment passed is no earlier than those passed before.
class ReadyCheck {
public:
    using Clock = std::chrono::steady_clock;

    // What the caller has to do.
    enum class Action {
        kWait,        // nothing yet
        kStartCheck,  // start a check, and then call checkStarted
        kGiveUp,      // the time limit passed: the Service has failed
    };

    // started is when the last Step of the Service started, and timeout is its
    // ready_timeout, which counts from there.
    ReadyCheck(Clock::time_point started, std::chrono::seconds timeout);

    // What is due at now:
    // - kGiveUp from started + timeout on, also while a check runs. It goes before
    //   kStartCheck.
    // - kStartCheck when no check runs, and none was started yet or the last one ended at
    //   least kReadyCheckInterval ago. So the first check is due at once.
    // - kWait otherwise.
    // Changes nothing, so it gives the same again until the caller acts on it.
    Action dueAt(Clock::time_point now) const;

    // When dueAt can next give something else than kWait, as long as nothing else is
    // called: when the next check is due or the time limit passes, whichever is first,
    // and only the time limit while a check runs. It may be in the past, when that is due
    // already.
    Clock::time_point nextMoment() const;

    // Notes that a check was started. Only when none runs.
    void checkStarted();

    // Takes bytes that the running check, or a process it started, wrote to stream. They
    // may be empty and may hold NUL bytes. Of each stream only the last kMaxCheckOutput
    // bytes of this check are kept, without holding much more than that in memory. The
    // output of earlier checks is dropped, except what lastCheck still needs.
    void addOutput(OutputStream stream, std::string_view bytes);

    // Notes that the running check ended at now, with result. Returns true when the
    // Service is ready: when result is an exit with 0, also when the time limit has passed
    // by now. Otherwise the next check is due kReadyCheckInterval after now.
    bool checkEnded(const StepResult &result, Clock::time_point now);

    // The check to show when the Service isn't ready in time: the running one when it
    // wrote something or when none has ended yet, and otherwise the last one that ended.
    // Only once a check was started.
    LastCheck lastCheck() const;

private:
    Clock::time_point give_up_at_;
    Clock::time_point next_check_;      // when the next check is due; means nothing while one runs
    std::optional<LastCheck> running_;  // the check that runs, without a result
    std::optional<LastCheck> ended_;    // the last one that ended
};

}  // namespace notch

#endif  // NOTCH_READY_CHECK_H_
