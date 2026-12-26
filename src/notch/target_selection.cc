#include "notch/target_selection.h"

#include <algorithm>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "notch/project.h"
#include "notch/qualified_name.h"

namespace notch {
namespace {

// Adds problem to selection, unless it already has it.
void addProblem(Selection &selection, const std::string &problem) {
    if (std::ranges::find(selection.problems, problem) != selection.problems.end()) return;

    selection.problems.push_back(problem);
}

}  // namespace

Selection selectTargets(std::span<const std::string_view> names, std::string_view current, std::span<const Project> projects) {
    Selection selection;
    for (const std::string_view name : names) {
        const bool is_qualified = name.find('/') != std::string_view::npos;
        const std::optional<QualifiedName> target = is_qualified ? parseQualifiedName(name) : QualifiedName{std::string(current), std::string(name)};
        const Project *project = target ? projectNamed(projects, target->project) : nullptr;

        if (project != nullptr && project->targets.contains(target->target)) {
            selection.targets.push_back(*target);
        } else if (is_qualified && target && project == nullptr) {
            addProblem(selection, "unknown project '" + target->project + "'");
        } else {
            addProblem(selection, "unknown target '" + std::string(name) + "'");
        }
    }

    return selection;
}

Selection selectFromAll(std::span<const std::string_view> names, std::span<const Project> projects) {
    Selection selection;
    for (const std::string_view name : names) {
        const std::string target(name);
        bool found = false;
        for (const Project &project : projects) {
            if (!project.targets.contains(target)) continue;

            selection.targets.push_back(QualifiedName{project.name, target});
            found = true;
        }

        if (!found) {
            addProblem(selection, "no project in the workspace has target '" + target + "'");
        }
    }

    return selection;
}

ProjectSelection selectProjects(std::span<const std::string_view> /*names*/, std::span<const Project> /*projects*/) {
    return {};
}

}  // namespace notch
