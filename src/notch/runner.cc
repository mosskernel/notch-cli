#include "notch/runner.h"

#include <algorithm>
#include <cstddef>
#include <ostream>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "notch/cli.h"
#include "notch/parallel_run.h"
#include "notch/process.h"
#include "notch/project.h"
#include "notch/qualified_name.h"
#include "notch/step_report.h"
#include "notch/target_arguments.h"
#include "notch/target_check.h"
#include "notch/up_to_date_check.h"

namespace notch {
namespace {

// A stage of the Run order, with everything that running it needs.
struct StageToRun {
    std::string shown_name;  // of the stage's own Target
    bool is_parallel;        // whether that is a Parallel Target
    std::size_t name_width;  // the longest shown name in the whole parallel list, or of the Target with Steps

    // What to start: the Target with Steps, or those a Parallel Target still has to run.
    // Its targets are empty when there are none of those.
    ParallelStage work;
};

// The Services among the own Dependencies of the Target called name. services are those
// that the run needs.
std::vector<const Target *> servicesNeededBy(std::span<const Project> projects, const QualifiedName &name, const std::set<QualifiedName> &services) {
    std::vector<const Target *> needed;
    for (const QualifiedName &dependency : ownDependencies(projects, name)) {
        if (services.contains(dependency)) {
            needed.push_back(&projectNamed(projects, dependency.project)->targets.at(dependency.target));
        }
    }

    return needed;
}

// Looks up everything that running stage needs. args are for the Target with Steps
// that is the stage's own. services are those that the run needs.
StageToRun stageToRun(std::span<const Project> projects, const RunStage &stage, std::span<const std::string> args,
                      const std::set<QualifiedName> &services, NameStyle style) {
    const auto stage_target = [&](const QualifiedName &name) {
        const Project &project = *projectNamed(projects, name.project);
        return StageTarget{shownName(name, style), &project.targets.at(name.target), project.root, {}, servicesNeededBy(projects, name, services), services.contains(name)};
    };

    StageTarget own = stage_target(stage.target);
    const std::vector<TargetReference> &parallel = own.target->parallel;
    StageToRun to_run{own.shown_name, !parallel.empty(), 0, {}};

    if (to_run.is_parallel) {
        to_run.work.needs = own.needs;
        for (const TargetReference &entry : parallel) {
            const std::string &project = entry.project.empty() ? stage.target.project : entry.project;
            to_run.name_width = std::max(to_run.name_width, shownName({project, entry.target}, style).size());
        }
        for (const QualifiedName &name : stage.listed) {
            to_run.work.targets.push_back(stage_target(name));
        }
    } else {
        own.args = args;
        to_run.name_width = own.shown_name.size();
        to_run.work.targets.push_back(own);
    }

    for (const QualifiedName &name : stage.waits_for) {
        to_run.work.waits_for.push_back(stage_target(name).target);
    }

    return to_run;
}

// Adds what the UpToDateCheck of the run needs about each Target with Steps in stage to
// checked. args are as for stageToRun.
void addCheckedTargets(std::span<const Project> projects, const RunStage &stage, std::span<const std::string> args, NameStyle style,
                       std::vector<CheckedTarget> &checked) {
    const auto add = [&](const QualifiedName &name, std::span<const std::string> target_args) {
        const Project &project = *projectNamed(projects, name.project);
        checked.push_back({name, shownName(name, style), &project, &project.targets.at(name.target), target_args, ownDependencies(projects, name)});
    };

    for (const QualifiedName &name : stage.listed) {
        add(name, {});
    }
    if (projectNamed(projects, stage.target.project)->targets.at(stage.target.target).parallel.empty()) {
        add(stage.target, args);
    }
}

// How the Steps of a Target ended.
struct StepsResult {
    int exit_code;            // kExitOk, kExitTargetFailed or kExitInterrupted
    bool disturbed = false;   // notch got a Ctrl-C or SIGQUIT while one ran, also when that one exited 0
    bool ends_notch = false;  // the SIGQUIT has to end notch now; exit_code means nothing then
};

// Runs every Step of target in order, connected to notch's own streams and the last one
// with its args, stopping at the first that does not exit 0 and writing its failure line
// to log. With keep_going, a Ctrl-C that notch gets meanwhile counts as an interrupt,
// however the Step ends, and a SIGQUIT asks the caller to end notch.
StepsResult runSteps(const StageTarget &target, bool keep_going, const Shell &shell, std::ostream &log) {
    const std::vector<std::string> &steps = target.target->steps;
    bool disturbed = false;
    for (std::size_t index = 0; index < steps.size(); ++index) {
        const std::size_t number = index + 1;
        const bool is_last = number == steps.size();
        const std::string step = is_last ? appendArguments(shell.kind, steps[index], target.args) : steps[index];

        writeEcho(log, target.shown_name, step);

        StepResult result{StepResult::End::kExited, 0};
        try {
            result = runStep(shell, step, target.root / target.target->cwd, target.target->env);
        } catch (const StepStartError &error) {
            writeStartFailure(log, target.shown_name, number, error);
            return {kExitTargetFailed, disturbed};
        }

        disturbed = disturbed || result.notch_interrupted || result.notch_quit;
        if (keep_going && result.notch_quit) return {kExitTargetFailed, disturbed, true};

        if (result.end == StepResult::End::kInterrupted || (keep_going && result.notch_interrupted)) {
            writeInterrupted(log);
            return {kExitInterrupted, disturbed};
        }
        if (result.end != StepResult::End::kExited || result.code != 0) {
            writeFailure(log, target.shown_name, number, result);
            return {kExitTargetFailed, disturbed};
        }
    }

    return {kExitOk, disturbed};
}

// Runs target as runSteps does, unless check says that it is up to date. Ends notch when
// the Steps ask for that, once check knows how target ended. Returns the exit code.
int runTarget(const StageTarget &target, bool keep_going, TargetCheck &check, const Shell &shell, std::ostream &out, std::ostream &log) {
    if (check.begin(*target.target) == TargetTurn::kUpToDate) return kExitOk;

    const StepsResult result = runSteps(target, keep_going, shell, log);
    check.finish(*target.target, result.exit_code == kExitOk && !result.disturbed);

    if (result.ends_notch) {
        out.flush();
        log.flush();
        endNotchByQuit();
    }

    return result.exit_code;
}

// Runs one stage by itself, for a run without Jobs that needs no Service. stage has
// something to run. Returns what runParallel does, also for a Target with Steps.
ParallelResult runAlone(const StageToRun &stage, bool keep_going, TargetCheck &check, const Shell &shell, std::ostream &out, std::ostream &log) {
    if (stage.is_parallel) {
        // What it waits for ran before this call.
        const ParallelStage work{stage.work.targets, {}};
        return runParallel({&work, 1}, stage.name_width, ParallelOptions{.keep_going = keep_going}, check, shell, out, log);
    }

    const StageTarget &target = stage.work.targets.front();
    ParallelResult result{runTarget(target, keep_going, check, shell, out, log), {}};
    if (keep_going && result.exit_code == kExitTargetFailed) {
        result.failed.push_back(target.target);
    }

    return result;
}

// Runs all stages with jobs Jobs. Returns what runParallel does.
ParallelResult runWithJobs(std::span<const StageToRun> stages, std::size_t jobs, bool keep_going, TargetCheck &check,
                           const Shell &shell, std::ostream &out, std::ostream &log) {
    std::size_t name_width = 0;
    std::vector<ParallelStage> work;
    for (const StageToRun &stage : stages) {
        if (stage.work.targets.empty() && stage.work.needs.empty()) continue;

        for (const StageTarget &target : stage.work.targets) {
            name_width = std::max(name_width, target.shown_name.size());
        }
        work.push_back(stage.work);
    }
    if (work.empty()) return {kExitOk, {}};

    return runParallel(work, name_width, ParallelOptions{.jobs = jobs, .keep_going = keep_going}, check, shell, out, log);
}

// Which Targets of a run failed, and which stages that skips.
class FailureRecord {
public:
    // Notes that Targets of stage failed: those of its targets that are in failed.
    void addFailures(const StageToRun &stage, std::span<const Target *const> failed) {
        for (const StageTarget &target : stage.work.targets) {
            if (std::ranges::find(failed, target.target) == failed.end()) continue;

            failed_names_.push_back(target.shown_name);
            unsuccessful_.insert(target.target);
        }
    }

    // Whether stage can't run, since something it waits for failed or was skipped. Notes it
    // as skipped then. Call it for every stage in Run order, after addFailures for all
    // earlier ones.
    bool skips(const StageToRun &stage) {
        const bool skipped = std::ranges::any_of(stage.work.waits_for, [this](const Target *target) { return unsuccessful_.contains(target); });
        if (skipped) {
            addSkipped(stage);
        }

        return skipped;
    }

    // Like skips, after a run of all stages together in which the Targets in never_began
    // didn't begin. They decide it, since what a stage waited for can also have failed after
    // the stage began: a Service. Only a stage without Targets is judged as skips does.
    bool skippedTogether(const StageToRun &stage, std::span<const Target *const> never_began) {
        if (stage.work.targets.empty()) return skips(stage);

        const bool skipped = std::ranges::all_of(stage.work.targets, [&](const StageTarget &target) {
            return std::ranges::find(never_began, target.target) != never_began.end();
        });
        if (skipped) {
            addSkipped(stage);
        }

        return skipped;
    }

    bool hasFailures() const { return !failed_names_.empty(); }

    // Ends a run in which every stage ran or was skipped: writes the summary when a
    // Target failed. Returns the exit code of the run.
    int finish(std::ostream &log) const {
        if (!hasFailures()) return kExitOk;

        writeSummary(log, failed_names_, skipped_names_);
        return kExitTargetFailed;
    }

private:
    void addSkipped(const StageToRun &stage) {
        skipped_names_.push_back(stage.shown_name);
        for (const StageTarget &target : stage.work.targets) {
            unsuccessful_.insert(target.target);
        }
    }

    std::vector<std::string> failed_names_;   // in Run order
    std::vector<std::string> skipped_names_;  // in Run order
    std::set<const Target *> unsuccessful_;   // failed, or in a skipped stage
};

// Ends a run that got a Ctrl-C while what ended Targets left behind was stopped. later
// are the stages after those that ran. Returns the exit code of the run.
int finishInterrupted(FailureRecord record, std::span<const StageToRun> later, std::ostream &log) {
    const bool is_over = std::ranges::all_of(later, [&record](const StageToRun &stage) {
        return record.skips(stage) || stage.work.targets.empty();
    });
    if (is_over && record.hasFailures()) return kExitTargetFailed;

    writeInterrupted(log);
    return kExitInterrupted;
}

// Runs stages at the same time, as runTargets does with Jobs or when it needs a Service.
int runTogether(std::span<const StageToRun> stages, std::size_t jobs, bool keep_going, TargetCheck &check,
                const Shell &shell, std::ostream &out, std::ostream &log) {
    const ParallelResult result = runWithJobs(stages, jobs, keep_going, check, shell, out, log);
    if (result.exit_code != kExitOk && result.failed.empty()) return result.exit_code;

    FailureRecord record;
    for (const StageToRun &stage : stages) {
        if (!record.skippedTogether(stage, result.skipped)) {
            record.addFailures(stage, result.failed);
        }
    }
    if (result.interrupted_while_stopping) return finishInterrupted(record, {}, log);

    return record.finish(log);
}

// Runs stages one after another, as runTargets does without Jobs when it needs no Service.
int runInTurn(std::span<const StageToRun> stages, bool keep_going, TargetCheck &check, const Shell &shell,
              std::ostream &out, std::ostream &log) {
    const auto cannot_write = [&] { return keep_going && (!out || !log); };

    FailureRecord record;
    for (std::size_t index = 0; index < stages.size(); ++index) {
        if (cannot_write()) return kExitTargetFailed;

        const StageToRun &stage = stages[index];
        if (record.skips(stage) || stage.work.targets.empty()) continue;

        const ParallelResult result = runAlone(stage, keep_going, check, shell, out, log);
        if (result.exit_code != kExitOk && result.failed.empty()) return result.exit_code;

        record.addFailures(stage, result.failed);
        if (result.interrupted_while_stopping) return finishInterrupted(record, stages.subspan(index + 1), log);
    }
    if (record.hasFailures() && cannot_write()) return kExitTargetFailed;

    return record.finish(log);
}

}  // namespace

std::string shownName(const QualifiedName &name, NameStyle style) {
    return style == NameStyle::kQualified ? formatQualifiedName(name) : name.target;
}

int runTargets(std::span<const Project> projects, std::span<const QualifiedName> targets,
               std::span<const std::string> args, const RunOptions &options, NameStyle style,
               const Shell &shell, std::ostream &out, std::ostream &log) {
    const std::vector<RunStage> order = runOrder(projects, targets);
    const std::set<QualifiedName> services = neededServices(projects, order);

    std::vector<StageToRun> stages;
    std::vector<CheckedTarget> checked;
    for (const RunStage &stage : order) {
        const bool gets_args = !args.empty() && stage.target == targets.front();
        const std::span<const std::string> stage_args = gets_args ? args : std::span<const std::string>{};
        stages.push_back(stageToRun(projects, stage, stage_args, services, style));
        addCheckedTargets(projects, stage, stage_args, style, checked);
    }

    UpToDateCheck check(std::move(checked), options.force, shell.kind, log);
    if (options.jobs || !services.empty()) {
        return runTogether(stages, options.jobs.value_or(1), options.keep_going, check, shell, out, log);
    }

    return runInTurn(stages, options.keep_going, check, shell, out, log);
}

}  // namespace notch
