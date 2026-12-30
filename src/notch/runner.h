#ifndef NOTCH_RUNNER_H_
#define NOTCH_RUNNER_H_

#include <cstddef>
#include <optional>
#include <ostream>
#include <set>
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
// Target lists another one, and nothing in a list, except a Service, has to finish
// before that list starts. An entry with an empty project is in the Project of the
// Target that has it. The entries of inputs that name a Project keep the rules of spec 0016
// in the same way: a Project in projects that one names has Shared Inputs, and those form no
// cycle. Such an entry is no Dependency, so only findOutsideDependency and runTargets look
// at them.

// How a run names its Targets in the lines it writes.
enum class NameStyle {
    kPlain,      // "<target>": a run that doesn't use the Workspace
    kQualified,  // "<project>/<target>", for every Target: a run that does
};

// How a run that names its Targets in style calls the Target name. Checks nothing.
std::string shownName(const QualifiedName &name, NameStyle style);

// Which list of a Target an entry is in, or is reached from.
enum class EntryKind {
    kDependsOn,
    kParallel,
    kInputs,
};

// An entry of depends_on, parallel or inputs that a run can't follow without the
// Workspace.
struct OutsideDependency {
    QualifiedName target;      // the Target that has the entry, or for kInputs, whose inputs lead to it
    QualifiedName dependency;  // what the entry names, in a Project that projects lacks; for kInputs, its target is empty
    EntryKind kind;            // the list of target that the entry is in; for kInputs, it can also be in Shared Inputs that the list reaches
};

// Returns the first entry of depends_on, parallel or inputs whose Project isn't in
// projects, or std::nullopt when there is none. Walks as runOrder(projects,
// targets) does: a Target's depends_on in order, each entry followed by what it
// leads to, and then, for a Parallel Target, its parallel in the same way.
//
// For every Target in the Run order, also a Dependency or one that a Parallel Target
// lists, it looks at the inputs right after everything that the depends_on of that same
// Target leads to, and before the next entry of the list through which it got there.
// There it finds the missing of reachedInputs (shared_inputs.h): the first Project that the
// inputs reach, directly or through Shared Inputs, and that projects lacks. The Targets of
// the Projects that inputs reach don't count.
//
// Doesn't look past the entry it returns. Every name in targets, and every entry of
// depends_on and parallel reached whose Project is in projects, must exist there. When it
// returns std::nullopt, runOrder, findOutsideEntries and runTargets can be called with the
// same projects and targets.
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

    // The Targets that must have succeeded before this stage starts, or be ready when they
    // are Services that the run needs, each once. All have Steps and are in an earlier
    // stage, as its target or in its listed.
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

// The Run order for running targets, as stages. A run without Jobs runs them one
// after another; with Jobs, stages whose waits_for have succeeded or are ready can
// run at the same time, and the order decides which of them goes first. Each Target's
// Dependencies come before the Target itself, depth-first in depends_on order, and the
// named Targets come in the order given.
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
// must exist in projects (see findOutsideDependency). Doesn't look at inputs, so a Project
// that only those name may be missing.
std::vector<RunStage> runOrder(std::span<const Project> projects, std::span<const QualifiedName> targets);

// The Targets that the depends_on of the Target called target stands for, each once: its
// own Dependencies, of which its Fingerprint holds the Fingerprints. All have Steps.
//
// An entry with Steps gives itself. An entry that is a Parallel Target gives what its own
// depends_on gives, in the same way, and then every Target in its parallel. They are in
// the order in which they are first reached. What those Targets depend on themselves
// isn't here.
//
// This holds for target alone, whatever else runs and wherever target runs from. That is
// how it differs from the waits_for of a stage, which merges the Dependencies of all
// Targets in its listed. For a Parallel Target, it doesn't give the Targets it lists.
//
// target, and every entry of depends_on and parallel reached, must exist in projects,
// which holds for every Target in the result of runOrder with the same projects.
std::vector<QualifiedName> ownDependencies(std::span<const Project> projects, const QualifiedName &target);

// The Services that a run of order needs: every Service that ownDependencies gives for a
// Target in order, which is the target of a stage, also when that is a Parallel Target, or
// a Target in a listed. What those Services depend on is in order too, so this has
// the Services that they need themselves. A Service that is only named or listed isn't
// needed. A run needs a Service when the result isn't empty.
//
// order is a result of runOrder with the same projects.
std::set<QualifiedName> neededServices(std::span<const Project> projects, std::span<const RunStage> order);

// A Service that would keep a run from ever reaching what comes after it.
struct EndlessService {
    QualifiedName service;  // runs until something stops it, in a place of its own
    QualifiedName next;     // the target of the first stage after it with something to run
};

// Finds what makes a run of order without -j go on forever: the first stage whose own
// target is a Service that neededServices doesn't have, and that has a later stage with
// something to run. That is a stage of a Target with Steps, or of a Parallel Target whose
// listed isn't empty, which is then named itself. Returns std::nullopt when there is none.
// A Service in a listed never counts, nor does one that comes last.
//
// order is a result of runOrder with the same projects. The caller refuses the run, and
// asks this only without -j: with it, such a Service only holds its Job.
std::optional<EndlessService> findEndlessService(std::span<const Project> projects, std::span<const RunStage> order);

// How runTargets runs, as the options of `notch run` ask.
struct RunOptions {
    // How many stages may run at the same time, at least 1; empty for a run without
    // -j. Whether it is there, and not the number, decides how the run looks: 1 is
    // not the same as empty, except in a run that needs a Service.
    std::optional<std::size_t> jobs;

    // Whether to go on after a failure with every stage that doesn't depend on the
    // failed Target.
    bool keep_going = false;

    // Whether to run every Target, also one that is up to date. What succeeds is still
    // stored, so the next run without it can be up to date.
    bool force = false;
};

// Runs the stages of runOrder(projects, targets), which has the same conditions. Every
// Project that the inputs of a Target in the Run order reach must be in projects too.
// Runs each of a Target's Steps in order through shell, in root / cwd of the
// Target's own Project, with the Target's env merged into notch's environment. A
// Target fails when one of its Steps does or can't be started, and its later Steps
// then don't run. The echo and failure lines of spec 0002 and the lines of specs 0011
// and 0012 go to log. All of them name every Target in style.
//
// A Target that is up to date, by the rules of spec 0013, doesn't run: "> <name>: up to
// date" goes to log in place of its echo lines, and it has succeeded, for everything
// below. One UpToDateCheck decides this for the whole run, with options.force, and
// stores and removes Fingerprints; its warnings go to log too. It is asked just before
// the first Step of a Target would start, so after its Dependencies, and told how the
// Target ended, however the run ends. The same Target has the same Fingerprint
// whether it is named, a Dependency or in a parallel list, with and without
// options.jobs, except that Target arguments count for the Target that gets them. In a
// parallel list, only the Targets that aren't up to date start. A Step that exits 0
// although notch got a Ctrl-C or SIGQUIT while it ran counts as a failure for the
// UpToDateCheck alone. No problem with an Input or a stored Fingerprint makes a Target
// fail.
//
// A run needs a Service when neededServices has one for its Run order. Such a run goes as
// with options.jobs, and as with 1 when that is empty, for everything below: one call of
// runParallel runs all stages, with prefixed output and a stdin without input for every
// Target. Each Service that the run needs gets its ready check and time limit there, and
// what depends on it starts once it is ready. All Services are stopped at the end of the
// run. A Service that the run doesn't need is an ordinary Target, in every run. Without
// options.jobs, the caller has made sure that findEndlessService finds nothing.
//
// Without options.jobs, the stages run one after another. The Steps of a Target that
// isn't run from a list inherit notch's own stdin, stdout and stderr, so their output
// goes to neither stream. The Targets that a Parallel Target lists run at the same
// time, as runParallel in parallel_run.h describes: each line of their stdout goes to
// out and each line of their stderr to log, with the Target's name in front, padded to
// the longest name in the whole parallel list, also when that one already ran. What
// they leave in the background is stopped before the next stage starts.
//
// With options.jobs, one call of runParallel runs all stages, at most that many at
// the same time, each once everything in its waits_for has succeeded or is ready. Every
// Target then has its output prefixed, padded to the longest name of all Targets with
// Steps in the Run order, and a stdin without input, also when jobs is 1. What a Step
// leaves in the background is stopped when the run ends. A Parallel Target with nothing
// left to run takes no Job, and neither does a stage in which every Target is up to date.
//
// Without options.keep_going, the first failure ends the run: nothing starts after it,
// and what still runs is stopped.
//
// With options.keep_going, a failure stops nothing, also not in a parallel list. A
// stage is skipped when something in its waits_for hasn't succeeded, because it failed
// or was skipped itself; this holds for a Parallel Target with nothing left to run too.
// In a run that needs a Service, a stage with Targets is skipped exactly when all of them
// are in ParallelResult::skipped, and one without when it is in skipped_empty_stages. That
// includes a Service that wasn't needed any more when its turn came, and leaves out what
// had its turn before a Service that it needs failed.
// When a Target failed, the run ends with writeSummary of step_report.h, both lists in
// Run order. The failed Targets are named themselves, also when a Parallel Target
// listed them. A skipped stage is named by its target alone. A Parallel Target that
// isn't skipped is in neither list. These end the run at once, without a summary,
// also when a Target had failed:
// - Whatever ends runParallel other than a failed Target: a Ctrl-C, a Step ended by an
//   interrupt, output that can't be written, or no process group to run Steps in. The
//   result is that of runParallel.
// - A Ctrl-C while runParallel stops what ended Targets left behind. When a later stage
//   would still run, or no Target failed in the whole run, writes "notch: interrupted"
//   and returns kExitInterrupted. Otherwise returns kExitTargetFailed.
// - Without jobs, a Ctrl-C that notch gets while a Step runs, however that Step ends,
//   also with exit code 0, or a Step that an interrupt ended. Writes "notch:
//   interrupted" and returns kExitInterrupted. Without keep_going, only how the Step
//   ends counts, as spec 0002 says.
// - On Unix, without jobs, a SIGQUIT that notch gets while a Step runs, however that
//   Step ends and also when a Ctrl-C came too. Once the Step ended, notch flushes out
//   and log and ends by that signal, without a line. Without keep_going, only how the
//   Step ends counts here too.
// - Without jobs, out or log in an error state, which is looked at before each stage and
//   before the summary. Returns kExitTargetFailed. What Steps write directly to notch's
//   own stdout and stderr doesn't count.
//
// args are the Target arguments. When args isn't empty, targets must hold
// exactly one name, not of a Parallel Target, and that Target's last Step runs
// with them. Its Dependencies and earlier Steps never get them, nor does a
// Target with the same name in another Project.
//
// Returns kExitOk when every Target succeeded or there was nothing to run,
// kExitTargetFailed or kExitInterrupted. A Step that can't be run is logged and counts
// as a failed Target. Output of runParallel that can't be written gives
// kExitTargetFailed without a line. Nothing escapes but std::bad_alloc. On Unix it
// doesn't return when notch gets SIGTERM, SIGHUP or SIGQUIT while runParallel runs: it
// stops everything, and then notch ends by that signal. Nor does it after the SIGQUIT
// that ends a run with keep_going, as above.
int runTargets(std::span<const Project> projects, std::span<const QualifiedName> targets,
               std::span<const std::string> args, const RunOptions &options, NameStyle style,
               const Shell &shell, std::ostream &out, std::ostream &log);

}  // namespace notch

#endif  // NOTCH_RUNNER_H_
