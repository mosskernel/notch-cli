#ifndef NOTCH_PARALLEL_RUN_H_
#define NOTCH_PARALLEL_RUN_H_

// Internal to notch_core: runs the Targets that a Parallel Target lists.

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <ostream>
#include <span>
#include <string>

#include "notch/process.h"
#include "notch/project.h"

namespace notch {

// How long processes get to stop before they are killed.
constexpr std::chrono::milliseconds kStopGracePeriod = std::chrono::seconds(5);

// A Target to run at the same time as others.
struct ListedTarget {
    std::string shown_name;      // how every line names it: plain or qualified
    const Target *target;        // not null, with at least one Step; must outlive the run
    std::filesystem::path root;  // of the Target's own Project
};

// Runs targets at the same time, each one's Steps in order, and returns when all
// have ended and nothing they started is left running. Their Dependencies must
// have finished. targets isn't empty, holds the listed Targets that have yet to
// run, in list order, and none twice. name_width is the length of the longest
// shown name in the whole list, also of Targets that aren't in targets.
//
// Each Step runs through shell, in root / cwd with the Target's env merged into
// notch's environment, and with a stdin that gives no input and doesn't end. Its
// stdout goes to out and its stderr to log, as lines that PrefixedOutput makes.
// notch's own lines go to log: before each Step "> <name>: <step>", and those
// below. Both streams are flushed after everything that is written, so a line is
// seen while its process still runs.
//
// The first of these ends the run; nothing starts after it, and what still runs is
// asked to stop, then killed when grace_period is over:
// - Every Target succeeded. Only what they left in the background is stopped.
//   Returns kExitOk.
// - A Step fails or can't start, also because no process group can be set up, which
//   counts as step 1 of the first Target. Writes the failure line of spec 0002, then
//   "notch: stopping '<a>', '<b>'" with the Targets that haven't finished, in list
//   order, when there are any. Returns kExitTargetFailed.
// - A Ctrl-C, or a Step that an interrupt ended. Asks with SIGINT on Unix, and
//   writes "notch: interrupted" once everything has stopped. Returns
//   kExitInterrupted.
// - out or log can't be written, which is noticed after a write. Writes no line of
//   its own. Returns kExitTargetFailed.
// - On Unix, SIGTERM, SIGHUP or SIGQUIT to notch. Writes no line.
//
// While it stops, output is still shown, but how Steps end is not reported and
// doesn't change the result. Each Target of which something had to be killed after
// the grace period gives "notch: killed '<name>': still running after <n>
// seconds", once, with grace_period in whole seconds, rounded down. A Ctrl-C while
// it stops kills at once, without that line. It changes the result only when every
// Target had succeeded: that is then as for a first Ctrl-C.
//
// When SIGTERM, SIGHUP or SIGQUIT came at any moment, also while it was stopping,
// it doesn't return: once everything has stopped, notch ends by that signal.
//
// Uses a ProcessGroup, so none may exist when it is called, and it handles signals
// as described there. Throws nothing but std::bad_alloc.
int runParallel(std::span<const ListedTarget> targets, std::size_t name_width, const Shell &shell,
                std::ostream &out, std::ostream &log,
                std::chrono::milliseconds grace_period = kStopGracePeriod);

}  // namespace notch

#endif  // NOTCH_PARALLEL_RUN_H_
