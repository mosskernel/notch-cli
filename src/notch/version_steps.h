#ifndef NOTCH_VERSION_STEPS_H_
#define NOTCH_VERSION_STEPS_H_

// Internal to notch_core: the steps of `notch version` that runVersion and
// runWorkspaceVersion share, from the release checks to the Version tags.
//
// In every function, git is what findGit returned. Results go to out and
// problems to err. prefix starts the messages it is given for: "notch: ", or
// "notch: <name>: " when a message has to say which Project or repository it is
// about.

#include <cstddef>
#include <filesystem>
#include <optional>
#include <ostream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "notch/project.h"
#include "notch/version_command.h"
#include "notch/versioning.h"

namespace notch {

// The number of characters of a hash that messages show.
constexpr std::size_t kShortHashLength = 7;

// Why the repository that root is in isn't fit for a Release, or std::nullopt
// when it is. The reason is the first of these that applies:
// - "this is a shallow clone; fetch the full history and tags first"
// - "HEAD is not on a branch"
// - "tracked files have uncommitted changes", for staged or unstaged changes to
//   a tracked file anywhere in the repository
//
// root must be in a work tree. Prints nothing. Throws GitError.
std::optional<std::string> releaseRefusal(const std::filesystem::path &git, const std::filesystem::path &root);

// What a Project that has something to release is about to get.
struct PendingVersion {
    std::string version;  // the new Version

    // The level asked for, never kNone. It isn't always the difference between the
    // two Versions: 1.0.0-rc.1 with a fix gives 1.0.0 and kPatch.
    Bump bump;

    std::string tag;      // its Version tag, from the Project's Tag pattern
    std::string section;  // its Changelog section

    // The Conventional Commits that section lists, newest first, also those that ask
    // for no Bump. Commits that aren't Conventional Commits are left out. May be
    // empty, when only bundled Projects ask for a Bump.
    std::vector<ConventionalCommit> commits;

    // The bundled Projects whose recorded Version is lower than their current one,
    // by compareVersions, sorted by name. The Project file gets current as the
    // recorded Version of each, and section names them. May be empty.
    std::vector<BundledVersion> raised;
};

// Works out project's next Version from two things: the commits since its Version
// tag that change a path under its root, without those of nested Projects that aren't
// private, and the Projects it bundles. Every commit counts when the Version tag names no commit.
// date is the Changelog section's date, as YYYY-MM-DD. Writes no file.
//
// bundled holds every Project that project bundles, sorted by name, also those
// whose recorded Version is equal to the current one or ahead of it. The caller
// has worked out each one's current Version. It is empty when project bundles
// none, and when there is no Workspace to look them up in; project.bundles itself
// is not read.
//
// The Bump is the highest level that a commit asks for, by bumpFor, or a bundled
// Project, by bumpBetween its recorded and its current Version. The section lists
// the commits and the raised ones.
//
// Returns std::nullopt when neither a commit nor a bundled Project asks for a
// Bump. Prints to err, in this order, each line starting with prefix:
//
//  1. When the Tag pattern isn't v{version}, its tag for the current Version
//     names no commit and v<Version> does, the missing tag warning: "warning: no
//     tag <tag>, but v<Version> exists; counting every commit" and "if v<Version>
//     is this project's tag, create the missing one first: git tag <tag>
//     "v<Version>^{commit}"", each on one line.
//  2. With report_skipped, "skipping <hash7>: not a Conventional Commit: <first
//     line>" for each commit that doesn't parse. Without it, such commits are
//     skipped silently.
//  3. By name, one line for each of bundled whose recorded Version differs from
//     the current one by compareVersions: "bundles <name> <recorded> ->
//     <current>" when it is lower, which makes it one of raised, and "warning:
//     records <name> <recorded>, but <name> is at <current>" when it is ahead.
//     One that is ahead asks for no Bump and is never raised.
//  4. When it returns std::nullopt, "no releasable commits since <tag>", or
//     "... since the first commit" when the Version tag names no commit.
//
// Doesn't check whether the new tag exists. Throws GitError when a git command
// fails, also when project.root is in no repository or in one without commits.
std::optional<PendingVersion> workOutVersion(const std::filesystem::path &git, const Project &project,
                                             std::span<const BundledVersion> bundled, std::string_view date,
                                             bool report_skipped, std::string_view prefix, std::ostream &err);

// One of the two files of a Project that get the new Version.
struct FileUpdate {
    std::filesystem::path file;         // as messages name it
    std::optional<std::string> before;  // the content; std::nullopt when the file doesn't exist
    std::string after;                  // the new content
    std::filesystem::path target;       // the file that is really written, with symlinks followed
};

// Thrown when a file can't be read or written. what() is the message for the
// user, "cannot write <path>: <reason>", without the "notch: " prefix.
class FileError : public std::runtime_error {
public:
    // file is the path to name, and error's code().message() the reason.
    FileError(const std::filesystem::path &file, const std::system_error &error)
        : std::runtime_error("cannot write " + file.string() + ": " + error.code().message()) {}
};

// The updates that give project its pending Version: the Changelog with the
// section added, then the Project file with the new Version and, for each of
// pending.raised, its current Version as the recorded one. A missing Changelog is
// created. Reads both files and writes nothing.
//
// Throws FileError when a file can't be read, and ProjectError, as withVersion
// does, when the Project file no longer holds a Version or one of the recorded
// Versions to change.
std::vector<FileUpdate> fileUpdates(const Project &project, const PendingVersion &pending);

// What writeUpdates does with the files it has written when a later one fails.
enum class WriteFailure {
    kNameWritten,  // name each on err and leave it: runVersion without release
    kRestore,      // restore each: every other run
};

// Writes updates with write_file, in order. When one fails, prints "notch:
// cannot write <path>: <reason>" to err and writes no more. The ones already
// written are then handled in order: kNameWritten prints "notch: <path> was
// already written" for each, and kRestore restores each.
//
// Restoring gives a file its exact earlier content back through write_file, and
// removes one that didn't exist; when that was a symlink, the file it leads to
// is removed and the link stays. Every file is attempted. One that can't be
// restored prints "notch: cannot restore <path>: <reason>" to err.
//
// Returns kExitOk or kExitWrite, which are in cli.h.
int writeUpdates(std::span<const FileUpdate> updates, WriteFailure on_failure, const FileWriter &write_file,
                 std::ostream &err);

// The repository a Release is made in, and how messages name it.
struct ReleaseRepository {
    std::filesystem::path git;     // what findGit returned
    std::filesystem::path folder;  // where git runs: the Project root, or the top folder of the work tree
    std::string prefix;            // of the line for a failed git command: "notch: " or "notch: <top folder>: "
    std::string git_command;       // starts the finishing command: git, or git -C "<top folder>"
};

// Commits exactly the files of updates, each at its target, with message, and
// prints "committed <hash7> <first line of message>" to out. The updates must
// have been written, and message is what releaseCommitMessage returned. out may
// discard what it gets, as std::ostream(nullptr) does; then nothing is printed to
// it, and everything else stays the same.
//
// Returns the commit's full hash. When git fails, prints the GitError's output()
// unchanged, ended with a newline when it isn't empty and has none, then
// "<prefix><what()>" to err. It then restores every file, as writeUpdates does,
// and its index entry, and returns std::nullopt. A content or index entry that
// can't be restored prints "notch: cannot restore <path>: <reason>". A file
// outside the repository has no index entry to put back.
std::optional<std::string> commitUpdates(const ReleaseRepository &repository, std::span<const FileUpdate> updates,
                                         const std::string &message, const FileWriter &write_file, std::ostream &out,
                                         std::ostream &err);

// Creates tags on commit, a full hash, in order: annotated tags, each with its
// own name as message. Prints "tagged <tag>" to out for each. out may discard
// what it gets, as for commitUpdates.
//
// Stops at the first tag that fails. It prints that GitError to err as
// commitUpdates does, and then, for that tag and each one after it, "notch: <tag>
// is committed but not tagged; finish with: <git_command> tag -a <tag> -m <tag>
// <commit>", without the repository's prefix. The commit and the tags made so far
// stay. Returns how many tags were created, which is tags.size() on success.
std::size_t createTags(const ReleaseRepository &repository, std::span<const std::string> tags,
                       const std::string &commit, std::ostream &out, std::ostream &err);

}  // namespace notch

#endif  // NOTCH_VERSION_STEPS_H_
