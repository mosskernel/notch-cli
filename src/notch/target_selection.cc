#include "notch/target_selection.h"

#include <algorithm>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "notch/project.h"
#include "notch/qualified_name.h"

namespace notch {
namespace {

// Adds problem to problems, unless it is already there.
void addProblem(std::vector<std::string> &problems, const std::string &problem) {
    if (std::ranges::find(problems, problem) != problems.end()) return;

    problems.push_back(problem);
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
            addProblem(selection.problems, "unknown project '" + target->project + "'");
        } else {
            addProblem(selection.problems, "unknown target '" + std::string(name) + "'");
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
            addProblem(selection.problems, "no project in the workspace has target '" + target + "'");
        }
    }

    return selection;
}

std::string privateProjectProblem(const Project &project) {
    return "project '" + project.name + "' is private and has no version";
}

ProjectSelection selectProjects(std::span<const std::string_view> names, std::span<const Project> projects) {
    ProjectSelection selection;
    for (const Project &project : projects) {
        if (project.isPrivate()) continue;
        if (!names.empty() && std::ranges::find(names, project.name) == names.end()) continue;

        selection.projects.push_back(&project);
    }

    for (const std::string_view name : names) {
        const Project *project = projectNamed(projects, name);

        if (project == nullptr) {
            addProblem(selection.problems, "unknown project '" + std::string(name) + "'");
        } else if (project->isPrivate()) {
            addProblem(selection.problems, privateProjectProblem(*project));
        }
    }

    return selection;
}

}  // namespace notch
