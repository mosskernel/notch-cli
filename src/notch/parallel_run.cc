#include "notch/parallel_run.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <map>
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
#include "notch/ready_check.h"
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
    kNothingLeft,  // with keep_going: a Target failed, and no ordinary one runs or can start
    kFailed,       // also when output can't be written
    kInterrupted,
    kEndRequested,
};

// How far one Target is. A Service is a Target with is_needed_service, as in
// parallel_run.h, and the others are ordinary.
struct TargetProgress {
    enum class State {
        kWaiting,    // its turn hasn't come
        kBegun,      // it has to run, and hasn't ended; also before its first Step
        kReady,      // a Service that is ready and hasn't ended
        kSucceeded,  // also when it was up to date
        kFailed,     // also when it is a Service whose Step still runs
        kEnded,      // a Service that ended when it wasn't needed any more
    };

    const StageTarget *target;
    std::size_t stage;               // index of its stage
    std::vector<std::size_t> needs;  // indexes of the Services that it needs
    std::size_t steps_started = 0;
    State state = State::kWaiting;
    bool needed = false;                                  // a Service that something still needs
    bool step_runs = false;                               // the Shell of one of its Steps hasn't ended
    bool finish_due = false;                              // it began, and the check wasn't told yet how it ended
    bool killed = false;                                  // the line about it was written
    std::optional<ReadyCheck> ready_check = {};           // from its last Step until it is ready or can't get ready
    std::optional<ProcessGroup::StepId> check_step = {};  // the check that runs, only with ready_check
};

// How far one stage is.
struct StageProgress {
    std::size_t first_target;            // index of its first Target; the others follow it
    std::size_t end_target;              // the index after its last Target
    std::vector<std::size_t> waits_for;  // indexes of Targets
    std::vector<std::size_t> needs;      // indexes of the Services that the stage itself needs
    bool begun = false;                  // its turn came, also when all its Targets were up to date
    bool skipped = false;                // its turn never comes, since something that it waits for failed
    bool has_job = false;
};

// Where the output of a Step goes.
struct StepOutput {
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
            StageProgress progress{targets_.size(), targets_.size() + stage.targets.size(),
                                   indexesOf(stage.waits_for, indexes), indexesOf(stage.needs, indexes)};
            for (const StageTarget &target : stage.targets) {
                indexes.emplace(target.target, targets_.size());
                targets_.push_back({&target, stages_.size(), indexesOf(target.needs, indexes)});
            }
            stages_.push_back(std::move(progress));
        }
        updateNeeds();
    }

    // Runs the stages and stops what they leave behind. Returns the result, or ends
    // notch when it was asked to end.
    ParallelResult run() {
        startStages();

        while (const std::optional<ProcessGroup::Event> event = group_.next(nextCheckMoment())) {
            std::visit([this](const auto &happened) { handle(happened); }, *event);
        }

        // What processes in the background wrote after their Step ended.
        for (auto &[id, step] : steps_) {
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
    using State = TargetProgress::State;

    static std::vector<std::size_t> indexesOf(const std::vector<const Target *> &targets,
                                              const std::unordered_map<const Target *, std::size_t> &indexes) {
        std::vector<std::size_t> found;
        for (const Target *target : targets) {
            found.push_back(indexes.at(target));
        }

        return found;
    }

    void handle(const ProcessGroup::Output &output) {
        if (const auto check = checks_.find(output.id); check != checks_.end()) {
            targets_[check->second].ready_check->addOutput(output.stream, output.bytes);
            return;
        }

        StepOutput &step = steps_.at(output.id);
        (output.stream == OutputStream::kOut ? step.out : step.err).write(output.bytes);
        flush();
    }

    void handle(const ProcessGroup::Ended &ended) {
        if (const auto check = checks_.find(ended.id); check != checks_.end()) {
            handleCheckEnded(check->second, ended.result);
            return;
        }

        StepOutput &step = steps_.at(ended.id);
        const std::size_t index = step.target;
        targets_[index].step_runs = false;
        step.out.finish();
        step.err.finish();
        flush();
        if (cause_) return;

        const TargetProgress &target = targets_[index];
        const StageTarget &listed = *target.target;
        if (listed.is_needed_service && (target.state == State::kFailed || !target.needed)) {
            endUnneededService(index);
        } else if (ended.result.end == StepResult::End::kInterrupted) {
            stop(Cause::kInterrupted, StopRequest::kInterrupt);
            key_press_handled_ = kKeyReachesSteps;
        } else if (ended.result.end != StepResult::End::kExited || ended.result.code != 0) {
            failTarget(index, [&] { writeFailure(log_, listed.shown_name, target.steps_started, ended.result); });
            startStages();
        } else if (target.steps_started < listed.target->steps.size()) {
            startNextStep(index);
            startStages();
        } else if (listed.is_needed_service) {
            failTarget(index, [&] { writeEndedWhileNeeded(log_, listed.shown_name); });
            startStages();
        } else {
            setState(index, State::kSucceeded);
            finishTarget(index);
            startStages();
        }
    }

    // Takes how the ready check of a Service ended. The Service may be ready now.
    void handleCheckEnded(std::size_t index, const StepResult &result) {
        TargetProgress &service = targets_[index];
        const bool ready = service.ready_check->checkEnded(result, ReadyCheck::Clock::now());

        // Also kills what the check left in the background.
        discardCheck(service);
        if (!ready) return;

        setState(index, State::kReady);
        startStages();
    }

    void handle(const ProcessGroup::Killed &killed) {
        TargetProgress &target = targets_[steps_.at(killed.id).target];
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

    // Starts the ready checks that are due, and fails the Services that aren't ready in time.
    void handle(const ProcessGroup::TimedOut & /*timed_out*/) {
        const ReadyCheck::Clock::time_point now = ReadyCheck::Clock::now();
        for (std::size_t index = 0; index < targets_.size() && !cause_; ++index) {
            const TargetProgress &service = targets_[index];
            if (!service.ready_check) continue;

            const ReadyCheck::Action action = service.ready_check->dueAt(now);
            if (action == ReadyCheck::Action::kStartCheck) {
                startCheck(index);
            } else if (action == ReadyCheck::Action::kGiveUp) {
                const StageTarget &listed = *service.target;
                const LastCheck last = service.ready_check->lastCheck();
                failTarget(index, [&] {
                    writeNotReady(log_, listed.shown_name, listed.target->ready_timeout);
                    writeLastCheck(log_, listed.shown_name, name_width_, last);
                });
            }
        }

        startStages();
    }

    // When a ready check may have to start or a time limit passes, or empty when none is
    // awaited. Gives the same moment until something is done about it.
    std::optional<ReadyCheck::Clock::time_point> nextCheckMoment() const {
        std::optional<ReadyCheck::Clock::time_point> next;
        for (const TargetProgress &target : targets_) {
            if (target.ready_check && (!next || target.ready_check->nextMoment() < *next)) {
                next = target.ready_check->nextMoment();
            }
        }

        return next;
    }

    // Starts the stages whose turn has come, in order, while a Job is free. Ends the run
    // when nothing is left to do after that. Does nothing once the run stops.
    void startStages() {
        // Looks from the start again each time: what fails to start can end the need for a
        // Service that held up an earlier stage.
        while (!cause_ && running_stages_ < options_.jobs) {
            const auto next = std::find_if(stages_.begin(), stages_.end(), [this](const StageProgress &stage) { return canStart(stage); });
            if (next == stages_.end()) break;

            startStage(*next);
        }
        if (cause_ || !isDone()) return;

        stop(targetsIn(State::kFailed).empty() ? Cause::kSucceeded : Cause::kNothingLeft, StopRequest::kEnd);
    }

    bool isOrdinary(std::size_t index) const { return !targets_[index].target->is_needed_service; }

    // Whether the turn of a stage has come, apart from a free Job.
    bool canStart(const StageProgress &stage) const {
        if (stage.begun || stage.skipped) return false;

        const bool is_met = std::all_of(stage.waits_for.begin(), stage.waits_for.end(), [this](std::size_t index) {
            const TargetProgress &target = targets_[index];
            return target.state == State::kSucceeded || target.state == State::kReady || (!isOrdinary(index) && !target.needed);
        });

        return is_met && (stage.first_target == stage.end_target || anyTarget(stage, [this](std::size_t index) { return mayStart(index); }));
    }

    // Whether a Target of a stage that starts takes part: not a Service that nothing needs
    // any more.
    bool mayStart(std::size_t index) const { return isOrdinary(index) || targets_[index].needed; }

    template <typename Predicate>
    static bool anyTarget(const StageProgress &stage, const Predicate &matches) {
        for (std::size_t index = stage.first_target; index < stage.end_target; ++index) {
            if (matches(index)) return true;
        }

        return false;
    }

    // Whether an ordinary Target still has to end, when its stage isn't skipped.
    bool isUnfinished(std::size_t index) const {
        return isOrdinary(index) && (targets_[index].state == State::kWaiting || targets_[index].state == State::kBegun);
    }

    // Whether every ordinary Target has ended or is skipped, and every stage without Targets
    // had its turn or is skipped. Only Services and leftovers can run then.
    bool isDone() const {
        return std::all_of(stages_.begin(), stages_.end(), [this](const StageProgress &stage) {
            if (stage.skipped) return true;
            if (stage.first_target == stage.end_target) return stage.begun;

            return !anyTarget(stage, [this](std::size_t index) { return isUnfinished(index); });
        });
    }

    // Finds out which Targets of a stage have to run and starts those, or the ones before
    // the one that stops the run. The stage takes a Job only when there are any.
    void startStage(StageProgress &stage) {
        stage.begun = true;

        for (std::size_t index = stage.first_target; index < stage.end_target; ++index) {
            if (!mayStart(index)) continue;

            TargetProgress &target = targets_[index];
            if (check_.begin(*target.target->target) == TargetTurn::kRun) {
                target.state = State::kBegun;
                target.finish_due = true;
            } else {
                target.state = State::kSucceeded;
            }

            // The check writes lines of its own.
            flush();
            if (cause_) return;
        }

        if (anyTarget(stage, [this](std::size_t index) { return targets_[index].state == State::kBegun; })) {
            stage.has_job = true;
            ++running_stages_;
        }
        updateNeeds();

        for (std::size_t index = stage.first_target; index < stage.end_target && !cause_; ++index) {
            if (targets_[index].state != State::kBegun) continue;

            if (mayStart(index)) {
                startNextStep(index);
            } else {
                // One before it in this stage couldn't start, which ended the need for it.
                endUnneededService(index);
            }
        }
    }

    // Starts the next Step of a Target, which must have one, and with the last one of a
    // Service its first ready check. The Target fails when that can't be done, and the run
    // stops when the echo can't be written.
    void startNextStep(std::size_t index) {
        TargetProgress &target = targets_[index];
        const StageTarget &listed = *target.target;
        const std::string step = stepText(listed, target.steps_started++, shell_.kind);

        writeEcho(log_, listed.shown_name, step);
        flush();
        if (cause_) return;

        try {
            const ProcessGroup::StepId id = group_.start(shell_, step, listed.root / listed.target->cwd, listed.target->env);
            steps_.emplace(id, StepOutput{index, PrefixedOutput(listed.shown_name, name_width_, out_), PrefixedOutput(listed.shown_name, name_width_, log_)});
        } catch (const StepStartError &error) {
            failTarget(index, [&] { writeStartFailure(log_, listed.shown_name, target.steps_started, error); });
            return;
        }

        target.step_runs = true;
        if (listed.is_needed_service && target.steps_started == listed.target->steps.size()) {
            target.ready_check.emplace(ReadyCheck::Clock::now(), listed.target->ready_timeout);
            startCheck(index);
        }
    }

    // Starts a ready check of a Service, which has a ready_check and no check that runs. The
    // Service fails when that can't be done.
    void startCheck(std::size_t index) {
        TargetProgress &service = targets_[index];
        const StageTarget &listed = *service.target;

        try {
            const ProcessGroup::StepId id = group_.start(shell_, listed.target->ready, listed.root / listed.target->cwd, listed.target->env);
            checks_.emplace(id, index);
            service.check_step = id;
            service.ready_check->checkStarted();
        } catch (const StepStartError &error) {
            failTarget(index, [&] { writeCheckStartFailure(log_, listed.shown_name, error); });
        }
    }

    // Kills the ready check of a Service that runs, if any, with all that it started.
    void discardCheck(TargetProgress &service) {
        if (!service.check_step) return;

        group_.discard(*service.check_step);
        checks_.erase(*service.check_step);
        service.check_step.reset();
    }

    // Notes that a Target failed, writes its failure line with write_line, and tells the
    // check. Stops the run, unless it keeps going. When a Step of the Target still runs, the
    // check is told only once that has ended.
    template <typename WriteLine>
    void failTarget(std::size_t index, const WriteLine &write_line) {
        setState(index, State::kFailed);
        if (options_.keep_going) {
            write_line();
            flush();
        } else {
            stop(Cause::kFailed, StopRequest::kEnd);
            write_line();
            writeUnfinished();
        }

        if (!targets_[index].step_runs) {
            finishTarget(index);
        }
    }

    // Notes that nothing runs any more of a Service that failed before or that isn't needed
    // any more. That changes nothing else.
    void endUnneededService(std::size_t index) {
        if (targets_[index].state != State::kFailed) {
            setState(index, State::kEnded);
        }
        finishTarget(index);
    }

    // Changes how far a Target is, with all that follows from it for the others.
    void setState(std::size_t index, State state) {
        targets_[index].state = state;
        updateNeeds();
    }

    // Works out again which stages are skipped and which Services are needed. Ends the ready
    // checks that have no use any more, and frees the Jobs of stages that don't need theirs.
    void updateNeeds() {
        // What a stage waits for is in earlier stages.
        for (StageProgress &stage : stages_) {
            stage.skipped = !stage.begun && std::any_of(stage.waits_for.begin(), stage.waits_for.end(), [this](std::size_t index) {
                return targets_[index].state == State::kFailed || stages_[targets_[index].stage].skipped;
            });
        }

        // What needs a Service is in later stages, so whether it is needed is known when its
        // own stage is looked at.
        for (TargetProgress &target : targets_) {
            target.needed = false;
        }
        for (auto stage = stages_.rbegin(); stage != stages_.rend(); ++stage) {
            if (stage->skipped) continue;

            bool is_over = stage->first_target != stage->end_target || stage->begun;
            for (std::size_t index = stage->first_target; index < stage->end_target; ++index) {
                if (!isUnfinished(index) && !targets_[index].needed) continue;

                is_over = false;
                markNeeded(targets_[index].needs);
            }
            if (!is_over) {
                markNeeded(stage->needs);
            }
        }

        for (TargetProgress &target : targets_) {
            if (target.ready_check && (target.state != State::kBegun || !target.needed)) {
                discardCheck(target);
                target.ready_check.reset();
            }
        }
        for (StageProgress &stage : stages_) {
            if (stage.has_job && !anyTarget(stage, [this](std::size_t index) { return targets_[index].state == State::kBegun && mayStart(index); })) {
                stage.has_job = false;
                --running_stages_;
            }
        }
    }

    void markNeeded(const std::vector<std::size_t> &services) {
        for (const std::size_t service : services) {
            targets_[service].needed = true;
        }
    }

    // Tells the check how a Target ended. One that is still unfinished was stopped.
    void finishTarget(std::size_t index) {
        TargetProgress &target = targets_[index];
        target.finish_due = false;
        check_.finish(*target.target->target, target.state == State::kSucceeded);
        flush();
    }

    // Tells the check about every Target that the stop ended, or kept from starting.
    void finishStoppedTargets() {
        for (std::size_t index = 0; index < targets_.size(); ++index) {
            if (targets_[index].finish_due) {
                finishTarget(index);
            }
        }
    }

    // Asks everything to stop, except the ready checks, which are killed first.
    void stop(Cause cause, StopRequest request) {
        cause_ = cause;
        for (TargetProgress &target : targets_) {
            discardCheck(target);
            target.ready_check.reset();
        }
        group_.askToStop(request);
    }

    // Writes which Targets are stopped because another one failed: all that
    // began and haven't ended.
    void writeUnfinished() {
        std::vector<std::string> names;
        for (const TargetProgress &target : targets_) {
            if (target.state == State::kBegun || target.state == State::kReady) {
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
            // Every ordinary Target had ended, but not everything that was written was shown.
            cause_ = Cause::kFailed;
        }
    }

    // Whether the run stops because every ordinary Target that could run has ended. Only
    // Services and what Steps left in the background can still run then.
    bool onlyLeftoversStopped() const {
        return cause_ == Cause::kSucceeded || cause_ == Cause::kNothingLeft;
    }

    // The Targets in state, in the order of the stages and their targets.
    std::vector<const Target *> targetsIn(State state) const {
        std::vector<const Target *> found;
        for (const TargetProgress &target : targets_) {
            if (target.state == state) {
                found.push_back(target.target->target);
            }
        }

        return found;
    }

    // The indexes of the stages without Targets whose turn never came.
    std::vector<std::size_t> skippedEmptyStages() const {
        std::vector<std::size_t> found;
        for (std::size_t index = 0; index < stages_.size(); ++index) {
            const StageProgress &stage = stages_[index];
            if (stage.first_target == stage.end_target && !stage.begun) {
                found.push_back(index);
            }
        }

        return found;
    }

    ParallelResult result() const {
        if (cause_ == Cause::kSucceeded) return {kExitOk, {}, interrupted_while_stopping_};
        if (cause_ == Cause::kNothingLeft) return {kExitTargetFailed, targetsIn(State::kFailed), interrupted_while_stopping_, targetsIn(State::kWaiting), skippedEmptyStages()};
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

    // By StepId, which Steps and ready checks share. Those of the checks that run have the
    // index of their Service.
    std::map<ProcessGroup::StepId, StepOutput> steps_;
    std::map<ProcessGroup::StepId, std::size_t> checks_;

    std::optional<Cause> cause_;  // empty until the run stops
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
