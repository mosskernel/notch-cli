#ifndef NOTCH_INPUT_FILES_H_
#define NOTCH_INPUT_FILES_H_

// Internal to notch_core: finds the Inputs of a Target on disk, by the "Paths and
// patterns" of spec 0013 and the "Which files it stands for" of spec 0016. Knows nothing of
// Targets, runs or Fingerprints.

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
    std::string name;            // relativeText (entry_path.h) of file from the root of the Target's Project

    // Empty when the contents of file count, which also holds for a symlink to a file.
    // Set for a symlink to a folder that isn't entered, a broken symlink and one in a
    // loop: the path that the symlink itself holds, in UTF-8, with '/' on Windows. It is
    // what counts then, and file is not to be read.
    std::optional<std::string> link;
};

// The first file or folder that can't be read.
struct UnreadableInput {
    std::string path;    // relativeText (entry_path.h) from the root of the Target's Project, so "." is that root itself
    std::string reason;  // the system's message, such as "Permission denied"
};

// An entry without '!' that is unmatched by the rules of findInputFiles.
struct UnmatchedInput {
    std::string project;  // the Project whose Shared Inputs the entry is in, or empty for the Target's own list
    std::string entry;    // as written, so it can be "@<project>"
};

// What the inputs of a Target stand for.
struct InputFiles {
    // Every Input, each once, sorted by name, byte by byte.
    std::vector<InputFile> files;

    // The entries without '!' that match nothing, by the rules of findInputFiles, of the
    // Target's own list and of all Shared Inputs that it reaches. Each entry is there once,
    // however many ways lead to its list. files still holds what the other entries match.
    //
    // The order is that in which the entries are followed: that of their list, and an entry
    // that names a Project through the Shared Inputs that it stands for, whose entries come
    // before that entry itself. Shared Inputs that are reached in several ways have their
    // place at the first one.
    std::vector<UnmatchedInput> unmatched;

    // Set when something had to be looked at and couldn't be. files and unmatched are
    // then both empty.
    std::optional<UnreadableInput> unreadable;
};

// Finds the files that inputs stands for in the Project whose root is root. root is
// absolute and lexically normal, and need not be free of '*'. inputs and outputs are
// those of one Target, as loadProject has validated them; both may be empty. Entries
// that start with ".." are followed, whether or not they stay in the Workspace.
//
// projects is where the Projects that entries name are looked up. It has every Project that
// inputs reaches, so reachedInputs (shared_inputs.h) gives no missing one, and their Shared
// Inputs form no cycle. Their roots are like root. Other Projects in it don't matter, and it
// may be empty when inputs names none. Nothing in the result points into it.
//
// The rules for one list are those of spec 0013, under "Paths and patterns" and
// "Decisions". Left out are what an entry with '!' matches, decided on the text of the path
// without looking at symlinks, so "!*/a" also leaves out "link/a" when "link" is listed;
// everything that is the same as or inside an entry of outputs; everything in a folder called
// .git or .notch and a file called .git, looked for only in the path from root; and what
// isn't a regular file or a symlink. A folder that is left out as a whole isn't opened, so it
// is never unreadable.
//
// With entries that name a Project, there are several lists: inputs, and the Shared Inputs
// of each Project that it reaches. Then these rules hold too:
// - The entries of a list, with and without '!', are relative to the root of the Project
//   whose list it is, and .git and .notch are looked for in the path from there. The names
//   and paths in the result are relative to root all the same.
// - A list stands for the files that its paths find and those that the lists of the
//   Projects it names stand for, without what its own entries with '!' match, whatever the
//   order. For inputs, outputs are left out in the same way. An entry with '!' does nothing
//   to what other lists find, so a list can add back a file that one it includes leaves
//   out. files is what inputs stands for.
// - For an entry of Shared Inputs, what its own list doesn't leave out, but every way from
//   there up to inputs does, in one of the lists on that way, isn't looked at, not even to
//   see whether it exists. This goes for files, for folders as a whole and for the folder in
//   which a pattern starts. It gives no file, but it does count as a match for that entry.
//   When one way doesn't leave it out, it is looked at as usual.
// - Where a pattern needs its folder listed, for a part with '*' and for everything below
//   "**", the previous rule only goes for the names that the listing gives. So "**/gone.ts"
//   is unmatched with "!gone.ts" when there is no such file. The type in the listing then
//   decides what a name can match: a regular file only an entry that matches the file
//   itself, and a folder only one that can match something in it. A symlink, and a name
//   whose type the listing doesn't tell, count for both.
// - An entry without '!' is unmatched when nothing that it found, files and what counts as
//   a match by the previous two rules, is left after its own list has left out what it does.
//   For an entry that names a Project, what it found is what the list of that Project
//   found, after that one left out what it does. So such an entry is unmatched too when the
//   Shared Inputs it stands for match nothing at all.
// - The time this takes doesn't grow with the number of ways to a list, only with the lists
//   and what they find.
//
// Something that doesn't exist, or a file where an entry needs a folder, is no match. Any
// other error in looking at a file or folder makes the result unreadable. So does a name
// on Windows that isn't valid Unicode, of which path then gives what can be shown. The
// first is the one found when the entries are followed in the order that unmatched has, and
// the names in each folder are taken in the order of their bytes.
//
// Contents aren't read or tried, so a file in the result can still turn out to be
// unreadable: fingerprintOf reports that. The result depends only on what is on disk, and
// not on the order in which the system lists it. Throws nothing but std::bad_alloc.
InputFiles findInputFiles(std::span<const Project> projects, const std::filesystem::path &root, std::span<const PathEntry> inputs,
                          std::span<const PathEntry> outputs);

}  // namespace notch

#endif  // NOTCH_INPUT_FILES_H_
