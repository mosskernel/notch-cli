// notch/runner.h is this file's own header. clang-format would move it
// into the project group, since its name differs from this file's.
// clang-format off
#include "notch/runner.h"
// clang-format on

#include <cassert>
#include <optional>
#include <set>
#include <span>
#include <utility>
#include <vector>

#include "notch/project.h"
#include "notch/qualified_name.h"

namespace notch {
namespace {

// The walk behind both functions, from one named Target to the next. The loaders
// have rejected cycles and unknown Targets, so the recursion ends. Each method
// stops at the first entry whose Project isn't in projects and returns it, which
// leaves the order incomplete.
class RunOrderWalk {
public:
    explicit RunOrderWalk(std::span<const Project> projects)
        : projects_(projects) {}

    // Appends the stages that name leads to, depth-first, and then its own.
    // Does nothing when name already has a place in the order.
    std::optional<OutsideDependency> visit(const QualifiedName &name) {
        if (!visited_.insert(name).second) return std::nullopt;

        std::optional<OutsideDependency> outside = visitDependencies(name);
        if (outside) return outside;

        const std::vector<TargetReference> &parallel = targetNamed(name).parallel;
        for (const TargetReference &entry : parallel) {
            const QualifiedName listed = resolve(entry, name);
            if (!isKnown(listed)) return OutsideDependency{name, listed, EntryKind::kParallel};
            if (visited_.contains(listed)) continue;

            outside = visitDependencies(listed);
            if (outside) return outside;
        }

        RunStage stage{name, {}};
        for (const TargetReference &entry : parallel) {
            const QualifiedName listed = resolve(entry, name);
            if (visited_.insert(listed).second) {
                stage.listed.push_back(listed);
            }
        }

        order_.push_back(std::move(stage));
        return std::nullopt;
    }

    const std::vector<RunStage> &order() const { return order_; }

private:
    // Visits each entry of name's depends_on, but not name itself.
    std::optional<OutsideDependency> visitDependencies(const QualifiedName &name) {
        for (const TargetReference &entry : targetNamed(name).depends_on) {
            const QualifiedName dependency = resolve(entry, name);
            if (!isKnown(dependency)) return OutsideDependency{name, dependency, EntryKind::kDependsOn};

            const std::optional<OutsideDependency> outside = visit(dependency);
            if (outside) return outside;
        }

        return std::nullopt;
    }

    // What entry, in a list of the Target called owner, names.
    static QualifiedName resolve(const TargetReference &entry, const QualifiedName &owner) {
        return QualifiedName{entry.project.empty() ? owner.project : entry.project, entry.target};
    }

    bool isKnown(const QualifiedName &name) const { return projectNamed(projects_, name.project) != nullptr; }

    const Target &targetNamed(const QualifiedName &name) const {
        return projectNamed(projects_, name.project)->targets.at(name.target);
    }

    std::span<const Project> projects_;
    std::set<QualifiedName> visited_;  // every Target with a place in the order, or about to get one
    std::vector<RunStage> order_;
};

}  // namespace

std::optional<OutsideDependency> findOutsideDependency(std::span<const Project> projects, std::span<const QualifiedName> targets) {
    RunOrderWalk walk(projects);
    for (const QualifiedName &name : targets) {
        const std::optional<OutsideDependency> outside = walk.visit(name);
        if (outside) return outside;
    }

    return std::nullopt;
}

std::vector<RunStage> runOrder(std::span<const Project> projects, std::span<const QualifiedName> targets) {
    RunOrderWalk walk(projects);
    for (const QualifiedName &name : targets) {
        [[maybe_unused]] const std::optional<OutsideDependency> outside = walk.visit(name);
        assert(!outside && "runOrder needs every Project it reaches");
    }

    return walk.order();
}

}  // namespace notch
