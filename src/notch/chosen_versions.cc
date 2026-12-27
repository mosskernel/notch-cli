#include "notch/chosen_versions.h"

#include <filesystem>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "notch/cli.h"
#include "notch/git.h"
#include "notch/project.h"
#include "notch/version_steps.h"
#include "notch/workspace.h"

namespace notch {
namespace {

// Starts every line about project.
std::string prefixFor(const Project &project, MessageStyle style) {
    if (style == MessageStyle::kPlain) return "notch: ";

    return "notch: " + project.name + ": ";
}

}  // namespace

ChosenVersions workOutChosenVersions(const std::filesystem::path &git, const Workspace & /*workspace*/,
                                     std::span<const Project *const> chosen, std::string_view date,
                                     bool report_skipped, MessageStyle style, std::ostream &err) {
    std::vector<ChosenVersion> versions;
    bool git_failed = false;
    for (const Project *project : chosen) {
        const std::string prefix = prefixFor(*project, style);
        try {
            std::optional<PendingVersion> pending = workOutVersion(git, *project, {}, date, report_skipped, prefix, err);
            if (pending) {
                versions.push_back({project, *std::move(pending)});
            }
        } catch (const GitError &error) {
            err << prefix << error.what() << '\n';
            git_failed = true;
        }
    }

    if (git_failed) return {kExitGit, {}};
    if (versions.empty()) return {kExitNothingToRelease, {}};

    return {kExitOk, std::move(versions)};
}

}  // namespace notch
