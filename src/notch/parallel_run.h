#ifndef NOTCH_PARALLEL_RUN_H_
#define NOTCH_PARALLEL_RUN_H_

// Internal to notch_core: runs Targets at the same time, those of a Parallel Target
// or of a whole run with Jobs.

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <ostream>
#include <span>
#include <string>
#include <vector>

#include "notch/process.h"
#include "notch/project.h"
#include "notch/target_check.h"

namespace notch {

// How long processes get to stop before they are killed, unless a caller asks for
// another period.
constexpr std::chrono::milliseconds kStopGracePeriod = std::chrono::seconds(5);

// A Target to run. target isn't null, has at least one Step and outlives the run. It
// also identifies the Target, so it is in only one stage.
struct StageTarget {
    std::string shown_name;                  // how every line names it: plain or qualified
    const Target *target;                    // see above
    std::filesystem::path root;              // of the Target's own Project
    std::span<const std::string> args = {};  // Target arguments, for the last Step; must outlive the run
};

// Targets that start together and take one Job until all have ended: one Target with
// Steps, or those that a Parallel Target starts.
struct ParallelStage {
    std::vector<StageTarget> targets;       // not empty; in list order
    std::vector<const Target *> waits_for;  // must have succeeded first; each in an earlier stage of the same call
};

// How runParallel runs its stages.
struct ParallelOptions {
    std::size_t jobs = 1;     // at least 1: how many stages run at once
    bool keep_going = false;  // whether a failed Target leaves the others running

    // How long processes get to stop before they are killed. Not negative.
    std::chrono::milliseconds grace_period = kStopGracePeriod;
};

// How a call of runParallel ended.
struct ParallelResult {
    int exit_code;  // kExitOk, kExitTargetFailed or kExitInterrupted

    // Only with keep_going, and only when the run went on until nothing could start
    // any more: the Targets that failed, in the order of the stages and their
    // targets. exit_code is then kExitTargetFailed. Empty when something else ended
    // the run, also when a Target had failed before.
    std::vector<const Target *> failed;

    // Only with keep_going: a Ctrl-C came after every Target had ended, while what
    // they left behind was stopped. It killed that at once, but wrote no line and
    // didn't change exit_code, which can be kExitOk. The caller decides what it means
    // for the run.
    bool interrupted_while_stopping = false;
};

// Runs the Targets of stages, each one's Steps in order, and returns when all that
// started have ended and nothing they started is left running. stages is in Run
// order and not empty. name_width is the width to pad names to: the length of the
// longest shown name in the run, also of Targets that aren't in stages.
//
// A stage is ready when every Target in its waits_for has succeeded, which is when
// its last Step has. At the start, and after every Target that ended, the ready
// stages start in the order of stages, as long as a Job is free; there are
// options.jobs of them. The Targets of a stage start together, in the order of
// targets. They take one Job, however many they are, until all of them have ended.
// What waits for only one of them may start as soon as that one succeeded and
// another Job is free.
//
// check decides which Targets have to run. When a stage is ready and a Job is free,
// check.begin is called for each of its Targets, in the order of targets, before the first
// of them starts. A Target for which it gives kUpToDate has succeeded and runs nothing.
// The others are the ones that start, and everything here about Targets that started
// is about them alone. A stage without any takes no Job, and what waits for it is looked
// at in the same pass, so when all Targets are up to date, begin is called in the order of
// stages with any number of Jobs. A stage is not looked at before a Job is free for it.
//
// check.finish is called exactly once for each Target for which begin gave kRun:
// - with true when its last Step exited 0 and the run wasn't stopping, before any stage
//   that waits for it is looked at;
// - with false when it failed, after its failure line and, without keep_going, the
//   stopping line, and before anything else starts;
// - with false when the run stopped before it ended, also when it never started a Step.
//   That comes once everything has stopped, after "notch: interrupted" when that is
//   written, in the order of stages and targets, and before this returns or notch ends
//   by a signal.
// begin isn't called any more once the run stops. When no process group can be set up,
// neither is called at all. What check writes to log can fail like any other line, so
// that ends the run as below.
//
// Each Step runs through shell, in root / cwd with the Target's env merged into
// notch's environment, and with a stdin that gives no input and doesn't end. The last
// Step of a Target runs with its args, added by appendArguments, also in its echo.
// stdout goes to out and stderr to log, as lines that PrefixedOutput makes. notch's
// own lines go to log: before each Step "> <name>: <step>", and those below. Both
// streams are flushed after everything that is written, so a line is seen while its
// process still runs. What a Step leaves in the background runs on until the run
// ends, so a later stage can use it.
//
// A Target fails when one of its Steps fails or can't start. That writes the failure
// line of spec 0002, and the Target's later Steps don't run. With keep_going it stops
// nothing: the other Targets go on, also those of the same stage, and only stages
// that wait for the failed Target, directly or through others, never start. Nothing
// is written about those, nor a summary: that is for the caller.
//
// The first of these ends the run; nothing starts after it, and what still runs is
// asked to stop, then killed when options.grace_period is over:
// - Every Target succeeded. Only what they left in the background is stopped.
//   Returns kExitOk.
// - With keep_going, a Target failed, no Target runs any more and no stage is ready.
//   Again only what they left behind is stopped. Returns kExitTargetFailed, with the
//   failed Targets.
// - Without keep_going, a Target fails. After its failure line comes "notch: stopping
//   '<a>', '<b>'" with the other Targets that haven't finished, of all stages that
//   started, in the order of stages and targets, when there are any. All Targets of a
//   stage that aren't up to date count as started together, also those after one that
//   can't start. Returns kExitTargetFailed.
// - No process group can be set up. This counts as step 1 of the first Target of the
//   first stage, with its echo and failure line, and then the stopping line with the
//   other Targets of that stage. Returns kExitTargetFailed, also with keep_going, and
//   then with an empty failed.
// - A Ctrl-C, or a Step that an interrupt ended. Asks with SIGINT on Unix, and
//   writes "notch: interrupted" once everything has stopped. Returns
//   kExitInterrupted, also when a Target had failed before.
// - out or log can't be written, which is noticed after a write. Writes no line of
//   its own. Returns kExitTargetFailed, with an empty failed. This also replaces the
//   first two results when it happens while the leftovers are stopped.
// - On Unix, SIGTERM, SIGHUP or SIGQUIT to notch. Writes no line.
//
// While it stops, output is still shown, but how Steps end is not reported and
// doesn't change the result. Each Target of which something had to be killed after
// the grace period gives "notch: killed '<name>': still running after <n>
// seconds", once, with the period in whole seconds, rounded down. A Ctrl-C while it
// stops kills at once, without that line. It changes the result only when the run
// ended in one of the first two ways: without keep_going, that is then as for a first
// Ctrl-C, and with keep_going it only sets interrupted_while_stopping.
//
// When SIGTERM, SIGHUP or SIGQUIT came at any moment, also while it was stopping,
// it doesn't return: once everything has stopped, notch ends by that signal.
//
// Uses one ProcessGroup for the whole call, so none may exist when it is called, and
// it handles signals as described there. Throws nothing but std::bad_alloc.
ParallelResult runParallel(std::span<const ParallelStage> stages, std::size_t name_width,
                           const ParallelOptions &options, TargetCheck &check, const Shell &shell,
                           std::ostream &out, std::ostream &log);

}  // namespace notch

#endif  // NOTCH_PARALLEL_RUN_H_
