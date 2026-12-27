#include "notch/version_command.h"

#include <time.h>

#include <array>
#include <filesystem>
#include <optional>
#include <ostream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "notch/cli.h"
#include "notch/git.h"
#include "notch/project.h"
#include "notch/version_steps.h"
#include "notch/versioning.h"

namespace notch {
namespace {

// Starts every message on err.
constexpr std::string_view kPrefix = "notch: ";

// Prints why a Release is refused. Returns the exit code.
int refuseRelease(std::string_view reason, std::ostream &err) {
    err << kPrefix << "cannot release: " << reason << '\n';
    return kExitReleaseRefused;
}

// runVersion, but throws GitError when a git command fails before the first
// write.
int runVersionSteps(const Project &project, const VersionOptions &options, std::string_view date,
                    const FileWriter &write_file, std::ostream &out, std::ostream &err) {
    const std::filesystem::path git = findGit();
    requireWorkTree(git, project.root);
    requireCommits(git, project.root);

    if (options.release) {
        const std::optional<std::string> refusal = releaseRefusal(git, project.root);
        if (refusal) return refuseRelease(*refusal, err);
    }

    const std::optional<PendingVersion> pending = workOutVersion(git, project, {}, date, options.dry_run, kPrefix, err);
    if (!pending) return kExitNothingToRelease;
    if (options.release && tagExists(git, project.root, pending->tag)) return refuseRelease("tag " + pending->tag + " already exists", err);

    const std::span<const std::string> tags(&pending->tag, 1);

    out << project.version << " -> " << pending->version << '\n';
    if (options.dry_run) {
        out << '\n'
            << pending->section;
        if (options.release) {
            out << "would commit " << releaseCommitMessage(tags) << '\n'
                << "would tag " << pending->tag << '\n';
        }
        return kExitOk;
    }

    std::vector<FileUpdate> updates;
    try {
        updates = fileUpdates(project, *pending);
    } catch (const ProjectError &error) {
        for (const Diagnostic &diagnostic : error.diagnostics()) {
            err << formatDiagnostic(diagnostic) << '\n';
        }
        return kExitProject;
    } catch (const FileError &error) {
        err << kPrefix << error.what() << '\n';
        return kExitWrite;
    }

    const WriteFailure on_failure = options.release ? WriteFailure::kRestore : WriteFailure::kNameWritten;
    const int exit_code = writeUpdates(updates, on_failure, write_file, err);
    if (exit_code != kExitOk || !options.release) return exit_code;

    const ReleaseRepository repository{git, project.root, std::string(kPrefix), "git"};
    const std::optional<std::string> commit = commitUpdates(repository, updates, releaseCommitMessage(tags), write_file, out, err);
    if (!commit) return kExitGit;

    return createTags(repository, tags, *commit, out, err) == tags.size() ? kExitOk : kExitGit;
}

}  // namespace

std::string localDate() {
    const time_t now = time(nullptr);
    tm local{};
#ifdef _WIN32
    const bool converted = localtime_s(&local, &now) == 0;
#else
    // localtime_r, unlike localtime, need not read the time zone itself.
    tzset();
    const bool converted = localtime_r(&now, &local) != nullptr;
#endif
    if (!converted) throw std::runtime_error("cannot read the local time");

    std::array<char, 32> date{};
    const std::size_t length = strftime(date.data(), date.size(), "%Y-%m-%d", &local);
    if (length == 0) throw std::runtime_error("cannot read the local time");

    return std::string(date.data(), length);
}

int runVersion(const Project &project, const VersionOptions &options, std::string_view date,
               const FileWriter &write_file, std::ostream &out, std::ostream &err) {
    try {
        return runVersionSteps(project, options, date, write_file, out, err);
    } catch (const GitError &error) {
        err << kPrefix << error.what() << '\n';
        return kExitGit;
    }
}

}  // namespace notch
