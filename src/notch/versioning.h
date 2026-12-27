#ifndef NOTCH_VERSIONING_H_
#define NOTCH_VERSIONING_H_

// Works out the next Version and the Changelog text from commits. Every
// function here is pure: it reads no files, runs no programs and has no
// clock.

#include <compare>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "notch/git.h"

namespace notch {

// The step from one Version to the next. Ordered: a higher level compares
// greater, so the Bump for several commits is the greatest of theirs.
enum class Bump {
    kNone,
    kPatch,
    kMinor,
    kMajor,
};

// A commit whose message follows Conventional Commits 1.0.0.
struct ConventionalCommit {
    std::string hash;           // the full hash, as in Commit
    std::string type;           // lowercase ASCII letters
    std::string scope;          // as written, without parentheses; empty when absent
    std::string subject;        // trimmed, never empty
    bool breaking;              // marked with "!" or a breaking-change footer
    std::string breaking_note;  // the footers' text on one line; empty when absent
};

// Parses commit's message, or returns std::nullopt when its first line is not
// "<type>[(<scope>)][!]: <subject>".
//
// type is one or more ASCII letters in any case. scope is one or more
// characters other than "(", ")" and newline. The colon is followed by at
// least one space, and subject must not be empty once trimmed.
//
// After the first blank line, a line starting with "BREAKING CHANGE: " or
// "BREAKING-CHANGE: " (case-sensitive) marks a breaking change. Its note runs
// to the next blank line, the next footer line or the end of the message,
// with lines joined by one space. A footer line starts with a token,
// "BREAKING CHANGE" or one or more ASCII letters, digits and hyphens,
// followed by ": " or " #". The notes of several breaking footers are joined
// with one space. A trailing "\r" is not part of a line, and a line of only
// whitespace is blank.
std::optional<ConventionalCommit> parseConventionalCommit(const Commit &commit);

// The level commit asks for: kMajor when it is breaking, whatever its type,
// kMinor for feat, kPatch for fix and perf, and kNone for any other type.
Bump bumpFor(const ConventionalCommit &commit);

// The Version that follows version. version must be a valid SemVer string
// without a leading "v", as in Project::version. Numbers of any length work.
//
// Without a prerelease, bump raises its own number and resets the lower ones;
// build metadata is dropped. The rules are the same in 0.x.
//
// A prerelease X.Y.Z-<pre> graduates: its own level is kPatch when Z > 0,
// kMinor when Z = 0 and Y > 0, and kMajor otherwise. When bump is at most
// that level the result is X.Y.Z, otherwise bump applies to X.Y.Z.
//
// Throws std::invalid_argument when bump is kNone.
std::string nextVersion(std::string_view version, Bump bump);

// Compares two Versions by SemVer precedence: less when left comes before right.
// Both must be valid SemVer strings without a leading "v". Numbers of any length
// work.
//
// The major, minor and patch numbers are compared as numbers, in that order.
// When they are equal, a Version with a prerelease comes before the one without.
// Two prereleases are compared by their dot-separated identifiers, from left to
// right: numeric ones as numbers, others by their ASCII characters, and a
// numeric one comes before any other. When all are equal, the one with fewer
// identifiers comes first. Build metadata doesn't count, so 1.0.0+a and 1.0.0+b
// are equivalent.
std::weak_ordering compareVersions(std::string_view left, std::string_view right);

// The level that a bundled Project asks its bundler for, when from is its
// recorded Version and to its current one. Both must be valid SemVer strings
// without a leading "v". Numbers of any length work. The first of these that
// applies:
// - kNone when to isn't later than from by compareVersions, so also when only the
//   build metadata differs;
// - kMajor when to has a higher major number;
// - kMinor when to has a higher minor number;
// - kPatch otherwise: to has a higher patch number, or the same numbers and only
//   a later prerelease, as in 1.0.0-rc.1 -> 1.0.0.
// Prereleases don't change the level of a higher number: 1.4.0 -> 2.0.0-rc.1 is
// kMajor.
Bump bumpBetween(std::string_view from, std::string_view to);

// The major number of version, as text: "2" for "2.0.0-rc.1". version must be a
// valid SemVer string without a leading "v". The result has no leading zero, so
// two major Versions are the same exactly when their texts are.
std::string majorVersion(std::string_view version);

// The name of the Version tag for version: tag_pattern with version in place of
// {version}. tag_pattern must be a valid Tag pattern, as in Project::tag_pattern,
// so it holds {version} exactly once. version is kept exactly as given.
std::string versionTag(std::string_view tag_pattern, std::string_view version);

// The message of the release commit that carries tags, the Version tags of the
// Projects released in it, in the order to list them.
//
// For one tag it is "chore(release): <tag>". For more it is
// "chore(release): <n> projects", with n the number of tags, a blank line, and a
// line "- <tag>" for each. There is no final newline. Throws
// std::invalid_argument when tags is empty.
std::string releaseCommitMessage(std::span<const std::string> tags);

// A Project that another one, its bundler, bundles. Both Versions are valid SemVer
// strings without a leading "v".
struct BundledVersion {
    std::string name;      // the bundled Project's name
    std::string recorded;  // its Version in the bundler's Project file: the one the bundler last shipped
    std::string current;   // its Version in this run: its new one when the run gives it one, otherwise the one in its Project file
};

// The Changelog section for version, starting with
// "## <version> (<date>)\n\n". date is written as given, as YYYY-MM-DD.
// commits come newest first, and entries keep that order; there may be none.
// bundled are the bundled Projects whose recorded Version changes, sorted by
// name; there may be none. The caller leaves out every other bundled Project.
//
// Each group of entries is "### <heading>\n\n", one line per entry, and a
// blank line. Groups without entries are left out. Their order is Breaking
// changes, Features (feat), Bug fixes (fix), Performance (perf), Reverts
// (revert), Refactoring (refactor), Documentation (docs), Tests (test), Build
// (build), CI (ci), Styles (style), Chores (chore), then any other type
// alphabetically with the type itself as heading, and last of all Bundled
// projects. A breaking commit is listed only under Breaking changes.
//
// An entry is "- **<scope>:** <subject> (<first 7 characters of the hash>)",
// or "- <subject> (<hash7>)" without a scope. A breaking note follows on the
// next line, indented two spaces. An entry under Bundled projects is "- <name>
// <recorded> -> <current>", such as "- types 1.2.0 -> 1.3.0", one for each of
// bundled in the order given. Text is not escaped for Markdown. Lines end
// in "\n", and the section ends with exactly one blank line.
std::string changelogSection(std::string_view version, std::string_view date,
                             std::span<const ConventionalCommit> commits,
                             std::span<const BundledVersion> bundled = {});

// The Changelog's new content, with section, as changelogSection returns it,
// added to existing, the file's whole content.
//
// std::nullopt means there is no file: the result is "# Changelog\n\n" and
// the section. Otherwise the section goes right before the first line that
// starts with "## ". Without such a line it goes at the end, after only the
// newlines needed for one blank line before it, and none when existing is
// empty. Every byte of existing is kept, "\r\n" line endings included.
std::string insertChangelogSection(const std::optional<std::string> &existing, std::string_view section);

}  // namespace notch

#endif  // NOTCH_VERSIONING_H_
