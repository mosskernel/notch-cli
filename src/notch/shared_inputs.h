#ifndef NOTCH_SHARED_INPUTS_H_
#define NOTCH_SHARED_INPUTS_H_

// Internal to notch_core: finds which Projects' Shared Inputs a list of inputs includes,
// by the "@<project>" entries of spec 0016. Looks only at Projects in memory, not at the
// disk.

#include <optional>
#include <span>
#include <string>
#include <vector>

#include "notch/project.h"

namespace notch {

// The Projects whose Shared Inputs a list of inputs reaches.
struct ReachedInputs {
    // Each once, never null, in the order in which reachedInputs first reaches them. They
    // point into the projects given to it, so they live as long as those do.
    std::vector<const Project *> projects;

    // The first name reached that projects lacks. When it is set, the walk stopped there, and
    // the projects above are only those reached before it.
    std::optional<std::string> missing;
};

// Follows the entries of inputs that name a Project (namedProject), and then those in that
// Project's own inputs, and so on. inputs is the list of a Target or of a Project; it may
// be empty. Entries that are paths don't count.
//
// The walk is depth-first in entry order: a Project comes right before those that its own
// inputs name, and those come before what the next entry of inputs names. A Project that
// is reached again is passed over, at its first place. The Project that inputs belongs to
// is only in the result when an entry names it.
//
// projects holds the Projects of the run, with unique names. A Project that is in there but
// has no inputs counts as reached. Whether that is allowed, and whether Projects include
// each other, is for the loaders to check; a cycle doesn't keep this from ending.
ReachedInputs reachedInputs(std::span<const Project> projects, std::span<const PathEntry> inputs);

}  // namespace notch

#endif  // NOTCH_SHARED_INPUTS_H_
