#ifndef NOTCH_VERSION_COMMAND_H_
#define NOTCH_VERSION_COMMAND_H_

#include <filesystem>
#include <functional>
#include <ostream>
#include <span>
#include <string>
#include <string_view>

#include "notch/project.h"
#include "notch/workspace.h"

namespace notch {

// The Changelog's file name, in the Project root.
constexpr std::string_view kChangelogFileName = "CHANGELOG.md";

// Makes content the whole content of file, or throws std::system_error, whose
// code().message() is the reason, and leaves file as it was. notch uses
// writeFileAtomically; tests can pass a fake that throws.
using FileWriter = std::function<void(const std::filesystem::path &file, std::string_view content)>;

// Today's date in the local time zone, as YYYY-MM-DD. Throws
// std::runtime_error when the local time can't be read.
std::string localDate();

// What `notch version` was asked to do.
struct VersionOptions {
    bool dry_run = false;  // print what would happen and change nothing
    bool release = false;  // also commit and tag
    bool json = false;     // print the result as one JSON document instead of text
};

// Runs `notch version` for a loaded Project: works out the next Version from
// the commits since the Version tag and the Projects it bundles, then writes it to
// project.file, with the recorded Versions that it raises, and its section to the
// Changelog in project.root. project is never private. With options.release, also
// commits those two files and puts the new Version tag on that commit; without it,
// never commits or tags.
//
// workspace is the loaded Workspace whose relationships count, or nullptr when
// there is none; then project.bundles and project.uses are not looked at: only
// commits count and the recorded Versions stay as they are. When it isn't nullptr,
// project must be one of the objects in workspace->projects, not a copy. The
// Version, notices and warnings are then those of runWorkspaceVersion with only
// this Project chosen, but its Tag patterns check isn't made, and the lines about
// this Project don't name it. Finding and loading the Workspace, and warning that
// there is none, is for the caller.
//
// date is the section's date, as YYYY-MM-DD. Results go to out and problems
// to err, each problem as "notch: <message>". <hash7> is the first 7
// characters of a hash. <tag> is the Version tag of the current Version and
// <new tag> that of the new one, both versionTag of project.tag_pattern. In
// order, stopping at the first failure:
//
//  1. Checks with git that project.root is in a repository with commits. A
//     GitError in this step or steps 2, 3 and 5 is printed; returns kExitGit.
//  2. With release, prints the first of these that applies and returns
//     kExitReleaseRefused:
//     - in a shallow clone, "notch: cannot release: this is a shallow clone;
//       fetch the full history and tags first";
//     - on a detached HEAD, "notch: cannot release: HEAD is not on a branch";
//     - when a tracked file anywhere in the repository has staged or unstaged
//       changes, "notch: cannot release: tracked files have uncommitted
//       changes".
//  3. Reads the commits that change a path under project.root, without those
//     that change only nested Projects that aren't private. A nested Project is one
//     that nestedProjectFolders finds; one whose file can't be parsed isn't private. When
//     <tag> names no commit, every commit counts; if the Tag pattern isn't
//     v{version} and v<Version> does name one, first prints two lines to err:
//     "notch: warning: no tag <tag>, but v<Version> exists; counting every
//     commit" and "notch: if v<Version> is this project's tag, create the missing
//     one first: git tag <tag> "v<Version>^{commit}"". The warning doesn't change
//     the exit code. With dry_run, then prints "notch: skipping <hash7>: not a
//     Conventional Commit: <first line>" to err for each commit that doesn't
//     parse. Without it, such commits are skipped silently. With a workspace,
//     then compares each bundled Project's recorded Version with the one in its
//     Project file, by name, and prints "notch: bundles <name> <old> -> <new>" to
//     err for one that is lower, and "notch: warning: records <name> <recorded>,
//     but <name> is at <version>" for one that is ahead.
//  4. When no commit and no bundled Project asks for a Bump, prints "notch: no
//     releasable commits since <tag>", or "... since the first commit" when <tag>
//     names no commit, to err. With a workspace, then prints the notices about two
//     Projects that workOutChosenVersions in chosen_versions.h lists, whether or
//     not there is a Bump; they don't change the exit code. Without a Bump,
//     returns kExitNothingToRelease.
//  5. With release, when refs/tags/<new tag> exists, whatever it points at,
//     prints "notch: cannot release: tag <new tag> already exists" and returns
//     kExitReleaseRefused.
//  6. Prints "<old> -> <new>" to out. With dry_run, also prints a blank line
//     and the Changelog section, then with release the lines "would commit
//     chore(release): <new tag>" and "would tag <new tag>", and returns kExitOk
//     without opening the Changelog or calling write_file.
//  7. Reads both files and builds both new contents, then calls write_file for
//     the Changelog first and project.file second. A missing Changelog is
//     created. When a file can't be read or written, prints "notch: cannot
//     write <path>: <reason>" and returns kExitWrite. If the Changelog was
//     written by then, that line is followed by "notch: <path> was already
//     written" without release; with release, the Changelog is restored
//     instead. When the Project file no longer holds a Version, or a recorded
//     Version to change, prints the diagnostics and returns kExitProject;
//     nothing is written then.
//  8. Without release, returns kExitOk. With release, commits exactly the two
//     files, each at its writeTarget, with releaseCommitMessage as message, and
//     prints "committed <hash7> chore(release): <new tag>" to out. When that
//     fails, prints the GitError's output() unchanged, ended with a newline
//     when it isn't empty and has none, then "notch: <what()>", restores both
//     files and their index entries, and returns kExitGit.
//  9. Puts the annotated tag <new tag>, with its own name as message, on that
//     commit, prints "tagged <new tag>" to out and returns kExitOk. When that
//     fails, prints the GitError as in step 8, then "notch: <new tag> is
//     committed but not tagged; finish with: git tag -a <new tag> -m <new tag>
//     <full hash>", and returns kExitGit. The commit and both files stay.
//
// Restoring gives a file that was written its exact earlier content back
// through write_file, and removes a Changelog that didn't exist; when the
// Changelog is a symlink, the file it leads to is removed and the link stays.
// Only step 8 touches the index, and a file outside the repository has no
// index entry to put back. Everything is attempted, even after a failure. Each
// content or index entry that can't be restored prints "notch: cannot restore
// <path>: <reason>" to err, and the exit code stays that of the original
// failure.
//
// With options.json, the run does the same, prints the same to err and returns the
// same exit code, but none of the text above goes to out. Instead, one JSON
// document, as printVersionReport in version_report.h prints it, goes to out once,
// at the end:
//
//  - When the run returns kExitOk, also with dry_run: the document with this
//    Project.
//  - When it returns kExitNothingToRelease: {"projects":[]}.
//  - With release, when step 7, 8 or 9 fails, so with kExitProject, kExitWrite or
//    kExitGit: the document with this Project and what was done. release_commit is
//    the full hash once step 8 has made the commit and null before that, and tagged
//    is true once step 9 has created the tag.
//  - When it fails in any other way, also in step 7 without release: nothing.
//
// Without release, and with dry_run, release_commit is null and tagged is false.
//
// The exit codes are in cli.h.
int runVersion(const Project &project, const Workspace *workspace, const VersionOptions &options,
               std::string_view date, const FileWriter &write_file, std::ostream &out, std::ostream &err);

// Runs `notch version --all` or `notch version <project>...`: versions each
// chosen Project from its own commits and the Projects it bundles, and with
// options.release releases them, in one commit per repository that carries a
// Version tag for each.
//
// workspace is a loaded Workspace. chosen point into workspace.projects, in
// Member order, each once, and none is private. date, options, write_file, out and err
// are as for runVersion, and so are the messages, except that one about a Project
// starts with "notch: <project>: ". Two Projects are in the same repository when
// workTreeTop gives the same folder for both; that is <top folder> below. When chosen
// is empty, prints "notch: the workspace has no projects" when workspace has no Members
// and "notch: every project of the workspace is private" otherwise, and returns
// kExitNothingToRelease, before it looks for git. When git is missing, prints "notch:
// git not found on PATH" and returns kExitGit.
//
// Then, in order. Steps 1 to 5 write nothing. Each reports every problem it
// finds before the run stops with the exit code of the first one printed:
//
//  1. Checks all Members in the repositories of the chosen Projects, chosen or
//     not, passing over any Member whose work tree git can't find. First compares
//     their Tag patterns, as text; each later Member is reported with the first
//     one in its repository that has its pattern, in Member order: "notch:
//     projects '<first>' and '<later>' share the tag pattern '<pattern>' in one
//     repository; set tag in notch.toml", kExitProject. A private Member doesn't
//     count here, and git isn't asked about it. Then checks that no two Members
//     in one repository have main = true, in Member order, reporting each later
//     one against the first: "notch: projects '<first>' and '<other>' are both
//     marked as main in one repository; remove main from one notch.toml",
//     kExitProject. All problems with Tag patterns come before any problem with
//     two Main Projects.
//  2. Checks that each chosen Project is in a repository with commits: "notch:
//     <project>: <reason>", kExitGit.
//  3. With release, checks each repository of a chosen Project once: "notch:
//     cannot release in <top folder>: <reason>", with the reason of
//     releaseRefusal, kExitReleaseRefused. A GitError is "notch: <top folder>:
//     <what()>", kExitGit.
//  4. Works out each new Version, bundled Projects before their bundlers, as
//     workOutChosenVersions in chosen_versions.h does. Prints for each Project, in
//     Member order: the missing tag warning, skipped commits with dry_run,
//     "notch: <project>: bundles <name> <old> -> <new>" for each recorded Version
//     that is raised, "notch: <project>: warning: records <name> <recorded>, but
//     <name> is at <version>" for each that is ahead, and, when no commit and no
//     bundled Project asks for a Bump, "notch: <project>: no releasable commits
//     since <tag>", or "... since the first commit". Such a Project is left out
//     from here on. A GitError is "notch: <project>: <what()>", kExitGit.
//     Without a GitError, then prints the notices about two Projects. When no
//     Project is left, returns kExitNothingToRelease.
//  5. With release, checks that no new tag exists, whatever it points at:
//     "notch: <project>: cannot release: tag <tag> already exists",
//     kExitReleaseRefused. A GitError is as in step 4.
//  6. Prints "<project>: <old> -> <new>" to out for each Project. With dry_run,
//     a blank line and its Changelog section follow each line. With release too,
//     the output ends with "would commit <subject>" and a "would tag <tag>" line
//     for each tag, per repository in the order of step 8, where <subject> is the
//     first line of the commit message. A dry run then returns kExitOk without
//     opening a Changelog or calling write_file.
//  7. Reads every file of the run and works out its new content before the first
//     write, also with release. When a file can't be read, prints "notch: cannot
//     write <path>: <reason>" and returns kExitWrite; when a Project file no
//     longer holds a Version, or a recorded Version to change, prints "notch:
//     <project>: <message>" for each diagnostic of the ProjectError and returns
//     kExitProject.
//     With release, the summary lines below follow either.
//     Without release, writes each Project's Changelog and then its Project file,
//     and returns kExitOk. When a write fails, prints "notch: cannot write
//     <path>: <reason>", restores every file written in this run and returns
//     kExitWrite.
//  8. With release, handles one repository at a time, in the order given below:
//     writes its files, commits exactly those with releaseCommitMessage of its
//     tags, then puts an annotated tag for each Project, with its own name as
//     message, on that commit. Prints "committed <hash7> <subject>" and a "tagged
//     <tag>" line for each to out. Returns kExitOk when every repository is done.
//
// The order of the repositories in step 8, and of the "would" lines in step 6, puts
// one that holds a bundled Project before one that holds its bundler. Only the
// Projects that get a new Version count. One repository leads to another when such
// a Project in it bundles one in the other. A repository waits for each one that it
// leads to, directly or through others, unless that one also leads back to it. The
// next one is each time the first, by first chosen Member, that waits for none of
// those left. So without relationships between them, and when they bundle from each
// other, the order is that of their first chosen Member. Steps 1 to 3 always
// have that order.
//
// When step 8 fails, later repositories are not touched:
//  - A failed write prints "notch: cannot write <path>: <reason>", restores that
//    repository's files and returns kExitWrite.
//  - A failed commit prints git's output and then "notch: <top folder>:
//    <what()>", restores that repository's files and index entries, and returns
//    kExitGit.
//  - A failed tag leaves the commit and the tags made so far. git's output and
//    error are printed as for a failed commit, then, for that tag and each one still to be made
//    in that repository, "notch: <tag> is committed but not tagged; finish with:
//    git -C "<top folder>" tag -a <tag> -m <tag> <full hash>". Returns kExitGit.
//
// After such a failure, when more than one repository holds a Project that is
// left after step 4, prints the summary lines to err: "notch: released: <tag>,
// <tag>" for the finished tags, and "notch: not released: <project>, <project>"
// for the Projects without a release commit. A line without entries is left out.
//
// Restoring, and what is printed for a file or index entry that can't be
// restored, is as for runVersion; the exit code stays that of the first failure.
//
// With options.json, the run does the same, prints the same to err, summary lines
// included, and returns the same exit code, but none of the text above goes to out.
// Instead, one JSON document, as printVersionReport in version_report.h prints it,
// goes to out once, at the end:
//
//  - When the run returns kExitOk, also with dry_run: the document with each
//    Project that is left after step 4, in Member order.
//  - When it returns kExitNothingToRelease, also when chosen is empty:
//    {"projects":[]}.
//  - With release, when step 7 or 8 fails, so with kExitProject, kExitWrite or
//    kExitGit: the document with the same Projects and what was done. For each
//    Project, release_commit is the full hash of its repository's commit, or null
//    when that wasn't made, and tagged is whether its own tag was created.
//  - When it fails in any other way, also in step 7 without release: nothing.
//
// Without release, and with dry_run, every release_commit is null and every tagged
// is false.
int runWorkspaceVersion(const Workspace &workspace, std::span<const Project *const> chosen,
                        const VersionOptions &options, std::string_view date, const FileWriter &write_file,
                        std::ostream &out, std::ostream &err);

}  // namespace notch

#endif  // NOTCH_VERSION_COMMAND_H_
