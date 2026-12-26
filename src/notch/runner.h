#ifndef NOTCH_RUNNER_H_
#define NOTCH_RUNNER_H_

#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <vector>

#include "notch/process.h"
#include "notch/project.h"
#include "notch/qualified_name.h"

namespace notch {

// In every function here, projects is the set of Projects that a run knows: all
// of a Workspace's, or just the current one. Their names are unique, and their
// Dependencies form no cycle, as loadProject and loadWorkspace make sure. A
// Dependency with an empty project is in the Project of the Target that has it.

// How a run names its Targets in the lines it writes.
enum class NameStyle {
    kPlain,      // "<target>": a run that doesn't use the Workspace
    kQualified,  // "<project>/<target>", for every Target: a run that does
};

// A Dependency that a run can't follow without the Workspace.
struct OutsideDependency {
    QualifiedName target;      // the Target that has the Dependency
    QualifiedName dependency;  // in a Project that projects lacks
};

// Returns the first Dependency whose Project isn't in projects, or
// std::nullopt when there is none. Looks at the Dependencies in the order in
// which runOrder(projects, targets) would reach them, those of Dependencies
// included, and doesn't look past the one it returns. Every name in targets,
// and every Dependency reached whose Project is in projects, must exist there.
// Without an outside Dependency, runOrder can be called with the same arguments.
std::optional<OutsideDependency> findOutsideDependency(std::span<const Project> projects, std::span<const QualifiedName> targets);

// The Run order for running targets: each Target's Dependencies, depth-first
// in depends_on order, before the Target itself; the named Targets in the
// order given; every Target at most once. Targets with the same name in
// different Projects are different Targets. Every name in targets, and every
// Dependency reached, must exist in projects (see findOutsideDependency).
std::vector<QualifiedName> runOrder(std::span<const Project> projects, std::span<const QualifiedName> targets);

// Runs every Target in runOrder(projects, targets), which has the same
// conditions, stopping at the first failure. Runs each of a Target's Steps in
// order through shell, in root / cwd of the Target's own Project, with the
// Target's env merged into notch's environment. Writes the echo and failure
// lines of spec 0002 to log, naming every Target in style.
//
// args are the Target arguments. When args isn't empty, targets must hold
// exactly one name, and that Target's last Step runs with them. Its
// Dependencies and earlier Steps never get them, nor does a Target with the
// same name in another Project.
//
// Returns kExitOk, kExitTargetFailed or kExitInterrupted. A Step that runStep
// can't run is logged and returned as kExitTargetFailed, so nothing escapes
// but std::bad_alloc.
int runTargets(std::span<const Project> projects, std::span<const QualifiedName> targets,
               std::span<const std::string> args, NameStyle style, const Shell &shell, std::ostream &log);

}  // namespace notch

#endif  // NOTCH_RUNNER_H_
