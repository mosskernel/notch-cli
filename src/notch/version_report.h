#ifndef NOTCH_VERSION_REPORT_H_
#define NOTCH_VERSION_REPORT_H_

// Internal to notch_core: what a run of `notch version` did, and the JSON document
// that --json prints of it. runVersion and runWorkspaceVersion both fill a
// VersionReport, through runWithReport.

#include <functional>
#include <optional>
#include <ostream>
#include <string>
#include <vector>

#include "notch/project.h"
#include "notch/version_command.h"
#include "notch/version_steps.h"

namespace notch {

// One Project that gets a new Version. Holds copies, so it may outlive the Project
// it was made from.
struct ReportedProject {
    std::string name;  // the Project's name

    // The Project root, as reportedProject gives it: relative to the current folder,
    // with "/" between folders, or absolute.
    std::string folder;

    std::string previous_version;  // the Version before this run
    PendingVersion pending;        // the new Version and what it is made of
    bool is_main = false;          // whether the Project file has main = true

    // The full hash of the release commit that this run made for the Project;
    // std::nullopt as long as there is none. The Projects of one repository have
    // the same.
    std::optional<std::string> release_commit;

    // Whether this run created the Version tag pending.tag. Never true without a
    // release_commit. A release_commit without it means committed but not tagged.
    bool tagged = false;
};

// The result of one run of `notch version`.
struct VersionReport {
    // Each Project that gets a new Version, in Member order; at most one for
    // runVersion. Projects with nothing to release are left out.
    std::vector<ReportedProject> projects;
};

// The entry for project, which gets pending, before any Release: release_commit is
// std::nullopt and tagged is false. name, previous_version and is_main are project's
// name, version and is_main, so call it with the Project as it was loaded.
//
// folder is project.root relative to the current folder at the time of the call,
// in UTF-8 and with "/" between folders on every platform: "." when they are the
// same folder, "libs/core" for one below the current folder, ".." and "../core"
// for one above and beside it. Symlinks are resolved on both sides, so a root that
// is reached through a symlink gives the folder that the link leads to. It is the
// absolute path of the root, also with "/" and with symlinks resolved where that is
// possible, when no relative path exists, as between Windows drives, or when the
// current folder can't be read. Neither of those throws.
//
// project.root must be absolute, as loadProject makes it.
ReportedProject reportedProject(const Project &project, const PendingVersion &pending);

// Prints report to out as one JSON document: a single line in UTF-8, without
// spaces between tokens, ended with "\n". Without Projects that is
// {"projects":[]}. Otherwise projects holds an object for each of
// report.projects, in the same order, with every one of these keys, in this order:
//
// - "name", "folder", "previous_version": strings, the members with those names
// - "version": string, pending.version
// - "bump": string, "major", "minor" or "patch", for pending.bump
// - "tag": string, pending.tag, whether or not the run created it
// - "main": boolean, is_main
// - "changelog": string, pending.section
// - "commits": array, an object for each of pending.commits, in the same order;
//   may be empty. Its keys are "hash", "type", "scope", "subject", "breaking" and
//   "breaking_note": the members with those names, all strings but breaking, a
//   boolean. scope and breaking_note are null when the member is empty.
// - "bundles": array, an object for each of pending.raised, in the same order; may
//   be empty. Its keys are the strings "name", "previous_version", which is
//   recorded, and "version", which is current.
// - "release_commit": string, or null when it is std::nullopt
// - "tagged": boolean
//
// In strings, '"' and '\' get a backslash. Control characters below U+0020 are
// written as \b, \t, \n, \f and \r, and the others as \u and four lowercase
// hexadecimal digits, such as \u001b. Every other character is kept as it is, also
// "/", DEL and characters outside ASCII. Text need not be valid UTF-8: each byte
// that isn't part of a valid UTF-8 sequence becomes one U+FFFD. Overlong forms,
// surrogates and code points above U+10FFFF are not valid, and neither is a
// sequence that is cut off.
//
// Throws std::invalid_argument, and prints nothing, when a pending.bump is
// Bump::kNone.
void printVersionReport(const VersionReport &report, std::ostream &out);

// The steps of a run of `notch version`, called once by runWithReport with an empty
// report. They return the exit code, one of those in cli.h.
//
// They print to text_out what the run prints to out without --json, and to nothing
// else but err, which they bring themselves. What they do and print must not depend
// on --json. They add every Project that gets a new Version to report, in Member
// order, where the text output has its "<old> -> <new>" lines: after every check,
// before reading a Changelog and before the first write, also in a dry run. With
// release they then set release_commit of each Project once its commit is made, and
// tagged once its tag is created.
using VersionRun = std::function<int(VersionReport &report, std::ostream &text_out)>;

// Calls steps once and returns its exit code, unchanged.
//
// Without options.json, text_out is out itself, and nothing else is printed.
//
// With options.json, text_out discards everything it gets, as std::ostream(nullptr)
// does. After steps returns, prints the report to out with printVersionReport when
// one of these holds, and nothing otherwise:
// - the exit code is kExitOk, also of a dry run;
// - the exit code is kExitNothingToRelease; steps has then added no Project, so
//   this is {"projects":[]};
// - options.release is set and report has a Project, whatever the exit code: a
//   Release that failed while reading, writing, committing or tagging, with what
//   was done until then.
//
// An exception from steps is passed on, and no document is printed.
int runWithReport(const VersionOptions &options, std::ostream &out, const VersionRun &steps);

}  // namespace notch

#endif  // NOTCH_VERSION_REPORT_H_
