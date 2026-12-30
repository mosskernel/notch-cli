#include "notch/shared_inputs.h"

#include <algorithm>
#include <span>
#include <string>
#include <string_view>

#include "notch/project.h"

namespace notch {
namespace {

// Adds what inputs reaches to reached, until a name is missing.
void follow(std::span<const Project> projects, std::span<const PathEntry> inputs, ReachedInputs &reached) {
    for (const PathEntry &input : inputs) {
        const std::string_view name = namedProject(input);
        if (name.empty()) continue;

        const Project *project = projectNamed(projects, name);
        if (project == nullptr) {
            reached.missing = std::string(name);
            return;
        }
        if (std::ranges::find(reached.projects, project) != reached.projects.end()) continue;

        reached.projects.push_back(project);
        follow(projects, project->inputs, reached);
        if (reached.missing) return;
    }
}

}  // namespace

ReachedInputs reachedInputs(std::span<const Project> projects, std::span<const PathEntry> inputs) {
    ReachedInputs reached;
    follow(projects, inputs, reached);

    return reached;
}

}  // namespace notch
