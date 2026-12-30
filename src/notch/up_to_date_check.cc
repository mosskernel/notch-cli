#include "notch/up_to_date_check.h"

#include <algorithm>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <ostream>
#include <set>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "notch/entry_path.h"
#include "notch/fingerprint.h"
#include "notch/input_files.h"
#include "notch/process.h"
#include "notch/project.h"
#include "notch/qualified_name.h"
#include "notch/step_report.h"
#include "notch/target_check.h"

namespace notch {
namespace {

// The paths that the outputs of target stand for. root is that of its Project.
std::vector<std::filesystem::path> outputPaths(const std::filesystem::path &root, const Target &target) {
    std::vector<std::filesystem::path> paths;
    for (const PathEntry &output : target.outputs) {
        paths.push_back(resolveEntry(root, output.text));
    }

    return paths;
}

// Whether a path of one overlaps a path of other.
bool anyOverlap(const std::vector<std::filesystem::path> &one, const std::vector<std::filesystem::path> &other) {
    return std::ranges::any_of(one, [&](const std::filesystem::path &first) {
        return std::ranges::any_of(other, [&](const std::filesystem::path &second) {
            return isSameOrInside(first, second) || isSameOrInside(second, first);
        });
    });
}

}  // namespace

struct UpToDateCheck::Impl {
    // The Fingerprint of checked, or std::nullopt when it has none. Writes the warnings
    // about its Inputs, those about Shared Inputs only when they are new in this run.
    std::optional<Fingerprint> workOut(const CheckedTarget &checked) {
        if (checked.target->inputs.empty()) return std::nullopt;

        std::vector<DependencyFingerprint> dependencies;
        for (const QualifiedName &name : checked.dependencies) {
            const auto found = succeeded.find(name);
            if (found == succeeded.end()) return std::nullopt;

            dependencies.push_back({name, found->second});
        }

        const FingerprintResult result = fingerprintOf(projects, checked.project->root, *checked.target, checked.args, shell, dependencies);
        for (const UnmatchedInput &unmatched : result.unmatched) {
            if (unmatched.project.empty()) {
                writeUnmatchedInput(log, checked.shown_name, unmatched.entry);
            } else if (reported_shared.emplace(unmatched.project, unmatched.entry).second) {
                writeUnmatchedSharedInput(log, unmatched.project, unmatched.entry);
            }
        }
        if (result.unreadable) {
            writeUnreadableInput(log, checked.shown_name, result.unreadable->path, result.unreadable->reason);
        }

        return result.fingerprint;
    }

    // The other Targets with an Output that overlaps one of checked, whether or not they
    // are in this run.
    std::vector<const Target *> overlapping(const CheckedTarget &checked) const {
        const std::filesystem::path &root = checked.project->root;
        const std::vector<std::filesystem::path> outputs = outputPaths(root, *checked.target);
        if (outputs.empty()) return {};

        std::vector<const Target *> found;
        for (const auto &[name, other] : checked.project->targets) {
            if (&other != checked.target && anyOverlap(outputs, outputPaths(root, other))) {
                found.push_back(&other);
            }
        }

        return found;
    }

    // Removes the stored Fingerprints of the Targets that overlap checked.
    void removeOverlapping(const CheckedTarget &checked) {
        for (const Target *other : overlapping(checked)) {
            report(removeFingerprint(checked.project->root, other->name));
        }
    }

    // Notes that checked begins to run, and may overwrite the Outputs of the Targets that
    // overlap it. Those have no Fingerprint any more for what depends on them, so nor has
    // anything that already built on one, directly or through others. What such a Target
    // stored before stays, since it ended before checked began.
    void startRunning(const CheckedTarget &checked, const std::optional<Fingerprint> &fingerprint) {
        std::vector<QualifiedName> lost;
        for (const Target *other : overlapping(checked)) {
            lost.push_back({checked.name.project, other->name});
        }

        std::set<QualifiedName> seen;
        while (!lost.empty()) {
            const QualifiedName name = std::move(lost.back());
            lost.pop_back();
            if (!seen.insert(name).second) continue;

            succeeded.erase(name);
            for (const auto &[target, dependant] : targets) {
                if (std::ranges::find(dependant.dependencies, name) == dependant.dependencies.end()) continue;

                const auto found = running.find(target);
                if (found != running.end()) {
                    found->second.reset();
                }
                lost.push_back(dependant.name);
            }
        }

        // Only now, since checked may depend on a Target whose Output it rewrites.
        running.emplace(checked.target, fingerprint);
    }

    // Gives what depends on checked its Fingerprint to build on, unless a Target that is
    // still running may be overwriting its Outputs.
    void succeed(const CheckedTarget &checked, const Fingerprint &fingerprint) {
        const std::vector<const Target *> others = overlapping(checked);
        if (std::ranges::any_of(others, [this](const Target *other) { return running.contains(other); })) return;

        succeeded.emplace(checked.name, fingerprint);
    }

    // Writes the warning about problem, if there is one, once for each path.
    void report(const std::optional<StoreProblem> &problem) {
        if (problem && reported.insert(problem->path).second) {
            writeStoreProblem(log, problem->path, problem->reason);
        }
    }

    std::span<const Project> projects;
    bool force;
    ShellKind shell;
    std::ostream &log;
    std::unordered_map<const Target *, CheckedTarget> targets;

    std::map<const Target *, std::optional<Fingerprint>> running;   // every Target between begin and finish
    std::map<QualifiedName, Fingerprint> succeeded;                 // what dependants build on, also of those that were up to date
    std::set<std::filesystem::path> reported;                       // the paths of the StoreProblems with a warning
    std::set<std::pair<std::string, std::string>> reported_shared;  // the Project and entry of the unmatched Shared Inputs with one
};

UpToDateCheck::UpToDateCheck(std::span<const Project> projects, std::vector<CheckedTarget> targets, bool force, ShellKind shell, std::ostream &log)
    : impl_(new Impl{projects, force, shell, log, {}, {}, {}, {}, {}}) {
    for (CheckedTarget &checked : targets) {
        const Target *target = checked.target;
        impl_->targets.emplace(target, std::move(checked));
    }
}

UpToDateCheck::~UpToDateCheck() = default;

TargetTurn UpToDateCheck::begin(const Target &target) {
    const CheckedTarget &checked = impl_->targets.at(&target);
    const std::filesystem::path &root = checked.project->root;

    const std::optional<Fingerprint> fingerprint = impl_->workOut(checked);
    if (fingerprint && !impl_->force && isUpToDate(root, target, *fingerprint)) {
        impl_->succeed(checked, *fingerprint);
        writeUpToDate(impl_->log, checked.shown_name);
        return TargetTurn::kUpToDate;
    }

    impl_->startRunning(checked, fingerprint);
    impl_->report(removeFingerprint(root, target.name));
    impl_->removeOverlapping(checked);

    return TargetTurn::kRun;
}

void UpToDateCheck::finish(const Target &target, bool succeeded) {
    const CheckedTarget &checked = impl_->targets.at(&target);
    impl_->removeOverlapping(checked);

    const std::optional<Fingerprint> fingerprint = impl_->running.extract(&target).mapped();
    if (!succeeded || !fingerprint) return;

    impl_->succeed(checked, *fingerprint);
    impl_->report(storeFingerprint(checked.project->root, target.name, *fingerprint));
}

}  // namespace notch
