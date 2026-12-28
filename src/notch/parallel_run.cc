#include "notch/parallel_run.h"

#include <chrono>
#include <cstddef>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "notch/cli.h"
#include "notch/prefixed_output.h"
#include "notch/process.h"
#include "notch/project.h"
#include "notch/step_report.h"

namespace notch {
namespace {

// Whether a key press that interrupts notch can also end a Step by itself. On Windows,
// Ctrl-Break goes to every process on the console, in any order. On Unix the Steps
// aren't in the process group that gets the key.
#ifdef _WIN32
constexpr bool kKeyReachesSteps = true;
#else
constexpr bool kKeyReachesSteps = false;
#endif

// Why a run stops: the first thing that ended it.
enum class Cause {
    kSucceeded,
    kFailed,  // also when output can't be written
    kInterrupted,
    kEndRequested,
};

// How far one listed Target is.
struct Progress {
    std::size_t steps_started = 0;
    bool finished = false;  // every Step succeeded
    bool killed = false;    // the line about it was written
};

// A Step that was started, and where its output goes.
struct StartedStep {
    std::size_t target;  // index in the listed Targets
    PrefixedOutput out;
    PrefixedOutput err;
};

// Writes that the Targets called names are stopped, or nothing when there are none.
void writeStoppingLine(std::ostream &log, std::span<const std::string> names) {
    if (names.empty()) return;

    log << "notch: stopping ";
    for (std::size_t index = 0; index < names.size(); ++index) {
        log << (index == 0 ? "'" : ", '") << names[index] << "'";
    }
    log << '\n'
        << std::flush;
}

// One call of runParallel, once there is a group to run the Steps in.
class ParallelRun {
public:
    // Everything passed must outlive this object.
    ParallelRun(std::span<const ListedTarget> targets, std::size_t name_width, const Shell &shell,
                std::ostream &out, std::ostream &log, std::chrono::milliseconds grace_period, ProcessGroup &group)
        : targets_(targets), name_width_(name_width), shell_(shell), out_(out), log_(log), grace_period_(grace_period), group_(group), progress_(targets.size()) {}

    // Runs the Targets and stops what they leave behind. Returns the exit code, or
    // ends notch when it was asked to end.
    int run() {
        for (std::size_t target = 0; target < targets_.size() && !cause_; ++target) {
            startNextStep(target);
        }

        while (const std::optional<ProcessGroup::Event> event = group_.next()) {
            std::visit([this](const auto &happened) { handle(happened); }, *event);
        }

        // What processes in the background wrote after their Step ended.
        for (StartedStep &step : steps_) {
            step.out.finish();
            step.err.finish();
        }
        flush();

        if (cause_ == Cause::kInterrupted) {
            writeInterrupted(log_);
        }
        if (end_requested_) {
            group_.endNotch();
        }

        return exitCode();
    }

private:
    void handle(const ProcessGroup::Output &output) {
        StartedStep &step = steps_[output.id];
        (output.stream == OutputStream::kOut ? step.out : step.err).write(output.bytes);
        flush();
    }

    void handle(const ProcessGroup::Ended &ended) {
        StartedStep &step = steps_[ended.id];
        step.out.finish();
        step.err.finish();
        flush();
        if (cause_) return;

        const std::size_t target = step.target;
        if (ended.result.end == StepResult::End::kInterrupted) {
            stop(Cause::kInterrupted, StopRequest::kInterrupt);
            key_press_handled_ = kKeyReachesSteps;
        } else if (ended.result.end != StepResult::End::kExited || ended.result.code != 0) {
            stop(Cause::kFailed, StopRequest::kEnd);
            writeFailure(log_, targets_[target].shown_name, progress_[target].steps_started, ended.result);
            writeStopping(target);
        } else if (progress_[target].steps_started < targets_[target].target->steps.size()) {
            startNextStep(target);
        } else {
            finishTarget(target);
        }
    }

    void handle(const ProcessGroup::Killed &killed) {
        const std::size_t target = steps_[killed.id].target;
        if (progress_[target].killed) return;

        progress_[target].killed = true;
        log_ << "notch: killed '" << targets_[target].shown_name << "': still running after "
             << std::chrono::duration_cast<std::chrono::seconds>(grace_period_).count() << " seconds\n";
        flush();
    }

    void handle(const ProcessGroup::Interrupted & /*interrupted*/) {
        if (!cause_) {
            stop(Cause::kInterrupted, StopRequest::kInterrupt);
            return;
        }
        if (std::exchange(key_press_handled_, false)) return;

        group_.killAll();
        if (cause_ == Cause::kSucceeded) {
            cause_ = Cause::kInterrupted;
        }
    }

    void handle(const ProcessGroup::EndRequested & /*requested*/) {
        end_requested_ = true;
        if (!cause_) {
            stop(Cause::kEndRequested, StopRequest::kEnd);
        }
    }

    // Starts the next Step of a Target, which must have one. Stops the run when that
    // fails, or when the echo can't be written.
    void startNextStep(std::size_t target) {
        const ListedTarget &listed = targets_[target];
        const std::string &step = listed.target->steps[progress_[target].steps_started++];

        writeEcho(log_, listed.shown_name, step);
        flush();
        if (cause_) return;

        // Ids count from 0, so they are the indexes in steps_.
        steps_.push_back({target, PrefixedOutput(listed.shown_name, name_width_, out_), PrefixedOutput(listed.shown_name, name_width_, log_)});
        try {
            group_.start(shell_, step, listed.root / listed.target->cwd, listed.target->env);
        } catch (const StepStartError &error) {
            steps_.pop_back();
            stop(Cause::kFailed, StopRequest::kEnd);
            writeStartFailure(log_, listed.shown_name, progress_[target].steps_started, error);
            writeStopping(target);
        }
    }

    // Notes that every Step of a Target succeeded, and ends the run after the last one.
    void finishTarget(std::size_t target) {
        progress_[target].finished = true;
        for (const Progress &progress : progress_) {
            if (!progress.finished) return;
        }

        stop(Cause::kSucceeded, StopRequest::kEnd);
    }

    void stop(Cause cause, StopRequest request) {
        cause_ = cause;
        group_.askToStop(request);
    }

    // Writes which Targets are stopped because of failed: all others that haven't
    // finished.
    void writeStopping(std::size_t failed) {
        std::vector<std::string> names;
        for (std::size_t target = 0; target < targets_.size(); ++target) {
            if (target != failed && !progress_[target].finished) {
                names.push_back(targets_[target].shown_name);
            }
        }

        writeStoppingLine(log_, names);
    }

    // Flushes both streams, and stops the run when one of them can't be written.
    void flush() {
        out_.flush();
        log_.flush();
        if (out_ && log_) return;

        if (!cause_) {
            stop(Cause::kFailed, StopRequest::kEnd);
        } else if (cause_ == Cause::kSucceeded) {
            // The Targets succeeded, but not everything they wrote was shown.
            cause_ = Cause::kFailed;
        }
    }

    int exitCode() const {
        if (cause_ == Cause::kSucceeded) return kExitOk;
        if (cause_ == Cause::kInterrupted) return kExitInterrupted;

        return kExitTargetFailed;
    }

    std::span<const ListedTarget> targets_;
    std::size_t name_width_;
    const Shell &shell_;
    std::ostream &out_;
    std::ostream &log_;
    std::chrono::milliseconds grace_period_;
    ProcessGroup &group_;

    std::vector<Progress> progress_;  // by index in targets_
    std::vector<StartedStep> steps_;  // by StepId
    std::optional<Cause> cause_;      // empty until the run stops
    bool end_requested_ = false;
    bool key_press_handled_ = false;  // the next Interrupted is for the key press that ended a Step
};

// Writes the lines for a group that can't be set up, as if the first Step of the
// first Target couldn't start.
void writeSetUpFailure(std::span<const ListedTarget> targets, std::ostream &log, const StepStartError &error) {
    const ListedTarget &first = targets.front();
    writeEcho(log, first.shown_name, first.target->steps.front());
    writeStartFailure(log, first.shown_name, 1, error);

    std::vector<std::string> others;
    for (const ListedTarget &target : targets.subspan(1)) {
        others.push_back(target.shown_name);
    }
    writeStoppingLine(log, others);
}

}  // namespace

int runParallel(std::span<const ListedTarget> targets, std::size_t name_width, const Shell &shell,
                std::ostream &out, std::ostream &log, std::chrono::milliseconds grace_period) {
    // The group changes how both streams are written while it lives.
    out.flush();
    log.flush();

    std::optional<ProcessGroup> group;
    try {
        group.emplace(grace_period);
    } catch (const StepStartError &error) {
        writeSetUpFailure(targets, log, error);
        return kExitTargetFailed;
    }

    return ParallelRun(targets, name_width, shell, out, log, grace_period, *group).run();
}

}  // namespace notch
