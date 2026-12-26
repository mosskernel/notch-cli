#include "notch/target_selection.h"

#include <algorithm>
#include <span>
#include <string>
#include <string_view>

#include "notch/project.h"
#include "notch/qualified_name.h"

namespace notch {

// Stub: counts every name as plain.
Selection selectTargets(std::span<const std::string_view> names, std::string_view current, std::span<const Project> projects) {
    const Project *project = projectNamed(projects, current);
    Selection selection;
    for (const std::string_view name : names) {
        const std::string target(name);
        if (project != nullptr && project->targets.contains(target)) {
            selection.targets.push_back(QualifiedName{project->name, target});
            continue;
        }

        const std::string problem = "unknown target '" + target + "'";
        if (std::ranges::find(selection.problems, problem) == selection.problems.end()) {
            selection.problems.push_back(problem);
        }
    }

    return selection;
}

// Stub: selects nothing.
Selection selectFromAll(std::span<const std::string_view>, std::span<const Project>) {
    return {};
}

}  // namespace notch
