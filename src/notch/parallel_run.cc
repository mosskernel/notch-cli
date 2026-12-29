#include "notch/parallel_run.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include "notch/cli.h"
#include "notch/prefixed_output.h"
#include "notch/process.h"
#include "notch/project.h"
#include "notch/step_report.h"
#include "notch/target_arguments.h"
#include "notch/target_check.h"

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
    kNothingLeft,  // with keep_going: a Target failed, and nothing runs or can start
    kFailed,       // also when output can't be written
    kInterrupted,
    kEndRequested,
};

// How far one Target is.
struct TargetProgress {
    enum class State {
        kWaiting,    // its turn hasn't come
        kBegun,      // it has to run, and hasn't ended; also before its first Step
        kSucceeded,  // also when it was up to date
        kFailed,
    };

    const StageTarget *target;
    std::size_t stage;  // index of its stage
    std::size_t steps_started = 0;
    State state = State::kWaiting;
    bool killed = false;  // the line about it was written
};

// How far one stage is.
struct StageProgress {
    std::size_t first_target;            // index of its first Target; the others follow it
    std::size_t unfinished;              // how many of its Targets haven't ended
    std::vector<std::size_t> waits_for;  // indexes of Targets
    bool begun = false;                  // its turn came, also when all its Targets were up to date
};

// A Step that was started, and where its output goes.
struct StartedStep {
    std::size_t target;  // index of its Target
    PrefixedOutput out;
    PrefixedOutput err;
};

// The text of a Step as it runs: with the Target arguments when it is the last one.
std::string stepText(const StageTarget &target, std::size_t index, ShellKind kind) {
    const std::vector<std::string> &steps = target.target->steps;
    return index + 1 == steps.size() ? appendArguments(kind, steps[index], target.args) : steps[index];
}

// One call of runParallel, once there is a group to run the Steps in. Targets are
// counted through all stages, in the order of the stages and their targets.
class ParallelRun {
public:
    // Everything passed must outlive this object.
    ParallelRun(std::span<const ParallelStage> stages, std::size_t name_width, const ParallelOptions &options,
                TargetCheck &check, const Shell &shell, std::ostream &out, std::ostream &log, ProcessGroup &group)
        : name_width_(name_width), options_(options), check_(check), shell_(shell), out_(out), log_(log), group_(group) {
        std::unordered_map<const Target *, std::size_t> indexes;
        for (const ParallelStage &stage : stages) {
            StageProgress progress{targets_.size(), stage.targets.size(), {}};
            for (const Target *target : stage.waits_for) {
                progress.waits_for.push_back(indexes.at(target));
            }
            for (const StageTarget &target : stage.targets) {
                indexes.emplace(target.target, targets_.size());
                targets_.push_back({&target, stages_.size()});
            }
            stages_.push_back(std::move(progress));
        }
    }

    // Runs the stages and stops what they leave behind. Returns the result, or ends
    // notch when it was asked to end.
    ParallelResult run() {
        startReadyStages();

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
        finishStoppedTargets();
        if (end_requested_) {
            group_.endNotch();
        }

        return result();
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

        const std::size_t index = step.target;
        const TargetProgress &target = targets_[index];
        if (ended.result.end == StepResult::End::kInterrupted) {
            stop(Cause::kInterrupted, StopRequest::kInterrupt);
            key_press_handled_ = kKeyReachesSteps;
        } else if (ended.result.end != StepResult::End::kExited || ended.result.code != 0) {
            failTarget(index, [&] { writeFailure(log_, target.target->shown_name, target.steps_started, ended.result); });
            startReadyStages();
        } else if (target.steps_started < target.target->target->steps.size()) {
            startNextStep(index);
            startReadyStages();
        } else {
            endTarget(index, TargetProgress::State::kSucceeded);
            finishTarget(index);
            startReadyStages();
        }
    }

    void handle(const ProcessGroup::Killed &killed) {
        TargetProgress &target = targets_[steps_[killed.id].target];
        if (target.killed) return;

        target.killed = true;
        log_ << "notch: killed '" << target.target->shown_name << "': still running after "
             << std::chrono::duration_cast<std::chrono::seconds>(options_.grace_period).count() << " seconds\n";
        flush();
    }

    void handle(const ProcessGroup::Interrupted & /*interrupted*/) {
        if (!cause_) {
            stop(Cause::kInterrupted, StopRequest::kInterrupt);
            return;
        }
        if (std::exchange(key_press_handled_, false)) return;

        group_.killAll();
        if (!onlyLeftoversStopped()) return;

        if (options_.keep_going) {
            interrupted_while_stopping_ = true;
        } else {
            cause_ = Cause::kInterrupted;
        }
    }

    void handle(const ProcessGroup::EndRequested & /*requested*/) {
        end_requested_ = true;
        if (!cause_) {
            stop(Cause::kEndRequested, StopRequest::kEnd);
        }
    }

    // A stub: next is never asked to wait until a moment yet.
    void handle(const ProcessGroup::TimedOut & /*timed_out*/) {}

    // Starts the stages that are ready, in order, while a Job is free. Ends the run
    // when nothing runs after that, since then nothing can start any more either. Does
    // nothing once the run stops.
    void startReadyStages() {
        // One pass is enough: only a Target that is up to date makes other stages ready here,
        // and those come later.
        for (StageProgress &stage : stages_) {
            if (cause_ || running_stages_ == options_.jobs) break;

            if (!stage.begun && isReady(stage)) {
                startStage(stage);
            }
        }
        if (cause_ || running_stages_ > 0) return;

        stop(failedTargets().empty() ? Cause::kSucceeded : Cause::kNothingLeft, StopRequest::kEnd);
    }

    bool isReady(const StageProgress &stage) const {
        return std::all_of(stage.waits_for.begin(), stage.waits_for.end(), [this](std::size_t target) {
            return targets_[target].state == TargetProgress::State::kSucceeded;
        });
    }

    // Finds out which Targets of a stage have to run and starts those, or the ones before
    // the one that stops the run. The stage takes a Job only when there are any.
    void startStage(StageProgress &stage) {
        stage.begun = true;

        const std::size_t end = stage.first_target + stage.unfinished;
        for (std::size_t index = stage.first_target; index < end; ++index) {
            TargetProgress &target = targets_[index];
            if (check_.begin(*target.target->target) == TargetTurn::kRun) {
                target.state = TargetProgress::State::kBegun;
            } else {
                target.state = TargetProgress::State::kSucceeded;
                --stage.unfinished;
            }

            // The check writes lines of its own.
            flush();
            if (cause_) return;
        }
        if (stage.unfinished == 0) return;

        ++running_stages_;
        for (std::size_t index = stage.first_target; index < end && !cause_; ++index) {
            if (targets_[index].state == TargetProgress::State::kBegun) {
                startNextStep(index);
            }
        }
    }

    // Starts the next Step of a Target, which must have one. The Target fails when that
    // can't be done, and the run stops when the echo can't be written.
    void startNextStep(std::size_t index) {
        TargetProgress &target = targets_[index];
        const StageTarget &listed = *target.target;
        const std::string step = stepText(listed, target.steps_started++, shell_.kind);

        writeEcho(log_, listed.shown_name, step);
        flush();
        if (cause_) return;

        // Ids count from 0, so they are the indexes in steps_.
        steps_.push_back({index, PrefixedOutput(listed.shown_name, name_width_, out_), PrefixedOutput(listed.shown_name, name_width_, log_)});
        try {
            group_.start(shell_, step, listed.root / listed.target->cwd, listed.target->env);
        } catch (const StepStartError &error) {
            steps_.pop_back();
            failTarget(index, [&] { writeStartFailure(log_, listed.shown_name, target.steps_started, error); });
        }
    }

    // Notes that a Target failed, writes its failure line with write_line, and tells the
    // check. Stops the run, unless it keeps going.
    template <typename WriteLine>
    void failTarget(std::size_t index, const WriteLine &write_line) {
        endTarget(index, TargetProgress::State::kFailed);
        if (options_.keep_going) {
            write_line();
            flush();
        } else {
            stop(Cause::kFailed, StopRequest::kEnd);
            write_line();
            writeUnfinished();
        }

        finishTarget(index);
    }

    // Notes how a Target ended, which frees the Job of its stage after the last one.
    void endTarget(std::size_t index, TargetProgress::State state) {
        targets_[index].state = state;
        if (--stages_[targets_[index].stage].unfinished == 0) {
            --running_stages_;
        }
    }

    // Tells the check how a Target ended. One that is still unfinished was stopped.
    void finishTarget(std::size_t index) {
        const TargetProgress &target = targets_[index];
        check_.finish(*target.target->target, target.state == TargetProgress::State::kSucceeded);
        flush();
    }

    // Tells the check about every Target that the stop ended, or kept from starting.
    void finishStoppedTargets() {
        for (std::size_t index = 0; index < targets_.size(); ++index) {
            if (targets_[index].state == TargetProgress::State::kBegun) {
                finishTarget(index);
            }
        }
    }

    void stop(Cause cause, StopRequest request) {
        cause_ = cause;
        group_.askToStop(request);
    }

    // Writes which Targets are stopped because another one failed: all that
    // began and haven't ended.
    void writeUnfinished() {
        std::vector<std::string> names;
        for (const TargetProgress &target : targets_) {
            if (target.state == TargetProgress::State::kBegun) {
                names.push_back(target.target->shown_name);
            }
        }

        writeStopping(log_, names);
    }

    // Flushes both streams, and stops the run when one of them can't be written.
    void flush() {
        out_.flush();
        log_.flush();
        if (out_ && log_) return;

        if (!cause_) {
            stop(Cause::kFailed, StopRequest::kEnd);
        } else if (onlyLeftoversStopped()) {
            // Every Target had ended, but not everything they wrote was shown.
            cause_ = Cause::kFailed;
        }
    }

    // Whether the run stops because every Target that could run has ended.
    bool onlyLeftoversStopped() const {
        return cause_ == Cause::kSucceeded || cause_ == Cause::kNothingLeft;
    }

    std::vector<const Target *> failedTargets() const {
        std::vector<const Target *> failed;
        for (const TargetProgress &target : targets_) {
            if (target.state == TargetProgress::State::kFailed) {
                failed.push_back(target.target->target);
            }
        }

        return failed;
    }

    ParallelResult result() const {
        if (cause_ == Cause::kSucceeded) return {kExitOk, {}, interrupted_while_stopping_};
        if (cause_ == Cause::kNothingLeft) return {kExitTargetFailed, failedTargets(), interrupted_while_stopping_};
        if (cause_ == Cause::kInterrupted) return {kExitInterrupted, {}};

        return {kExitTargetFailed, {}, interrupted_while_stopping_};
    }

    std::size_t name_width_;
    const ParallelOptions &options_;
    TargetCheck &check_;
    const Shell &shell_;
    std::ostream &out_;
    std::ostream &log_;
    ProcessGroup &group_;

    std::vector<TargetProgress> targets_;  // of all stages
    std::vector<StageProgress> stages_;
    std::size_t running_stages_ = 0;  // each takes a Job
    std::vector<StartedStep> steps_;  // by StepId
    std::optional<Cause> cause_;      // empty until the run stops
    bool end_requested_ = false;
    bool interrupted_while_stopping_ = false;
    bool key_press_handled_ = false;  // the next Interrupted is for the key press that ended a Step
};

// Writes the lines for a group that can't be set up, as if the first Step of the
// first Target couldn't start. targets are those of the first stage.
void writeSetUpFailure(std::span<const StageTarget> targets, ShellKind kind, std::ostream &log, const StepStartError &error) {
    const StageTarget &first = targets.front();
    writeEcho(log, first.shown_name, stepText(first, 0, kind));
    writeStartFailure(log, first.shown_name, 1, error);

    std::vector<std::string> others;
    for (const StageTarget &target : targets.subspan(1)) {
        others.push_back(target.shown_name);
    }
    writeStopping(log, others);
}

}  // namespace

ParallelResult runParallel(std::span<const ParallelStage> stages, std::size_t name_width,
                           const ParallelOptions &options, TargetCheck &check, const Shell &shell,
                           std::ostream &out, std::ostream &log) {
    // The group changes how both streams are written while it lives.
    out.flush();
    log.flush();

    std::optional<ProcessGroup> group;
    try {
        group.emplace(options.grace_period);
    } catch (const StepStartError &error) {
        writeSetUpFailure(stages.front().targets, shell.kind, log, error);
        return {kExitTargetFailed, {}};
    }

    return ParallelRun(stages, name_width, options, check, shell, out, log, *group).run();
}

}  // namespace notch
