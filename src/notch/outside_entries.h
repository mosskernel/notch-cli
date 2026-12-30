#ifndef NOTCH_OUTSIDE_ENTRIES_H_
#define NOTCH_OUTSIDE_ENTRIES_H_

// Internal to notch_core: checks the entries of inputs and outputs that lead out of their
// Project, also those of Shared Inputs, which loadProject leaves alone since it doesn't know
// the Workspace.

#include <span>
#include <vector>

#include "notch/project.h"
#include "notch/qualified_name.h"

namespace notch {

// Returns the problems of spec 0013, under "Outside the Project", of every Target in the
// Run order for running targets: also Dependencies and the Targets that a Parallel Target
// lists. Also those of the Shared Inputs that the inputs of these Targets reach, as
// reachedInputs (shared_inputs.h) finds them. Each list of Shared Inputs is checked once,
// however many Targets reach it, and one that none of them reaches gives nothing. Empty when
// there are no problems. projects and targets are as for runTargets in runner.h, so
// findOutsideDependency must have found nothing.
//
// Looks only at entries whose first part, after a '!' in inputs and any "." parts, is "..",
// also when the entry leads back into the Project. An entry of Shared Inputs counts from the
// root of the Project whose list it is in, and not from that of the Target. Each gives at
// most one problem, with Project::file, of the Project whose file the entry is in, and the
// position of the entry:
// - "'<entry>' is outside the project, but there is no notch-workspace.toml in <root> or
//   its parents", with the root of that Project, when findWorkspaceFile finds none from there;
// - "'<entry>' is outside the workspace root <root>", with the folder of the file it
//   found, when the folder that the ".." parts at the start of the entry lead to is
//   neither that folder nor inside it.
// <entry> is as written, with its '!'.
//
// The problems come by Project, in the order in which the run first reaches each. The
// Targets are taken in Run order, a Parallel Target before those it lists. Each reaches its
// own Project first, and then those whose Shared Inputs it reaches, in the order of
// reachedInputs. Within one Project, the problems of its Targets and of its Shared Inputs
// come together, as sortByPosition sorts them.
//
// Searches for the Workspace file only for a Project with such an entry, once for each, and
// never reads it, so a broken one gives no problem. Writes nothing.
std::vector<Diagnostic> findOutsideEntries(std::span<const Project> projects, std::span<const QualifiedName> targets);

}  // namespace notch

#endif  // NOTCH_OUTSIDE_ENTRIES_H_
