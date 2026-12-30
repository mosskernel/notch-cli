#ifndef NOTCH_FINGERPRINT_H_
#define NOTCH_FINGERPRINT_H_

// Internal to notch_core: works out the Fingerprint of a Target, and stores, compares and
// removes those of last successes. The only module that knows the .notch folder. Which
// Target needs which of these, and when, is for UpToDateCheck.
//
// In every function here, root is the root of the Target's own Project, absolute and
// lexically normal. None writes to a stream, and none throws anything but std::bad_alloc.

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "notch/input_files.h"
#include "notch/process.h"
#include "notch/project.h"
#include "notch/qualified_name.h"
#include "notch/sha256.h"

namespace notch {

// Stands for everything that a Target declared, and for its Dependencies.
using Fingerprint = Sha256Digest;

// The Fingerprint in this run of one of a Target's own Dependencies.
struct DependencyFingerprint {
    QualifiedName name;
    Fingerprint fingerprint;
};

// The Fingerprint of a Target, or why it has none. Exactly one of the three is there:
// fingerprint is set, unmatched isn't empty, or unreadable is set.
struct FingerprintResult {
    std::optional<Fingerprint> fingerprint;
    std::vector<UnmatchedInput> unmatched;      // as in InputFiles
    std::optional<UnreadableInput> unreadable;  // as in InputFiles, or the first Input by name whose contents can't be read
};

// Works out the Fingerprint of target from what is on disk and in notch's environment
// now, over exactly what spec 0013 lists under "Fingerprint".
//
// projects is where the Projects that the inputs of target reach are looked up, and is as
// for findInputFiles. The Fingerprint covers the files found, with their paths relative to
// root, and not how they were found: moving entries from target to the Shared Inputs that it
// includes gives the same one, as long as the files stay the same.
//
// target has inputs and Steps. args are the Target arguments it runs with, empty for a
// Target that doesn't get them. shell is the kind of Shell that runs its Steps.
// dependencies holds one entry for each of its own Dependencies, as ownDependencies in
// runner.h gives them, in any order; a Target with a Dependency without a Fingerprint has
// none itself, so don't call this for one.
//
// Finds the Inputs with findInputFiles. When that gives unmatched or unreadable, passes it
// on without reading any contents. An Input that is gone by the time it is read counts as
// unreadable.
FingerprintResult fingerprintOf(std::span<const Project> projects, const std::filesystem::path &root, const Target &target,
                                std::span<const std::string> args, ShellKind shell, std::span<const DependencyFingerprint> dependencies);

// A stored Fingerprint that couldn't be written or removed.
struct StoreProblem {
    // The absolute path of the file for the Target's Fingerprint, also when the problem
    // is with its folder or with the .gitignore next to it. So all problems with one
    // Target have the same path, and those of different Targets never do.
    std::filesystem::path path;

    std::string reason;  // the system's message, such as "Permission denied"
};

// Returns whether the stored Fingerprint of target equals fingerprint and all its outputs
// exist, which is when target is up to date. An empty folder exists; a broken symlink
// doesn't, nor does an Output that can't be looked at. A stored Fingerprint that is
// missing, damaged or unreadable equals none. Changes nothing on disk.
bool isUpToDate(const std::filesystem::path &root, const Target &target, const Fingerprint &fingerprint);

// Makes fingerprint the stored one of the Target called target_name, in place of an
// earlier one. Creates .notch in root, and a .gitignore in it that ignores everything,
// when they are missing. target_name is a valid Target name. Returns std::nullopt when it
// worked. After a problem, the earlier one may still be stored.
std::optional<StoreProblem> storeFingerprint(const std::filesystem::path &root, std::string_view target_name, const Fingerprint &fingerprint);

// Removes the stored Fingerprint of the Target called target_name, a valid Target name.
// Never creates anything. Returns std::nullopt when its file is gone afterwards, also when
// there was none or .notch doesn't exist. A file that can't be removed is emptied when
// that is possible, so that it counts as none. That is a problem all the same. A symlink
// in its place isn't followed. After a problem, it may still be stored.
std::optional<StoreProblem> removeFingerprint(const std::filesystem::path &root, std::string_view target_name);

}  // namespace notch

#endif  // NOTCH_FINGERPRINT_H_
