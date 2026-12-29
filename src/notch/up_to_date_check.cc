#include "notch/up_to_date_check.h"

#include <algorithm>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <ostream>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "notch/entry_path.h"
#include "notch/fingerprint.h"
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
    // about its Inputs.
    std::optional<Fingerprint> workOut(const CheckedTarget &checked) {
        if (checked.target->inputs.empty()) return std::nullopt;

        std::vector<DependencyFingerprint> dependencies;
        for (const QualifiedName &name : checked.dependencies) {
            const auto found = succeeded.find(name);
            if (found == succeeded.end()) return std::nullopt;

            dependencies.push_back({name, found->second});
        }

        const FingerprintResult result = fingerprintOf(checked.project->root, *checked.target, checked.args, shell, dependencies);
        for (const std::string &entry : result.unmatched) {
            writeUnmatchedInput(log, checked.shown_name, entry);
        }
        if (result.unreadable) {
            writeUnreadableInput(log, checked.shown_name, result.unreadable->path, result.unreadable->reason);
        }

        return result.fingerprint;
    }

    // Removes the stored Fingerprints of the other Targets with an Output that overlaps
    // one of checked.
    void removeOverlapping(const CheckedTarget &checked) {
        const std::filesystem::path &root = checked.project->root;
        const std::vector<std::filesystem::path> outputs = outputPaths(root, *checked.target);
        if (outputs.empty()) return;

        for (const auto &[name, other] : checked.project->targets) {
            if (&other != checked.target && anyOverlap(outputs, outputPaths(root, other))) {
                report(removeFingerprint(root, name));
            }
        }
    }

    // Writes the warning about problem, if there is one, once for each path.
    void report(const std::optional<StoreProblem> &problem) {
        if (problem && reported.insert(problem->path).second) {
            writeStoreProblem(log, problem->path, problem->reason);
        }
    }

    bool force;
    ShellKind shell;
    std::ostream &log;
    std::unordered_map<const Target *, CheckedTarget> targets;

    std::map<const Target *, Fingerprint> running;   // between begin and finish, of those that have one
    std::map<QualifiedName, Fingerprint> succeeded;  // also of those that were up to date
    std::set<std::filesystem::path> reported;
};

UpToDateCheck::UpToDateCheck(std::vector<CheckedTarget> targets, bool force, ShellKind shell, std::ostream &log)
    : impl_(new Impl{force, shell, log, {}, {}, {}, {}}) {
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
        impl_->succeeded.emplace(checked.name, *fingerprint);
        writeUpToDate(impl_->log, checked.shown_name);
        return TargetTurn::kUpToDate;
    }

    if (fingerprint) {
        impl_->running.emplace(&target, *fingerprint);
    }
    impl_->report(removeFingerprint(root, target.name));
    impl_->removeOverlapping(checked);

    return TargetTurn::kRun;
}

void UpToDateCheck::finish(const Target &target, bool succeeded) {
    const CheckedTarget &checked = impl_->targets.at(&target);
    impl_->removeOverlapping(checked);

    const auto fingerprint = impl_->running.extract(&target);
    if (!succeeded || fingerprint.empty()) return;

    impl_->succeeded.emplace(checked.name, fingerprint.mapped());
    impl_->report(storeFingerprint(checked.project->root, target.name, fingerprint.mapped()));
}

}  // namespace notch
