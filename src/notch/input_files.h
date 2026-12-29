#ifndef NOTCH_INPUT_FILES_H_
#define NOTCH_INPUT_FILES_H_

// Internal to notch_core: finds the Inputs of a Target on disk, by the "Paths and
// patterns" of spec 0013. Knows nothing of Targets, runs or Fingerprints.

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "notch/project.h"

namespace notch {

// One Input: a regular file, or a symlink that counts as the path it holds.
struct InputFile {
    std::filesystem::path file;  // absolute and lexically normal; a symlink in it isn't resolved
    std::string name;            // relativeText (entry_path.h) of file from the Project root

    // Empty when the contents of file count, which also holds for a symlink to a file.
    // Set for a symlink to a folder that isn't entered, a broken symlink and one in a
    // loop: the path that the symlink itself holds, in UTF-8, with '/' on Windows. It is
    // what counts then, and file is not to be read.
    std::optional<std::string> link;
};

// The first file or folder that can't be read.
struct UnreadableInput {
    std::string path;    // relativeText (entry_path.h) from the Project root, so "." is the root itself
    std::string reason;  // the system's message, such as "Permission denied"
};

// What the inputs of a Target stand for.
struct InputFiles {
    // Every Input, each once, sorted by name, byte by byte.
    std::vector<InputFile> files;

    // The entries without '!' that match no Input, after exclusions and without the
    // Target's own Outputs: their texts as written, in the order of inputs. files still
    // holds what the other entries match.
    std::vector<std::string> unmatched;

    // Set when something had to be looked at and couldn't be. files and unmatched are
    // then both empty.
    std::optional<UnreadableInput> unreadable;
};

// Finds the files that inputs stands for in the Project whose root is root. root is
// absolute and lexically normal, and need not be free of '*'. inputs and outputs are
// those of one Target, as loadProject has validated them; both may be empty. Entries
// that start with ".." are followed, whether or not they stay in the Workspace.
//
// The rules are those of spec 0013, under "Paths and patterns" and "Decisions". Left out
// are what an entry with '!' matches, decided on the text of the path without looking at
// symlinks, so "!*/a" also leaves out "link/a" when "link" is listed; everything that is the same as or inside an entry
// of outputs; everything in a folder called .git or .notch and a file called .git, looked
// for only in the path from root; and what isn't a regular file or a symlink. A folder
// that is left out as a whole isn't opened, so it is never unreadable.
//
// Something that doesn't exist, or a file where an entry needs a folder, is no match. Any
// other error in looking at a file or folder makes the result unreadable. So does a name
// on Windows that isn't valid Unicode, of which path then gives what can be shown. The
// first is the one found when the entries of inputs are followed in order, and the names
// in each folder are taken in the order of their bytes.
//
// Contents aren't read or tried, so a file in the result can still turn out to be
// unreadable: fingerprintOf reports that. The result depends only on what is on disk, and
// not on the order in which the system lists it. Throws nothing but std::bad_alloc.
InputFiles findInputFiles(const std::filesystem::path &root, std::span<const PathEntry> inputs, std::span<const PathEntry> outputs);

}  // namespace notch

#endif  // NOTCH_INPUT_FILES_H_
