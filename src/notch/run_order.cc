#include <optional>
#include <set>
#include <span>
#include <vector>

#include "notch/project.h"
#include "notch/qualified_name.h"
#include "notch/runner.h"

namespace notch {
namespace {

// Appends name's Dependencies, depth-first in depends_on order, then name
// itself, skipping every Target already in visited. name is in project, and so
// are its Dependencies. The loader has rejected cycles and unknown
// Dependencies, so the recursion ends.
void visit(const Project &project, const QualifiedName &name, std::set<QualifiedName> &visited,
           std::vector<QualifiedName> &order) {
    if (!visited.insert(name).second) return;

    for (const Dependency &dependency : project.targets.at(name.target).depends_on) {
        visit(project, QualifiedName{name.project, dependency.target}, visited, order);
    }

    order.push_back(name);
}

}  // namespace

// Stub: finds none.
std::optional<OutsideDependency> findOutsideDependency(std::span<const Project>, std::span<const QualifiedName>) {
    return std::nullopt;
}

std::vector<QualifiedName> runOrder(std::span<const Project> projects, std::span<const QualifiedName> targets) {
    std::set<QualifiedName> visited;
    std::vector<QualifiedName> order;
    for (const QualifiedName &name : targets) {
        visit(*projectNamed(projects, name.project), name, visited, order);
    }

    return order;
}

}  // namespace notch
