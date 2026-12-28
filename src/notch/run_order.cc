#include <cassert>
#include <optional>
#include <set>
#include <span>
#include <vector>

#include "notch/project.h"
#include "notch/qualified_name.h"
#include "notch/runner.h"

namespace notch {
namespace {

// Appends a stage for each of name's Dependencies, depth-first in depends_on
// order, then one for name itself, skipping every Target already in visited.
// Stops at the first Dependency whose Project isn't in projects and returns it,
// leaving order incomplete. The loaders have rejected cycles and unknown
// Targets, so the recursion ends.
std::optional<OutsideDependency> visit(std::span<const Project> projects, const QualifiedName &name,
                                       std::set<QualifiedName> &visited, std::vector<RunStage> &order) {
    if (!visited.insert(name).second) return std::nullopt;

    const Project &project = *projectNamed(projects, name.project);
    for (const TargetReference &entry : project.targets.at(name.target).depends_on) {
        const QualifiedName dependency{entry.project.empty() ? name.project : entry.project, entry.target};
        if (projectNamed(projects, dependency.project) == nullptr) return OutsideDependency{name, dependency, EntryKind::kDependsOn};

        const std::optional<OutsideDependency> outside = visit(projects, dependency, visited, order);
        if (outside) return outside;
    }

    order.push_back(RunStage{name, {}});
    return std::nullopt;
}

}  // namespace

std::optional<OutsideDependency> findOutsideDependency(std::span<const Project> projects, std::span<const QualifiedName> targets) {
    std::set<QualifiedName> visited;
    std::vector<RunStage> order;
    for (const QualifiedName &name : targets) {
        const std::optional<OutsideDependency> outside = visit(projects, name, visited, order);
        if (outside) return outside;
    }

    return std::nullopt;
}

std::vector<RunStage> runOrder(std::span<const Project> projects, std::span<const QualifiedName> targets) {
    std::set<QualifiedName> visited;
    std::vector<RunStage> order;
    for (const QualifiedName &name : targets) {
        [[maybe_unused]] const std::optional<OutsideDependency> outside = visit(projects, name, visited, order);
        assert(!outside && "runOrder needs every Project it reaches");
    }

    return order;
}

}  // namespace notch
