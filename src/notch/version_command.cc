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

// Starts every message on err.
constexpr std::string_view kPrefix = "notch: ";

// Prints why a Release is refused. Returns the exit code.
int refuseRelease(std::string_view reason, std::ostream &err) {
    err << kPrefix << "cannot release: " << reason << '\n';
    return kExitReleaseRefused;
}

// What workOutNextVersion found. pending is set exactly when exit_code is kExitOk.
struct WorkedOutVersion {
    int exit_code;
    std::optional<PendingVersion> pending;
};

// Works out project's next Version: as step 4 of a Workspace run that chooses only
// project, or, when workspace is nullptr, from its commits alone. Only the latter
// throws GitError; the former prints it.
WorkedOutVersion workOutNextVersion(const std::filesystem::path &git, const Project &project, const Workspace *workspace,
                                    std::string_view date, bool report_skipped, std::ostream &err) {
    if (workspace == nullptr) {
        std::optional<PendingVersion> pending = workOutVersion(git, project, {}, date, report_skipped, kPrefix, err);
        const int exit_code = pending ? kExitOk : kExitNothingToRelease;

        return {exit_code, std::move(pending)};
    }

    const Project *const chosen = &project;
    ChosenVersions result = workOutChosenVersions(git, *workspace, std::span(&chosen, 1), date, report_skipped, MessageStyle::kPlain, err);
    if (result.exit_code != kExitOk) return {result.exit_code, std::nullopt};

    return {kExitOk, std::move(result.versions.front().pending)};
}

// The steps of runVersion, as VersionRun describes them: out gets the text. Throws
// GitError when a git command fails before project is in report. A later failure is
// printed here, so that the document still tells what was done.
int runVersionSteps(const Project &project, const Workspace *workspace, const VersionOptions &options,
                    std::string_view date, const FileWriter &write_file, VersionReport &report, std::ostream &out,
                    std::ostream &err) {
    const std::filesystem::path git = findGit();
    requireWorkTree(git, project.root);
    requireCommits(git, project.root);

    if (options.release) {
        const std::optional<std::string> refusal = releaseRefusal(git, project.root);
        if (refusal) return refuseRelease(*refusal, err);
    }

    const auto [step_exit_code, pending] = workOutNextVersion(git, project, workspace, date, options.dry_run, err);
    if (step_exit_code != kExitOk) return step_exit_code;
    if (options.release && tagExists(git, project.root, pending->tag)) return refuseRelease("tag " + pending->tag + " already exists", err);

    const std::span<const std::string> tags(&pending->tag, 1);

    ReportedProject &reported = report.projects.emplace_back(reportedProject(project, *pending));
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
    reported.release_commit = commitUpdates(repository, updates, releaseCommitMessage(tags), write_file, out, err);
    if (!reported.release_commit) return kExitGit;

    reported.tagged = createTags(repository, tags, *reported.release_commit, out, err) == tags.size();
    return reported.tagged ? kExitOk : kExitGit;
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

int runVersion(const Project &project, const Workspace *workspace, const VersionOptions &options,
               std::string_view date, const FileWriter &write_file, std::ostream &out, std::ostream &err) {
    try {
        return runWithReport(options, out, [&](VersionReport &report, std::ostream &text_out) {
            return runVersionSteps(project, workspace, options, date, write_file, report, text_out, err);
        });
    } catch (const GitError &error) {
        err << kPrefix << error.what() << '\n';
        return kExitGit;
    }
}

}  // namespace notch
