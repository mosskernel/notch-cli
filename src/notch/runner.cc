#include "notch/runner.h"

#include <algorithm>
#include <cstddef>
#include <ostream>
#include <span>
#include <string>
#include <vector>

#include "notch/cli.h"
#include "notch/parallel_run.h"
#include "notch/process.h"
#include "notch/project.h"
#include "notch/qualified_name.h"
#include "notch/step_report.h"
#include "notch/target_arguments.h"

namespace notch {
namespace {

// Runs every Step of target in order, the last one with args, stopping at the
// first that does not exit 0 and writing its failure line to log. Every line
// calls the Target shown_name. Returns kExitOk, kExitTargetFailed or
// kExitInterrupted.
int runTarget(const Project &project, const Target &target, const std::string &shown_name,
              std::span<const std::string> args, const Shell &shell, std::ostream &log) {
    for (std::size_t index = 0; index < target.steps.size(); ++index) {
        const std::size_t number = index + 1;
        const bool is_last = number == target.steps.size();
        const std::string step = is_last ? appendArguments(shell.kind, target.steps[index], args) : target.steps[index];

        writeEcho(log, shown_name, step);

        StepResult result{StepResult::End::kExited, 0};
        try {
            result = runStep(shell, step, project.root / target.cwd, target.env);
        } catch (const StepStartError &error) {
            writeStartFailure(log, shown_name, number, error);
            return kExitTargetFailed;
        }

        if (result.end == StepResult::End::kInterrupted) {
            writeInterrupted(log);
            return kExitInterrupted;
        }
        if (result.end != StepResult::End::kExited || result.code != 0) {
            writeFailure(log, shown_name, number, result);
            return kExitTargetFailed;
        }
    }

    return kExitOk;
}

// How a run that names its Targets in style calls the Target name.
std::string shownName(const QualifiedName &name, NameStyle style) {
    return style == NameStyle::kQualified ? formatQualifiedName(name) : name.target;
}

// Runs the Targets listed in stage, the stage of a Parallel Target, at the same
// time. Returns the exit code of runParallel.
int runListed(std::span<const Project> projects, const RunStage &stage, NameStyle style, const Shell &shell,
              std::ostream &out, std::ostream &log) {
    const Target &parallel_target = projectNamed(projects, stage.target.project)->targets.at(stage.target.target);

    std::size_t name_width = 0;
    for (const TargetReference &entry : parallel_target.parallel) {
        const std::string &project = entry.project.empty() ? stage.target.project : entry.project;
        name_width = std::max(name_width, shownName({project, entry.target}, style).size());
    }

    ParallelStage parallel_stage;
    for (const QualifiedName &name : stage.listed) {
        const Project &project = *projectNamed(projects, name.project);
        parallel_stage.targets.push_back({shownName(name, style), &project.targets.at(name.target), project.root});
    }

    return runParallel({&parallel_stage, 1}, name_width, ParallelOptions{}, shell, out, log).exit_code;
}

}  // namespace

// Stub: ignores the options.
int runTargets(std::span<const Project> projects, std::span<const QualifiedName> targets,
               std::span<const std::string> args, const RunOptions & /*options*/, NameStyle style,
               const Shell &shell, std::ostream &out, std::ostream &log) {
    for (const RunStage &stage : runOrder(projects, targets)) {
        const QualifiedName &name = stage.target;
        const Project &project = *projectNamed(projects, name.project);
        const Target &target = project.targets.at(name.target);
        if (!target.parallel.empty()) {
            // Empty when the whole list already ran.
            if (stage.listed.empty()) continue;

            const int code = runListed(projects, stage, style, shell, out, log);
            if (code != kExitOk) return code;

            continue;
        }

        const bool gets_args = !args.empty() && name == targets.front();
        const std::span<const std::string> target_args = gets_args ? args : std::span<const std::string>{};

        const int code = runTarget(project, target, shownName(name, style), target_args, shell, log);
        if (code != kExitOk) return code;
    }

    return kExitOk;
}

}  // namespace notch
