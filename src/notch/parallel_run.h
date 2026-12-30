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

    // The Services among its own Dependencies, as ownDependencies in runner.h gives them.
    // Each is a Target of an earlier stage of the same call, with is_needed_service, and
    // is in the waits_for of this stage. What those need themselves isn't here: it follows
    // from their own needs.
    std::vector<const Target *> needs = {};

    // Whether it is a Service that the run needs, as neededServices in runner.h tells, so
    // that it gets a ready check and a time limit. target->ready isn't empty then. A
    // Service without it is an ordinary Target.
    bool is_needed_service = false;
};

// Targets that start together and share one Job: one Target with Steps, or those that a
// Parallel Target starts.
struct ParallelStage {
    // In list order. Empty only for a Parallel Target with nothing left to start, and never
    // in the first stage of a call.
    std::vector<StageTarget> targets;

    // Must have succeeded first, or be ready when it is a Service that the run needs. Each
    // is in an earlier stage of the same call.
    std::vector<const Target *> waits_for;

    // The same as needs in StageTarget, for the Parallel Target itself. Empty for a stage
    // of one Target with Steps.
    std::vector<const Target *> needs = {};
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

    // Only with keep_going: a Ctrl-C came after nothing was left to do, while what
    // Targets left behind and Services that still ran were stopped. It killed those at
    // once, but wrote no line and didn't change exit_code, which can be kExitOk. The
    // caller decides what it means for the run.
    bool interrupted_while_stopping = false;

    // Only when failed has entries: the Targets that never began, in the order of the
    // stages and their targets. They waited for something that failed or is here itself,
    // or are Services that weren't needed any more when their turn came.
    std::vector<const Target *> skipped = {};

    // Only when failed has entries: the stages without targets whose turn never came, as
    // indexes in the stages of the call, in order. They waited for something that failed
    // or is in skipped. One whose turn came isn't here, also when a Service that it waited
    // for failed later.
    std::vector<std::size_t> skipped_empty_stages = {};
};

// Runs the Targets of stages, each one's Steps in order, and returns when all that
// started have ended and nothing they started is left running. stages is in Run
// order and not empty. name_width is the width to pad names to: the length of the
// longest shown name in the run, also of Targets that aren't in stages.
//
// Below, a Service is a Target with is_needed_service, and every other one is an ordinary
// Target. "Services" further down has what is different for a Service. In a run without
// them, only ordinary Targets matter.
//
// A stage can start when every Target in its waits_for has succeeded, which is when
// its last Step has. For a Service, that is when it is ready. At the start, and after
// every Target that ended or became ready, the stages that can start do so in the order
// of stages, as long as a Job is free; there are options.jobs of them. The Targets of a
// stage start together, in the order of targets. They take one Job, however many they
// are, until all of them have ended. What waits for only one of them may start as soon as
// that one succeeded and another Job is free.
//
// check decides which Targets have to run. When a stage can start and a Job is free,
// check.begin is called for each of its Targets, in the order of targets, before the first
// of them starts. A Target for which it gives kUpToDate has succeeded and runs nothing.
// The others are the ones that start, and everything here about Targets that started
// is about them alone. A stage without any takes no Job, and what waits for it is looked
// at in the same pass, so when all Targets are up to date, begin is called in the order of
// stages with any number of Jobs. A stage is not looked at before a Job is free for it.
// One without targets, for which begin is never called, is over in that same way as soon
// as its turn comes.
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
// For a Service it is always with false. While the run goes on, it comes once the Shell of
// its Step has ended, or its Step couldn't start, and no other Step follows. That can be
// later than its failure line. Otherwise it comes with those that the stop ended.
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
// that wait for the failed Target, directly or through others, never start: they are
// skipped. Nothing is written about those, nor a summary: that is for the caller.
//
// Services: which are needed.
// Whether a Service is needed can change with every Target that ends, fails or is
// skipped, and is worked out again then. It is needed as long as one of these holds:
// - An ordinary Target that has it in its needs isn't skipped and hasn't ended.
// - A Service that is needed has it in its needs.
// - A stage that has it in its own needs isn't skipped and isn't over. A stage is over
//   when each of its ordinary Targets has ended and none of its Services is needed. One
//   without targets is over when its turn came.
// A stage that hasn't begun is skipped when something in its waits_for has failed or is in
// a skipped stage. What has begun is never skipped.
//
// Services: until one is ready.
// - The Steps before the last one run like any other. When the last one has started, the
//   ready check starts at once, and ReadyCheck in ready_check.h tells when it is repeated
//   and when target->ready_timeout has passed. One check runs at a time, for each Service.
// - A check runs target->ready through shell, in the folder and with the env and stdin of
//   the Service's Steps, without args. It has no echo, and its output goes to neither
//   stream, except as writeLastCheck shows it. Everything it still has is killed as soon
//   as it ends, before the next one starts. One that still runs when the time limit
//   passes, its Service ends or isn't needed any more, or the run stops, is killed at once.
//   How a check ends never ends the run, also not when an interrupt ended it.
// - The Service is ready when a check exits with 0, also when the time limit has passed by
//   then but wasn't noticed yet. It is never checked again.
//
// Services: Jobs. A stage gives its Job back, once, when each of its Targets has ended, has
// failed, is a Service that is ready, or is a Service that isn't needed any more. A Service
// that failed gives it back also when it runs on.
//
// Services: a needed one fails in these ways. Each gives its line, and then counts as any
// failed Target does:
// - A Step fails or can't start, before or after it was ready: the lines of spec 0002.
// - Its last Step exits with 0, before or after it was ready: writeEndedWhileNeeded.
// - Its time limit passes: writeNotReady, and then writeLastCheck.
// - Its check can't be started: writeCheckStartFailure.
// After the last two its Step still runs. With keep_going it runs on until the run ends,
// and how it ends then changes nothing and writes nothing.
//
// Services: one that isn't needed any more can't fail, and how its Steps end writes nothing
// and changes nothing, also when an interrupt ended them.
// - Before it began, it doesn't start: begin isn't called for it, and a stage with only
//   such Services never starts. It doesn't hold up a stage that has it in its waits_for
//   either, since what is left to start there doesn't need it.
// - Before it was ready, no check and no further Step of it starts. What already runs of it
//   goes on until the run ends.
// It never becomes needed again.
//
// The first of these ends the run; nothing starts after it, and what still runs is
// asked to stop, then killed when options.grace_period is over:
// - Every ordinary Target succeeded, every stage without targets had its turn, and nothing
//   failed. Only what they left in the background is stopped, and with it every Service
//   that still runs, without a stopping line. Returns kExitOk.
// - With keep_going, a Target failed, every ordinary Target has ended or is skipped, and
//   every stage without targets had its turn or is skipped. Again only what they left
//   behind and Services are stopped. Returns kExitTargetFailed, with the failed and the
//   skipped Targets, and the skipped stages without targets.
// - Without keep_going, a Target fails. After its failure line, and for a time limit the
//   last check, comes "notch: stopping '<a>', '<b>'" with the other Targets that haven't
//   ended, of all stages that started, in the order of stages and targets, when there are
//   any. That includes Services that are ready or aren't needed any more. All Targets of a
//   stage that aren't up to date count as started together, also those after one that
//   can't start, but not Services that don't start. Returns kExitTargetFailed.
// - No process group can be set up. This counts as step 1 of the first Target of the
//   first stage, with its echo and failure line, and then the stopping line with the
//   other Targets of that stage. Returns kExitTargetFailed, also with keep_going, and
//   then with an empty failed.
// - A Ctrl-C, or a Step that an interrupt ended, other than of a Service that failed
//   before or isn't needed any more. Asks with SIGINT on Unix, and writes "notch:
//   interrupted" once everything has stopped. Returns kExitInterrupted, also when a
//   Target had failed before.
// - out or log can't be written, which is noticed after a write. Writes no line of
//   its own. Returns kExitTargetFailed, with an empty failed. This also replaces the
//   first two results when it happens while the leftovers are stopped.
// - On Unix, SIGTERM, SIGHUP or SIGQUIT to notch. Writes no line.
//
// No ready check runs any more by the time it asks processes to stop. While it stops,
// output is still shown, but how Steps end is not reported and doesn't change the
// result. Each Target of which something had to be killed after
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
