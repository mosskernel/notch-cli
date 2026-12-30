#include "notch/version_steps.h"

#include <algorithm>
#include <compare>
#include <cstddef>
#include <filesystem>
#include <map>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "notch/cli.h"
#include "notch/files.h"
#include "notch/git.h"
#include "notch/project.h"
#include "notch/version_command.h"
#include "notch/versioning.h"

namespace notch {
namespace {

// The commits that count towards the next Version.
struct History {
    std::optional<std::string> since;  // the Version tag; std::nullopt when there is none
    std::vector<Commit> commits;       // newest first
};

// The folders under project's root whose changes don't count for project: those of the
// nested Projects that have a Version of their own. A private one counts, but not the
// versioned ones inside it. Throws GitError.
std::vector<std::filesystem::path> versionedFolders(const std::filesystem::path &git, const Project &project) {
    std::vector<std::filesystem::path> folders = nestedProjectFolders(git, project.root);
    std::erase_if(folders, [&project](const std::filesystem::path &folder) {
        return declaresPrivateProject(project.root / folder / kProjectFileName);
    });

    return folders;
}

// Reads the commits since project's Version tag. Throws GitError.
History readHistory(const std::filesystem::path &git, const Project &project) {
    History history;
    const std::string tag = versionTag(project.tag_pattern, project.version);
    if (tagNamesCommit(git, project.root, tag)) {
        history.since = tag;
    }

    history.commits = commitsSince(git, project.root, history.since, versionedFolders(git, project));
    return history;
}

// Warns, on two lines that each start with prefix, when project has its own Tag
// pattern and lacks its Version tag, but the default pattern's tag names a
// commit. Call it only when project's Version tag names no commit. Throws
// GitError.
void warnAboutMissingTag(const std::filesystem::path &git, const Project &project, std::string_view prefix,
                         std::ostream &err) {
    if (project.tag_pattern == kDefaultTagPattern) return;

    const std::string default_tag = versionTag(kDefaultTagPattern, project.version);
    if (!tagNamesCommit(git, project.root, default_tag)) return;

    const std::string tag = versionTag(project.tag_pattern, project.version);
    err << prefix << "warning: no tag " << tag << ", but " << default_tag << " exists; counting every commit\n"
        << prefix << "if " << default_tag << " is this project's tag, create the missing one first: git tag " << tag
        << " \"" << default_tag << "^{commit}\"\n";
}

// The first line of message, without its line ending.
std::string_view firstLine(std::string_view message) {
    std::string_view line = message.substr(0, message.find('\n'));
    if (line.ends_with('\r')) {
        line.remove_suffix(1);
    }

    return line;
}

// Parses commits, keeping their order and leaving out those that are not
// Conventional Commits. With report_skipped, names each of those on err, after
// prefix.
std::vector<ConventionalCommit> parseCommits(const std::vector<Commit> &commits, bool report_skipped,
                                             std::string_view prefix, std::ostream &err) {
    std::vector<ConventionalCommit> parsed;
    for (const Commit &commit : commits) {
        if (const std::optional<ConventionalCommit> conventional = parseConventionalCommit(commit)) {
            parsed.push_back(*conventional);
        } else if (report_skipped) {
            err << prefix << "skipping " << commit.hash.substr(0, kShortHashLength)
                << ": not a Conventional Commit: " << firstLine(commit.message) << '\n';
        }
    }

    return parsed;
}

// The highest level any of commits asks for.
Bump highestBump(const std::vector<ConventionalCommit> &commits) {
    Bump highest = Bump::kNone;
    for (const ConventionalCommit &commit : commits) {
        highest = std::max(highest, bumpFor(commit));
    }

    return highest;
}

// The ones of bundled whose recorded Version is lower than the current one, in the
// same order. Names each of them on err, after prefix, and each one whose recorded
// Version is ahead.
std::vector<BundledVersion> raisedVersions(std::span<const BundledVersion> bundled, std::string_view prefix,
                                           std::ostream &err) {
    std::vector<BundledVersion> raised;
    for (const BundledVersion &version : bundled) {
        const std::weak_ordering order = compareVersions(version.recorded, version.current);
        if (order < 0) {
            err << prefix << "bundles " << version.name << ' ' << version.recorded << " -> " << version.current << '\n';
            raised.push_back(version);
        } else if (order > 0) {
            err << prefix << "warning: records " << version.name << ' ' << version.recorded << ", but " << version.name
                << " is at " << version.current << '\n';
        }
    }

    return raised;
}

// The highest level any of bundled asks for.
Bump highestBump(std::span<const BundledVersion> bundled) {
    Bump highest = Bump::kNone;
    for (const BundledVersion &version : bundled) {
        highest = std::max(highest, bumpBetween(version.recorded, version.current));
    }

    return highest;
}

// The whole content of file, or std::nullopt when it doesn't exist. Throws
// std::system_error when it can't be read.
std::optional<std::string> readFileIfPresent(const std::filesystem::path &file) {
    try {
        return readFile(file);
    } catch (const std::system_error &error) {
        if (error.code() == std::errc::no_such_file_or_directory) return std::nullopt;

        throw;
    }
}

// The Changelog with section added. Throws FileError.
FileUpdate changelogUpdate(const Project &project, std::string_view section) {
    const std::filesystem::path file = project.root / kChangelogFileName;

    try {
        const std::optional<std::string> before = readFileIfPresent(file);
        return {file, before, insertChangelogSection(before, section), writeTarget(file)};
    } catch (const std::system_error &error) {
        throw FileError(file, error);
    }
}

// The Project file with pending's Version and recorded Versions. Throws
// FileError, and ProjectError when the file no longer holds one of those.
FileUpdate projectFileUpdate(const Project &project, const PendingVersion &pending) {
    std::map<std::string, std::string> recorded_versions;
    for (const BundledVersion &bundled : pending.raised) {
        recorded_versions[bundled.name] = bundled.current;
    }

    try {
        const std::string before = readFile(project.file);
        return {project.file, before, withVersion(before, pending.version, recorded_versions), writeTarget(project.file)};
    } catch (const std::system_error &error) {
        throw FileError(project.file, error);
    }
}

// Writes update's new content. Throws FileError.
void writeUpdate(const FileUpdate &update, const FileWriter &write_file) {
    try {
        write_file(update.file, update.after);
    } catch (const std::system_error &error) {
        throw FileError(update.file, error);
    }
}

void reportNotRestored(const FileUpdate &update, std::string_view reason, std::ostream &err) {
    err << "notch: cannot restore " << update.file.string() << ": " << reason << '\n';
}

// Undoes a written update: puts the earlier content back, or removes a file
// that didn't exist. Prints a failure to err.
void restoreContent(const FileUpdate &update, const FileWriter &write_file, std::ostream &err) {
    try {
        if (update.before) {
            write_file(update.file, *update.before);
        } else {
            // The target, so that a symlink stays.
            std::filesystem::remove(update.target);
        }
    } catch (const std::system_error &error) {
        reportNotRestored(update, error.code().message(), err);
    }
}

// Prints what git wrote, ended with a newline, and then the failure itself,
// after prefix.
void reportGitFailure(const GitError &error, std::string_view prefix, std::ostream &err) {
    err << error.output();
    if (!error.output().empty() && !error.output().ends_with('\n')) {
        err << '\n';
    }

    err << prefix << error.what() << '\n';
}

}  // namespace

std::optional<std::string> releaseRefusal(const std::filesystem::path &git, const std::filesystem::path &root) {
    if (isShallowClone(git, root)) return "this is a shallow clone; fetch the full history and tags first";
    if (!headIsOnBranch(git, root)) return "HEAD is not on a branch";
    if (hasUncommittedChanges(git, root)) return "tracked files have uncommitted changes";

    return std::nullopt;
}

std::optional<PendingVersion> workOutVersion(const std::filesystem::path &git, const Project &project,
                                             std::span<const BundledVersion> bundled, std::string_view date,
                                             bool report_skipped, std::string_view prefix, std::ostream &err) {
    const History history = readHistory(git, project);
    if (!history.since) {
        warnAboutMissingTag(git, project, prefix, err);
    }

    std::vector<ConventionalCommit> commits = parseCommits(history.commits, report_skipped, prefix, err);
    std::vector<BundledVersion> raised = raisedVersions(bundled, prefix, err);
    const Bump bump = std::max(highestBump(commits), highestBump(raised));
    if (bump == Bump::kNone) {
        err << prefix << "no releasable commits since " << history.since.value_or("the first commit") << '\n';
        return std::nullopt;
    }

    const std::string version = nextVersion(project.version, bump);
    const std::string section = changelogSection(version, date, commits, raised);

    return PendingVersion{version, bump, versionTag(project.tag_pattern, version), section, std::move(commits), std::move(raised)};
}

std::vector<FileUpdate> fileUpdates(const Project &project, const PendingVersion &pending) {
    return {changelogUpdate(project, pending.section), projectFileUpdate(project, pending)};
}

int writeUpdates(std::span<const FileUpdate> updates, WriteFailure on_failure, const FileWriter &write_file,
                 std::ostream &err) {
    std::size_t written = 0;

    try {
        for (const FileUpdate &update : updates) {
            writeUpdate(update, write_file);
            ++written;
        }
    } catch (const FileError &error) {
        err << "notch: " << error.what() << '\n';
        for (const FileUpdate &update : updates.first(written)) {
            if (on_failure == WriteFailure::kRestore) {
                restoreContent(update, write_file, err);
            } else {
                err << "notch: " << update.file.string() << " was already written\n";
            }
        }
        return kExitWrite;
    }

    return kExitOk;
}

std::optional<std::string> commitUpdates(const ReleaseRepository &repository, std::span<const FileUpdate> updates,
                                         const std::string &message, const FileWriter &write_file, std::ostream &out,
                                         std::ostream &err) {
    std::vector<std::filesystem::path> files;
    for (const FileUpdate &update : updates) {
        files.push_back(update.target);
    }

    std::string commit;
    try {
        commit = commitFiles(repository.git, repository.folder, files, message);
    } catch (const GitError &error) {
        reportGitFailure(error, repository.prefix, err);
        for (const FileUpdate &update : updates) {
            restoreContent(update, write_file, err);
            try {
                restoreIndexEntry(repository.git, repository.folder, update.target);
            } catch (const GitError &index_error) {
                reportNotRestored(update, index_error.what(), err);
            }
        }
        return std::nullopt;
    }

    out << "committed " << commit.substr(0, kShortHashLength) << ' ' << firstLine(message) << '\n';
    return commit;
}

std::size_t createTags(const ReleaseRepository &repository, std::span<const std::string> tags,
                       const std::string &commit, std::ostream &out, std::ostream &err) {
    std::size_t created = 0;

    try {
        for (const std::string &tag : tags) {
            createTag(repository.git, repository.folder, tag, tag, commit);
            out << "tagged " << tag << '\n';
            ++created;
        }
    } catch (const GitError &error) {
        reportGitFailure(error, repository.prefix, err);
        for (const std::string &tag : tags.subspan(created)) {
            err << "notch: " << tag << " is committed but not tagged; finish with: " << repository.git_command
                << " tag -a " << tag << " -m " << tag << ' ' << commit << '\n';
        }
    }

    return created;
}

}  // namespace notch
