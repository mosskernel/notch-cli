#ifndef NOTCH_CHOSEN_VERSIONS_H_
#define NOTCH_CHOSEN_VERSIONS_H_

// Internal to notch_core: step 4 of a Workspace run, which works out the new
// Version of each chosen Project with the relationships between Projects taken
// into account. runWorkspaceVersion and, for a Project in a Workspace, runVersion
// share it.

#include <filesystem>
#include <ostream>
#include <span>
#include <string_view>
#include <vector>

#include "notch/project.h"
#include "notch/version_steps.h"
#include "notch/workspace.h"

namespace notch {

// How a line about one chosen Project starts. Notices about two Projects start
// with "notch: " in both styles, since they name both.
enum class MessageStyle {
    kPlain,  // "notch: ": plain `notch version`
    kNamed,  // "notch: <project>: ": a Workspace run
};

// A chosen Project that has something to release.
struct ChosenVersion {
    const Project *project;  // into the Workspace's projects
    PendingVersion pending;
};

// What workOutChosenVersions found.
struct ChosenVersions {
    int exit_code;                        // kExitOk, kExitNothingToRelease or kExitGit, which are in cli.h
    std::vector<ChosenVersion> versions;  // in Member order; empty unless exit_code is kExitOk, and then at least one
};

// Works out the new Version of each chosen Project, and prints the lines of step 4
// to err. Writes no file, and doesn't check whether a new tag exists.
//
// workspace is as loadWorkspace returns it: every entry of bundles and uses names
// one of its Projects, and no Projects bundle each other. The result points into
// it. chosen point into workspace.projects, in Member order, each once, and none is
// private. git is what findGit returned. date and report_skipped are as for
// workOutVersion, and style chooses its prefix.
//
// The current Version of a Project is its new one when this run gives it one, and
// the one in its Project file otherwise, so always the latter for a Project that
// isn't chosen or for which git fails. Each chosen Project is worked out with
// workOutVersion, after every chosen Project that it bundles, directly or through
// a chain, so that a Bump travels through the chain. bundled then holds an entry
// for each of its bundles, chosen or not, with the recorded and the current
// Version. A chosen Project without anything to release is left out of versions.
// No other Project gets a new Version.
//
// Prints first the lines of each chosen Project, those of one Project together, in
// Member order whatever the order they were worked out in: what workOutVersion
// prints and, when git failed for it, "<what()>" of the GitError after the prefix
// of style. A GitError is not thrown, and the other Projects are still worked out.
//
// When git failed for a chosen Project, prints nothing more and returns kExitGit.
// Otherwise prints the notices, one line for each pair of <project> and <name>, in
// this order. Each kind goes by the Member order of <project>, then by <name>. A private
// Project can be the <project> of the third kind, but never the <name> of any:
//
//  1. For a chosen <project> that bundles <name>, directly or through a chain of
//     chosen or unchosen Projects, when <name> isn't chosen and has something to
//     release: "notch: <name> is bundled by <project> and has something to
//     release; run: notch version <name>". <name> has something to release when
//     workOutVersion, given the current Versions of this run, returns a Version
//     for it; nothing it prints is shown. When it throws a GitError, that
//     notice is left out and the exit code doesn't change.
//  2. For a <project> that isn't chosen and itself bundles a chosen <name>, when
//     its recorded Version is lower than <name>'s current one by compareVersions:
//     "notch: <project> still bundles <name> <recorded>; run: notch version
//     <project>".
//  3. For a <project> that uses <name>, when either is chosen and the declared
//     major Version differs from majorVersion of <name>'s current Version, higher
//     or lower: "notch: warning: <project> uses <name> <declared>, but <name> is at
//     <version>; once <project> works with it, set <name> = "<major>" in its
//     [project.uses]", with <version> the current Version and <major> its major
//     number.
//
// The notices never change the exit code, and are also printed when it is
// kExitNothingToRelease, which is returned when versions would be empty.
ChosenVersions workOutChosenVersions(const std::filesystem::path &git, const Workspace &workspace,
                                     std::span<const Project *const> chosen, std::string_view date,
                                     bool report_skipped, MessageStyle style, std::ostream &err);

}  // namespace notch

#endif  // NOTCH_CHOSEN_VERSIONS_H_
