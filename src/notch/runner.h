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
// Targets keep the rules of spec 0011 for depends_on and parallel, as loadProject
// and loadWorkspace make sure: together the entries form no cycle, no Parallel
// Target lists another one, and nothing in a list has to finish before that list
// starts. An entry with an empty project is in the Project of the Target that
// has it.

// How a run names its Targets in the lines it writes.
enum class NameStyle {
    kPlain,      // "<target>": a run that doesn't use the Workspace
    kQualified,  // "<project>/<target>", for every Target: a run that does
};

// Which list of a Target an entry is in.
enum class EntryKind {
    kDependsOn,
    kParallel,
};

// An entry of depends_on or parallel that a run can't follow without the
// Workspace.
struct OutsideDependency {
    QualifiedName target;      // the Target that has the entry
    QualifiedName dependency;  // what the entry names, in a Project that projects lacks
    EntryKind kind;            // the list of target that the entry is in
};

// Returns the first entry of depends_on or parallel whose Project isn't in
// projects, or std::nullopt when there is none. Walks as runOrder(projects,
// targets) does: a Target's depends_on in order, each entry followed by what it
// leads to, and then, for a Parallel Target, its parallel in the same way.
// Doesn't look past the entry it returns. Every name in targets, and every entry
// reached whose Project is in projects, must exist there. When it returns
// std::nullopt, runOrder can be called with the same arguments.
std::optional<OutsideDependency> findOutsideDependency(std::span<const Project> projects, std::span<const QualifiedName> targets);

// One place in the Run order: a Target with Steps, or a Parallel Target with
// the Targets it runs.
struct RunStage {
    QualifiedName target;

    // The Targets to run at the same time: those in target's parallel that
    // aren't in an earlier stage, in list order. Empty for a Target with Steps,
    // and for a Parallel Target whose whole list already ran, which has nothing
    // left to do. Target::parallel tells the two apart.
    std::vector<QualifiedName> listed;

    // The Targets that must have succeeded before this stage starts, each once. All
    // have Steps and are in an earlier stage, as its target or in its listed.
    //
    // They come from the depends_on of target, and then from that of each Target in
    // listed, in order. An entry with Steps gives itself. An entry that is a Parallel
    // Target gives what its own depends_on gives, in the same way, and then every
    // Target in its parallel, also those that are in another stage than it is. Only
    // direct Dependencies are here: what those wait for is in their own stages.
    //
    // A listed Target of target that is in an earlier stage is not waited for because
    // of the list, nor are its Dependencies.
    std::vector<QualifiedName> waits_for;
};

// The Run order for running targets, as stages to run one after another. Each
// Target's Dependencies come before the Target itself, depth-first in
// depends_on order, and the named Targets come in the order given.
//
// A Parallel Target is one stage. Before it come its own Dependencies, then
// those of each Target it lists, in list order, but not the listed Targets
// themselves: they are in the stage's listed. Every Target is at most once in
// the whole result, as the target of a stage or in a listed, so one that already
// ran isn't in a later list. The stage of a Parallel Target is there even when
// nothing is left in its listed.
//
// Targets with the same name in different Projects are different Targets.
// Every name in targets, and every entry of depends_on and parallel reached,
// must exist in projects (see findOutsideDependency).
std::vector<RunStage> runOrder(std::span<const Project> projects, std::span<const QualifiedName> targets);

// Runs every stage of runOrder(projects, targets), which has the same
// conditions, stopping at the first failure. Runs each of a Target's Steps in
// order through shell, in root / cwd of the Target's own Project, with the
// Target's env merged into notch's environment. The Targets that a Parallel
// Target lists run at the same time, as runParallel in parallel_run.h describes.
//
// The Steps of a Target that isn't run from a list inherit notch's own stdin,
// stdout and stderr, so their output goes to neither stream. Of a listed
// Target, each line of stdout goes to out and each line of stderr to log, with
// the Target's name in front, padded to the longest name in the whole parallel
// list, also when that one already ran. The echo and failure lines of spec 0002
// and the lines of spec 0011 go to log. All of them name every Target in style.
//
// args are the Target arguments. When args isn't empty, targets must hold
// exactly one name, not of a Parallel Target, and that Target's last Step runs
// with them. Its Dependencies and earlier Steps never get them, nor does a
// Target with the same name in another Project.
//
// Returns kExitOk, kExitTargetFailed or kExitInterrupted. A Step that can't be
// run is logged and returned as kExitTargetFailed, and so is, without a line,
// output of a Parallel Target that can't be written. Nothing escapes but
// std::bad_alloc. On Unix it doesn't return when notch gets SIGTERM, SIGHUP or
// SIGQUIT while a Parallel Target runs: it stops everything, and then notch ends
// by that signal.
int runTargets(std::span<const Project> projects, std::span<const QualifiedName> targets,
               std::span<const std::string> args, NameStyle style, const Shell &shell,
               std::ostream &out, std::ostream &log);

}  // namespace notch

#endif  // NOTCH_RUNNER_H_
