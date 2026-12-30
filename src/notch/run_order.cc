// notch/runner.h is this file's own header. clang-format would move it
// into the project group, since its name differs from this file's.
// clang-format off
#include "notch/runner.h"
// clang-format on

#include <algorithm>
#include <cassert>
#include <iterator>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "notch/project.h"
#include "notch/qualified_name.h"
#include "notch/shared_inputs.h"

namespace notch {
namespace {

// What entry, in a list of the Target called owner, names.
QualifiedName resolve(const TargetReference &entry, const QualifiedName &owner) {
    return QualifiedName{entry.project.empty() ? owner.project : entry.project, entry.target};
}

// The Target called name, which must be in projects.
const Target &targetNamed(std::span<const Project> projects, const QualifiedName &name) {
    return projectNamed(projects, name.project)->targets.at(name.target);
}

bool isService(std::span<const Project> projects, const QualifiedName &name) {
    return !targetNamed(projects, name).ready.empty();
}

// Whether a RunOrderWalk stops at inputs that reach a Project it doesn't know.
enum class InputsCheck {
    kSkip,
    kStopAtMissing,
};

// The walk behind both functions, from one named Target to the next. The loaders
// have rejected cycles and unknown Targets, so the recursion ends. Each method
// stops at the first entry whose Project isn't in projects and returns it, which
// leaves the order incomplete. Entries of inputs count only with kStopAtMissing, and
// never change the order. It leaves every waits_for empty.
class RunOrderWalk {
public:
    RunOrderWalk(std::span<const Project> projects, InputsCheck inputs_check)
        : projects_(projects), inputs_check_(inputs_check) {}

    // Appends the stages that name leads to, depth-first, and then its own.
    // Does nothing when name already has a place in the order.
    std::optional<OutsideDependency> visit(const QualifiedName &name) {
        if (!visited_.insert(name).second) return std::nullopt;

        std::optional<OutsideDependency> outside = visitNeeds(name);
        if (outside) return outside;

        const std::vector<TargetReference> &parallel = targetNamed(projects_, name).parallel;
        for (const TargetReference &entry : parallel) {
            const QualifiedName listed = resolve(entry, name);
            if (!isKnown(listed)) return OutsideDependency{name, listed, EntryKind::kParallel};
            if (visited_.contains(listed)) continue;

            outside = visitNeeds(listed);
            if (outside) return outside;
        }

        RunStage stage{name, {}, {}};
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
    // Visits each entry of name's depends_on and then checks its inputs, but doesn't
    // visit name itself.
    std::optional<OutsideDependency> visitNeeds(const QualifiedName &name) {
        for (const TargetReference &entry : targetNamed(projects_, name).depends_on) {
            const QualifiedName dependency = resolve(entry, name);
            if (!isKnown(dependency)) return OutsideDependency{name, dependency, EntryKind::kDependsOn};

            const std::optional<OutsideDependency> outside = visit(dependency);
            if (outside) return outside;
        }

        return checkInputs(name);
    }

    // Finds the first Project that name's inputs reach and that isn't in projects.
    std::optional<OutsideDependency> checkInputs(const QualifiedName &name) const {
        if (inputs_check_ == InputsCheck::kSkip) return std::nullopt;

        const std::optional<std::string> missing = reachedInputs(projects_, targetNamed(projects_, name).inputs).missing;
        if (!missing) return std::nullopt;

        return OutsideDependency{name, QualifiedName{*missing, ""}, EntryKind::kInputs};
    }

    bool isKnown(const QualifiedName &name) const { return projectNamed(projects_, name.project) != nullptr; }

    std::span<const Project> projects_;
    InputsCheck inputs_check_;
    std::set<QualifiedName> visited_;  // every Target with a place in the order, or about to get one
    std::vector<RunStage> order_;
};

// Collects what one stage waits for, or one Target depends on. Every Project it reaches must be in projects.
class WaitsForWalk {
public:
    explicit WaitsForWalk(std::span<const Project> projects)
        : projects_(projects) {}

    // Adds the Targets with Steps that the depends_on of the Target called name
    // stands for, except those already there.
    void addDependencies(const QualifiedName &name) {
        for (const TargetReference &entry : targetNamed(projects_, name).depends_on) {
            add(resolve(entry, name));
        }
    }

    const std::vector<QualifiedName> &found() const { return found_; }

private:
    void add(const QualifiedName &name) {
        // Also for a Parallel Target, so that a chain of them is followed only once.
        if (!seen_.insert(name).second) return;

        const std::vector<TargetReference> &parallel = targetNamed(projects_, name).parallel;
        if (parallel.empty()) {
            found_.push_back(name);
            return;
        }

        addDependencies(name);
        for (const TargetReference &entry : parallel) {
            add(resolve(entry, name));
        }
    }

    std::span<const Project> projects_;
    std::set<QualifiedName> seen_;
    std::vector<QualifiedName> found_;
};

// What the waits_for of stage must hold.
std::vector<QualifiedName> waitsFor(std::span<const Project> projects, const RunStage &stage) {
    WaitsForWalk walk(projects);
    walk.addDependencies(stage.target);
    for (const QualifiedName &listed : stage.listed) {
        walk.addDependencies(listed);
    }

    return walk.found();
}

}  // namespace

std::optional<OutsideDependency> findOutsideDependency(std::span<const Project> projects, std::span<const QualifiedName> targets) {
    RunOrderWalk walk(projects, InputsCheck::kStopAtMissing);
    for (const QualifiedName &name : targets) {
        const std::optional<OutsideDependency> outside = walk.visit(name);
        if (outside) return outside;
    }

    return std::nullopt;
}

std::vector<QualifiedName> ownDependencies(std::span<const Project> projects, const QualifiedName &target) {
    WaitsForWalk walk(projects);
    walk.addDependencies(target);

    return walk.found();
}

std::vector<RunStage> runOrder(std::span<const Project> projects, std::span<const QualifiedName> targets) {
    RunOrderWalk walk(projects, InputsCheck::kSkip);
    for (const QualifiedName &name : targets) {
        [[maybe_unused]] const std::optional<OutsideDependency> outside = walk.visit(name);
        assert(!outside && "runOrder needs every Project it reaches");
    }

    std::vector<RunStage> order = walk.order();
    for (RunStage &stage : order) {
        stage.waits_for = waitsFor(projects, stage);
    }

    return order;
}

std::set<QualifiedName> neededServices(std::span<const Project> projects, std::span<const RunStage> order) {
    std::set<QualifiedName> needed;
    const auto add_services_of = [&](const QualifiedName &target) {
        for (const QualifiedName &dependency : ownDependencies(projects, target)) {
            if (isService(projects, dependency)) {
                needed.insert(dependency);
            }
        }
    };

    for (const RunStage &stage : order) {
        add_services_of(stage.target);
        for (const QualifiedName &listed : stage.listed) {
            add_services_of(listed);
        }
    }

    return needed;
}

std::optional<EndlessService> findEndlessService(std::span<const Project> projects, std::span<const RunStage> order) {
    const std::set<QualifiedName> needed = neededServices(projects, order);
    const auto keeps_running = [&](const RunStage &stage) {
        return isService(projects, stage.target) && !needed.contains(stage.target);
    };
    const auto has_something_to_run = [&](const RunStage &stage) {
        return !stage.listed.empty() || targetNamed(projects, stage.target).parallel.empty();
    };

    const auto service = std::ranges::find_if(order, keeps_running);
    if (service == order.end()) return std::nullopt;

    const auto next = std::find_if(std::next(service), order.end(), has_something_to_run);
    if (next == order.end()) return std::nullopt;

    return EndlessService{service->target, next->target};
}

}  // namespace notch
