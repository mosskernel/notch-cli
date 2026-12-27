#include "notch/chosen_versions.h"

#include <algorithm>
#include <filesystem>
#include <map>
#include <optional>
#include <ostream>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "notch/cli.h"
#include "notch/git.h"
#include "notch/project.h"
#include "notch/version_steps.h"
#include "notch/versioning.h"
#include "notch/workspace.h"

namespace notch {
namespace {

// Starts every line about project.
std::string prefixFor(const Project &project, MessageStyle style) {
    if (style == MessageStyle::kPlain) return "notch: ";

    return "notch: " + project.name + ": ";
}

// Works out the chosen Projects of one run, and the notices about them.
class ChosenVersionsRun {
public:
    // Keeps references to everything, which must outlive this. The parameters are
    // those of workOutChosenVersions.
    ChosenVersionsRun(const std::filesystem::path &git, const Workspace &workspace,
                      std::span<const Project *const> chosen, std::string_view date)
        : git_(git), workspace_(workspace), chosen_(chosen), date_(date) {}

    // Works out every chosen Project and prints their lines in Member order.
    // Returns whether git answered for all of them.
    bool workOutProjects(bool report_skipped, MessageStyle style, std::ostream &err) {
        for (const Project *project : chosen_) {
            workOut(*project, report_skipped, style);
        }

        bool git_answered = true;
        for (const Project *project : chosen_) {
            const Outcome &outcome = outcomes_.at(project);
            err << outcome.lines;
            git_answered = git_answered && !outcome.git_failed;
        }

        return git_answered;
    }

    // Prints the notices, each kind by the Member order of the Project that bundles
    // or uses, then by name. Call it after workOutProjects.
    void printNotices(std::ostream &err) const {
        printWaitingProjects(err);
        printOutdatedBundlers(err);
        printUnconfirmedUses(err);
    }

    // The chosen Projects that get a new Version, in Member order. Moves them out,
    // so call it last.
    std::vector<ChosenVersion> takeVersions() {
        std::vector<ChosenVersion> versions;
        for (const Project *project : chosen_) {
            std::optional<PendingVersion> &pending = outcomes_.at(project).pending;
            if (pending) {
                versions.push_back({project, *std::move(pending)});
            }
        }

        return versions;
    }

private:
    // What working out one chosen Project gave.
    struct Outcome {
        std::string lines;  // what to print for it
        std::optional<PendingVersion> pending;
        bool git_failed = false;
    };

    // Works out project when it is chosen, after every Project that it bundles.
    // Does nothing for one that was visited before.
    void workOut(const Project &project, bool report_skipped, MessageStyle style) {
        if (!visited_.insert(&project).second) return;

        for (const Relationship &bundle : project.bundles) {
            workOut(member(bundle.project), report_skipped, style);
        }
        if (!isChosen(project)) return;

        Outcome outcome;
        std::ostringstream lines;
        const std::string prefix = prefixFor(project, style);
        try {
            outcome.pending = workOutVersion(git_, project, bundledVersions(project), date_, report_skipped, prefix, lines);
        } catch (const GitError &error) {
            lines << prefix << error.what() << '\n';
            outcome.git_failed = true;
        }

        outcome.lines = lines.str();
        outcomes_[&project] = std::move(outcome);
    }

    // Names each Project that wasn't chosen and has something to release, for each
    // chosen one that bundles it, directly or through a chain.
    void printWaitingProjects(std::ostream &err) const {
        std::map<std::string, bool> waiting;  // by name, so that git runs once for each
        for (const Project *project : chosen_) {
            std::set<std::string> names;
            addBundled(*project, names);

            for (const std::string &name : names) {
                const Project &bundled = member(name);
                if (isChosen(bundled)) continue;

                const auto [entry, is_new] = waiting.try_emplace(name, false);
                if (is_new) {
                    entry->second = hasSomethingToRelease(bundled);
                }
                if (entry->second) {
                    err << "notch: " << name << " is bundled by " << project->name
                        << " and has something to release; run: notch version " << name << '\n';
                }
            }
        }
    }

    // Names each Project that wasn't chosen and records a lower Version of a chosen
    // one than its current one.
    void printOutdatedBundlers(std::ostream &err) const {
        for (const Project &project : workspace_.projects) {
            if (isChosen(project)) continue;

            for (const Relationship &bundle : project.bundles) {
                const Project &bundled = member(bundle.project);
                if (!isChosen(bundled) || compareVersions(bundle.version, currentVersion(bundled)) >= 0) continue;

                err << "notch: " << project.name << " still bundles " << bundle.project << ' ' << bundle.version
                    << "; run: notch version " << project.name << '\n';
            }
        }
    }

    // Warns about each declared major Version that isn't the current one, when
    // either of the two Projects was chosen.
    void printUnconfirmedUses(std::ostream &err) const {
        for (const Project &project : workspace_.projects) {
            for (const Relationship &use : project.uses) {
                const Project &used = member(use.project);
                if (!isChosen(project) && !isChosen(used)) continue;

                const std::string version = currentVersion(used);
                const std::string major = majorVersion(version);
                if (use.version == major) continue;

                err << "notch: warning: " << project.name << " uses " << use.project << ' ' << use.version << ", but "
                    << use.project << " is at " << version << "; once " << project.name << " works with it, set "
                    << use.project << " = \"" << major << "\" in its [project.uses]\n";
            }
        }
    }

    // Adds the name of every Project that project bundles, directly or through a
    // chain, to names.
    void addBundled(const Project &project, std::set<std::string> &names) const {
        for (const Relationship &bundle : project.bundles) {
            if (names.insert(bundle.project).second) {
                addBundled(member(bundle.project), names);
            }
        }
    }

    // Whether project, which wasn't chosen, would get a new Version if it were.
    // False when git can't tell.
    bool hasSomethingToRelease(const Project &project) const {
        std::ostringstream ignored;
        try {
            return workOutVersion(git_, project, bundledVersions(project), date_, false, "", ignored).has_value();
        } catch (const GitError &) {
            return false;
        }
    }

    // Every Project that project bundles, with its current Version, by name.
    std::vector<BundledVersion> bundledVersions(const Project &project) const {
        std::vector<BundledVersion> bundled;
        for (const Relationship &bundle : project.bundles) {
            bundled.push_back({bundle.project, bundle.version, currentVersion(member(bundle.project))});
        }

        return bundled;
    }

    // project's new Version when this run gives it one, otherwise the one in its
    // Project file. A chosen Project must have been worked out.
    std::string currentVersion(const Project &project) const {
        const auto outcome = outcomes_.find(&project);
        if (outcome == outcomes_.end() || !outcome->second.pending) return project.version;

        return outcome->second.pending->version;
    }

    bool isChosen(const Project &project) const { return std::ranges::find(chosen_, &project) != chosen_.end(); }

    // The Project called name. A loaded Workspace has one for every relationship.
    const Project &member(std::string_view name) const { return *projectNamed(workspace_.projects, name); }

    const std::filesystem::path &git_;
    const Workspace &workspace_;
    std::span<const Project *const> chosen_;
    std::string_view date_;
    std::set<const Project *> visited_;
    std::map<const Project *, Outcome> outcomes_;  // of the chosen Projects worked out so far
};

}  // namespace

ChosenVersions workOutChosenVersions(const std::filesystem::path &git, const Workspace &workspace,
                                     std::span<const Project *const> chosen, std::string_view date,
                                     bool report_skipped, MessageStyle style, std::ostream &err) {
    ChosenVersionsRun run(git, workspace, chosen, date);
    if (!run.workOutProjects(report_skipped, style, err)) return {kExitGit, {}};

    run.printNotices(err);

    std::vector<ChosenVersion> versions = run.takeVersions();
    if (versions.empty()) return {kExitNothingToRelease, {}};

    return {kExitOk, std::move(versions)};
}

}  // namespace notch
