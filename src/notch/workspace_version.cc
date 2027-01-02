// notch/version_command.h is this file's own header. clang-format would move it
// into the project group, since its name differs from this file's.
// clang-format off
#include "notch/version_command.h"
// clang-format on

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <map>
#include <numeric>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "notch/chosen_versions.h"
#include "notch/cli.h"
#include "notch/git.h"
#include "notch/project.h"
#include "notch/version_report.h"
#include "notch/version_steps.h"
#include "notch/versioning.h"
#include "notch/workspace.h"

namespace notch {
namespace {

// The top folder of each Member's work tree, for the Members that have one.
using TopFolders = std::map<const Project *, std::filesystem::path>;

// What git says about where each Member is. Every Member is in one of the two,
// except private ones, which are in neither.
struct WorkTrees {
    TopFolders tops;
    std::map<const Project *, std::string> failures;  // why git finds no work tree
};

// A chosen Project that has something to release.
struct PendingProject {
    const Project *project;
    PendingVersion pending;
    std::vector<FileUpdate> updates;  // empty until readUpdates
};

// The Projects to release in one repository, in Member order.
struct PendingRepository {
    std::filesystem::path top;
    std::vector<const PendingProject *> projects;  // at least one
};

// How far the Releases got.
struct ReleaseProgress {
    std::size_t committed = 0;      // the number of repositories with a release commit
    std::vector<std::string> tags;  // the tags created
};

// Prints the problems of one step and keeps the exit code of the first.
class ProblemReport {
public:
    // Prints to err, which must outlive this.
    explicit ProblemReport(std::ostream &err)
        : err_(err) {}

    // Prints "notch: <message>".
    void add(int exit_code, std::string_view message) {
        err_ << "notch: " << message << '\n';
        if (exit_code_ == kExitOk) {
            exit_code_ = exit_code;
        }
    }

    // The exit code of the first problem, or kExitOk when there was none.
    int exitCode() const { return exit_code_; }

private:
    std::ostream &err_;
    int exit_code_ = kExitOk;
};

// "<first>, <second>, ..."
std::string commaSeparated(std::span<const std::string> items) {
    std::string text;
    for (const std::string &item : items) {
        if (!text.empty()) {
            text += ", ";
        }
        text += item;
    }

    return text;
}

WorkTrees findWorkTrees(const std::filesystem::path &git, const Workspace &workspace) {
    WorkTrees trees;
    for (const Project &project : workspace.projects) {
        if (project.isPrivate()) continue;

        try {
            trees.tops.emplace(&project, workTreeTop(git, project.root));
        } catch (const GitError &error) {
            trees.failures.emplace(&project, error.what());
        }
    }

    return trees;
}

// The repositories of the chosen Projects that have a top folder, in the order
// of their first chosen Member.
std::vector<std::filesystem::path> repositoriesOf(std::span<const Project *const> chosen, const TopFolders &tops) {
    std::vector<std::filesystem::path> repositories;
    for (const Project *project : chosen) {
        const auto top = tops.find(project);
        if (top == tops.end() || std::ranges::find(repositories, top->second) != repositories.end()) continue;

        repositories.push_back(top->second);
    }

    return repositories;
}

// Step 1: checks that no two Members in one of repositories share a Tag pattern,
// and that no two are marked as main. Passes over Members without a top folder,
// such as private ones. Reports every Tag pattern problem before any Main Project
// problem, both in Member order.
int checkRepositoryProjects(const Workspace &workspace, const TopFolders &tops,
                            std::span<const std::filesystem::path> repositories, std::ostream &err) {
    std::vector<std::pair<const Project *, const std::filesystem::path *>> members;
    for (const Project &project : workspace.projects) {
        const auto top = tops.find(&project);
        if (top == tops.end() || std::ranges::find(repositories, top->second) == repositories.end()) continue;

        members.emplace_back(&project, &top->second);
    }

    ProblemReport problems(err);
    std::map<std::pair<std::filesystem::path, std::string>, const Project *> first_with_tag;
    for (const auto &[project, top] : members) {
        const auto [first, added] = first_with_tag.try_emplace({*top, project->tag_pattern}, project);
        if (!added) {
            problems.add(kExitProject, "projects '" + first->second->name + "' and '" + project->name +
                                               "' share the tag pattern '" + project->tag_pattern +
                                               "' in one repository; set tag in notch.toml");
        }
    }

    std::map<std::filesystem::path, const Project *> first_main;
    for (const auto &[project, top] : members) {
        if (!project->is_main) continue;

        const auto [first, added] = first_main.try_emplace(*top, project);
        if (!added) {
            problems.add(kExitProject, "projects '" + first->second->name + "' and '" + project->name +
                                               "' are both marked as main in one repository; remove main from one notch.toml");
        }
    }

    return problems.exitCode();
}

// Step 2: each chosen Project is in a repository with commits. When this returns
// kExitOk, trees.tops holds every chosen Project.
int checkRepositories(const std::filesystem::path &git, std::span<const Project *const> chosen, const WorkTrees &trees,
                      std::ostream &err) {
    ProblemReport problems(err);
    for (const Project *project : chosen) {
        try {
            requireWorkTree(git, project->root);
            requireCommits(git, project->root);

            const auto failure = trees.failures.find(project);
            if (failure != trees.failures.end()) throw GitError(failure->second);
        } catch (const GitError &error) {
            problems.add(kExitGit, project->name + ": " + error.what());
        }
    }

    return problems.exitCode();
}

// Step 3: each repository is fit for a Release.
int checkReleasable(const std::filesystem::path &git, std::span<const std::filesystem::path> repositories,
                    std::ostream &err) {
    ProblemReport problems(err);
    for (const std::filesystem::path &top : repositories) {
        try {
            if (const std::optional<std::string> refusal = releaseRefusal(git, top)) {
                problems.add(kExitReleaseRefused, "cannot release in " + top.string() + ": " + *refusal);
            }
        } catch (const GitError &error) {
            problems.add(kExitGit, top.string() + ": " + error.what());
        }
    }

    return problems.exitCode();
}

// Step 5: none of the new tags exists.
int checkNewTags(const std::filesystem::path &git, std::span<const PendingProject> pending, std::ostream &err) {
    ProblemReport problems(err);
    for (const PendingProject &item : pending) {
        try {
            if (tagExists(git, item.project->root, item.pending.tag)) {
                problems.add(kExitReleaseRefused,
                             item.project->name + ": cannot release: tag " + item.pending.tag + " already exists");
            }
        } catch (const GitError &error) {
            problems.add(kExitGit, item.project->name + ": " + error.what());
        }
    }

    return problems.exitCode();
}

// Divides pending over repositories, keeping both orders and leaving out
// repositories without any. The result points into pending.
std::vector<PendingRepository> groupByRepository(std::span<const PendingProject> pending, const TopFolders &tops,
                                                 std::span<const std::filesystem::path> repositories) {
    std::vector<PendingRepository> groups;
    for (const std::filesystem::path &top : repositories) {
        PendingRepository group{top, {}};
        for (const PendingProject &item : pending) {
            if (tops.at(item.project) == top) {
                group.projects.push_back(&item);
            }
        }

        if (!group.projects.empty()) {
            groups.push_back(std::move(group));
        }
    }

    return groups;
}

// Whether a Project in from bundles one in to. Both hold only Projects that get a
// new Version.
bool bundlesFrom(const PendingRepository &from, const PendingRepository &to) {
    return std::ranges::any_of(from.projects, [&to](const PendingProject *bundler) {
        return std::ranges::any_of(bundler->project->bundles, [&to](const Relationship &bundled) {
            return std::ranges::any_of(to.projects, [&bundled](const PendingProject *item) {
                return item->project->name == bundled.project;
            });
        });
    });
}

// For each two of repositories, by index, whether the first leads to the second:
// directly, by bundling from it, or through others.
std::vector<std::vector<bool>> findLeads(std::span<const PendingRepository> repositories) {
    const std::size_t count = repositories.size();
    std::vector<std::vector<bool>> leads(count, std::vector<bool>(count, false));
    for (std::size_t from = 0; from < count; ++from) {
        for (std::size_t to = 0; to < count; ++to) {
            leads[from][to] = bundlesFrom(repositories[from], repositories[to]);
        }
    }

    // Floyd-Warshall: after each round, paths may also go through that repository.
    for (std::size_t through = 0; through < count; ++through) {
        for (std::size_t from = 0; from < count; ++from) {
            for (std::size_t to = 0; to < count; ++to) {
                if (leads[from][through] && leads[through][to]) {
                    leads[from][to] = true;
                }
            }
        }
    }

    return leads;
}

// Puts repositories in the order of step 8, given in the order of their first
// chosen Member: each time the first that waits for none of those left.
std::vector<PendingRepository> bundledFirst(std::vector<PendingRepository> repositories) {
    const std::vector<std::vector<bool>> leads = findLeads(repositories);
    std::vector<std::size_t> left(repositories.size());
    std::iota(left.begin(), left.end(), std::size_t{0});

    std::vector<PendingRepository> ordered;
    while (!left.empty()) {
        // There always is one: waiting never goes round in a loop, since
        // repositories that lead to each other don't wait for each other.
        const auto next = std::ranges::find_if(left, [&leads, &left](std::size_t candidate) {
            return std::ranges::none_of(left, [&leads, candidate](std::size_t other) {
                return leads[candidate][other] && !leads[other][candidate];
            });
        });

        ordered.push_back(std::move(repositories[*next]));
        left.erase(next);
    }

    return ordered;
}

// The new Version tags of repository's Projects.
std::vector<std::string> tagsOf(const PendingRepository &repository) {
    std::vector<std::string> tags;
    for (const PendingProject *item : repository.projects) {
        tags.push_back(item->pending.tag);
    }

    return tags;
}

// Step 6, for the Projects.
void printVersions(std::span<const PendingProject> pending, bool with_sections, std::ostream &out) {
    for (const PendingProject &item : pending) {
        out << item.project->name << ": " << item.project->version << " -> " << item.pending.version << '\n';
        if (with_sections) {
            out << '\n'
                << item.pending.section;
        }
    }
}

// Step 6, for the Releases that a dry run doesn't make.
void printPlannedReleases(std::span<const PendingRepository> repositories, std::ostream &out) {
    for (const PendingRepository &repository : repositories) {
        const std::vector<std::string> tags = tagsOf(repository);
        const std::string message = releaseCommitMessage(tags);

        out << "would commit " << message.substr(0, message.find('\n')) << '\n';
        for (const std::string &tag : tags) {
            out << "would tag " << tag << '\n';
        }
    }
}

// Step 7, before the first write: fills in the updates of every Project. Stops
// at the first Project whose files can't be read or changed.
int readUpdates(std::span<PendingProject> pending, std::ostream &err) {
    ProblemReport problems(err);
    for (PendingProject &item : pending) {
        try {
            item.updates = fileUpdates(*item.project, item.pending);
        } catch (const ProjectError &error) {
            for (const Diagnostic &diagnostic : error.diagnostics()) {
                problems.add(kExitProject, item.project->name + ": " + diagnostic.message);
            }
            break;
        } catch (const FileError &error) {
            problems.add(kExitWrite, error.what());
            break;
        }
    }

    return problems.exitCode();
}

// Step 7: writes the files of every Project, or of none.
int writeAll(std::span<const PendingProject> pending, const FileWriter &write_file, std::ostream &err) {
    std::vector<FileUpdate> updates;
    for (const PendingProject &item : pending) {
        updates.insert(updates.end(), item.updates.begin(), item.updates.end());
    }

    return writeUpdates(updates, WriteFailure::kRestore, write_file, err);
}

// The entry of report for project, which must have one. Member names are unique.
ReportedProject &entryOf(VersionReport &report, const Project &project) {
    return *std::ranges::find(report.projects, project.name, &ReportedProject::name);
}

// Step 8 for one repository. Adds what it finishes to progress and to the entries
// of its Projects in report.
int releaseRepository(const std::filesystem::path &git, const PendingRepository &repository,
                      const FileWriter &write_file, ReleaseProgress &progress, VersionReport &report,
                      std::ostream &out, std::ostream &err) {
    std::vector<FileUpdate> updates;
    for (const PendingProject *item : repository.projects) {
        updates.insert(updates.end(), item->updates.begin(), item->updates.end());
    }

    const int exit_code = writeUpdates(updates, WriteFailure::kRestore, write_file, err);
    if (exit_code != kExitOk) return exit_code;

    const std::string top = repository.top.string();
    const ReleaseRepository release{git, repository.top, "notch: " + top + ": ", "git -C \"" + top + "\""};
    const std::vector<std::string> tags = tagsOf(repository);
    const std::optional<std::string> commit = commitUpdates(release, updates, releaseCommitMessage(tags), write_file, out, err);
    if (!commit) return kExitGit;

    ++progress.committed;
    for (const PendingProject *item : repository.projects) {
        entryOf(report, *item->project).release_commit = commit;
    }

    const std::size_t created = createTags(release, tags, *commit, out, err);
    for (const std::string &tag : std::span(tags).first(created)) {
        progress.tags.push_back(tag);
    }
    for (const PendingProject *item : std::span(repository.projects).first(created)) {
        entryOf(report, *item->project).tagged = true;
    }

    return created == tags.size() ? kExitOk : kExitGit;
}

// Prints what was released and what wasn't, after a failure. Prints nothing when
// there was only one repository to release.
void printSummary(std::span<const PendingRepository> repositories, const ReleaseProgress &progress, std::ostream &err) {
    if (repositories.size() < 2) return;

    std::vector<std::string> not_released;
    for (const PendingRepository &repository : repositories.subspan(progress.committed)) {
        for (const PendingProject *item : repository.projects) {
            not_released.push_back(item->project->name);
        }
    }

    if (!progress.tags.empty()) {
        err << "notch: released: " << commaSeparated(progress.tags) << '\n';
    }

    if (!not_released.empty()) {
        err << "notch: not released: " << commaSeparated(not_released) << '\n';
    }
}

// Steps 7 and 8 with release: reads every file, then releases one repository at
// a time and stops at the first failure.
int releaseAll(const std::filesystem::path &git, std::span<PendingProject> pending,
               std::span<const PendingRepository> repositories, const FileWriter &write_file, VersionReport &report,
               std::ostream &out, std::ostream &err) {
    ReleaseProgress progress;
    int exit_code = readUpdates(pending, err);
    for (const PendingRepository &repository : repositories) {
        if (exit_code != kExitOk) break;

        exit_code = releaseRepository(git, repository, write_file, progress, report, out, err);
    }

    if (exit_code != kExitOk) {
        printSummary(repositories, progress, err);
    }

    return exit_code;
}

// The steps of runWorkspaceVersion, as a VersionRun: fills report, and prints the
// text output to out.
int runSteps(const Workspace &workspace, std::span<const Project *const> chosen, const VersionOptions &options,
             std::string_view date, const FileWriter &write_file, VersionReport &report, std::ostream &out,
             std::ostream &err) {
    if (chosen.empty()) {
        err << (workspace.projects.empty() ? "notch: the workspace has no projects\n"
                                           : "notch: every project of the workspace is private\n");
        return kExitNothingToRelease;
    }

    std::filesystem::path git;
    try {
        git = findGit();
    } catch (const GitError &error) {
        err << "notch: " << error.what() << '\n';
        return kExitGit;
    }

    const WorkTrees trees = findWorkTrees(git, workspace);
    const std::vector<std::filesystem::path> repositories = repositoriesOf(chosen, trees.tops);

    int exit_code = checkRepositoryProjects(workspace, trees.tops, repositories, err);
    if (exit_code != kExitOk) return exit_code;

    exit_code = checkRepositories(git, chosen, trees, err);
    if (exit_code != kExitOk) return exit_code;

    if (options.release) {
        exit_code = checkReleasable(git, repositories, err);
        if (exit_code != kExitOk) return exit_code;
    }

    ChosenVersions chosen_versions = workOutChosenVersions(git, workspace, chosen, date, options.dry_run, MessageStyle::kNamed, err);
    if (chosen_versions.exit_code != kExitOk) return chosen_versions.exit_code;

    std::vector<PendingProject> pending;
    for (ChosenVersion &version : chosen_versions.versions) {
        pending.push_back({version.project, std::move(version.pending), {}});
    }

    if (options.release) {
        exit_code = checkNewTags(git, pending, err);
        if (exit_code != kExitOk) return exit_code;
    }

    const std::vector<PendingRepository> to_release = bundledFirst(groupByRepository(pending, trees.tops, repositories));

    for (const PendingProject &item : pending) {
        report.projects.push_back(reportedProject(*item.project, item.pending));
    }
    printVersions(pending, options.dry_run, out);
    if (options.dry_run) {
        if (options.release) {
            printPlannedReleases(to_release, out);
        }
        return kExitOk;
    }

    if (options.release) return releaseAll(git, pending, to_release, write_file, report, out, err);

    exit_code = readUpdates(pending, err);
    if (exit_code != kExitOk) return exit_code;

    return writeAll(pending, write_file, err);
}

}  // namespace

int runWorkspaceVersion(const Workspace &workspace, std::span<const Project *const> chosen,
                        const VersionOptions &options, std::string_view date, const FileWriter &write_file,
                        std::ostream &out, std::ostream &err) {
    return runWithReport(options, out, [&](VersionReport &report, std::ostream &text_out) {
        return runSteps(workspace, chosen, options, date, write_file, report, text_out, err);
    });
}

}  // namespace notch
