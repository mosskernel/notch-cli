#ifndef NOTCH_STEP_REPORT_H_
#define NOTCH_STEP_REPORT_H_

// Internal to notch_core: the lines that notch itself writes about a run, for
// runTargets and runParallel. Every function writes its lines to log and flushes
// them. shown_name is the Target's name as the run shows it, plain or qualified, and
// number is that of the Step in its Target, counted from 1. Failing to write isn't
// reported here: look at the state of the stream.

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <string_view>

#include "notch/process.h"

namespace notch {

// The ready check that tells most about why a Service isn't ready.
struct LastCheck {
    std::optional<StepResult> result;  // how it ended; empty when it was still running
    std::string out;                   // the end of its stdout, byte for byte: at most kMaxCheckOutput of ready_check.h
    std::string err;                   // the same for its stderr
};

// The line before a Step starts: "> <name>: <step>".
void writeEcho(std::ostream &log, std::string_view shown_name, std::string_view step);

// The line in place of the echo of a Target that is up to date: "> <name>: up to
// date".
void writeUpToDate(std::ostream &log, std::string_view shown_name);

// The warning for an entry of a Target's inputs without a match: "notch: warning: input
// '<entry>' of target '<name>' matches no file, so it always runs". entry is as written
// in the Project file.
void writeUnmatchedInput(std::ostream &log, std::string_view shown_name, std::string_view entry);

// The warning for an entry of a Project's Shared Inputs without a match: "notch: warning:
// input '<entry>' of project '<project>' matches no file, so targets that use it always
// run". entry is as written in that Project's file, so it can be "@<other>", and project
// is the plain name of the Project. Writes the line on every call: that it comes once in a
// run is for the caller.
void writeUnmatchedSharedInput(std::ostream &log, std::string_view project, std::string_view entry);

// The warning for an Input, or a folder that may hold some, that can't be read: "notch:
// warning: cannot read input '<path>' of target '<name>': <reason>". path is relative to
// the Project root, with '/', as UnreadableInput in input_files.h has it.
void writeUnreadableInput(std::ostream &log, std::string_view shown_name, std::string_view path, std::string_view reason);

// The warning for a stored Fingerprint that can't be written or removed: "notch:
// warning: cannot update <path>: <reason>". path is that of StoreProblem in
// fingerprint.h, and is written in UTF-8 with native separators.
void writeStoreProblem(std::ostream &log, const std::filesystem::path &path, std::string_view reason);

// The line for a Step that couldn't be started or waited for.
void writeStartFailure(std::ostream &log, std::string_view shown_name, std::size_t number, const StepStartError &error);

// The line for a Step that failed. result is that of a Step which exited with
// another code than 0 or was killed by a signal, not of an interrupted one.
void writeFailure(std::ostream &log, std::string_view shown_name, std::size_t number, const StepResult &result);

// The line for a Service whose last Step exited with 0 while something still needed it:
// "notch: target '<name>' failed: it ended while other targets need it".
void writeEndedWhileNeeded(std::ostream &log, std::string_view shown_name);

// The line for a Service that wasn't ready in time: "notch: target '<name>' failed: not
// ready after <n> seconds", where n is timeout, also "1 seconds". writeLastCheck comes
// right after it.
void writeNotReady(std::ostream &log, std::string_view shown_name, std::chrono::seconds timeout);

// The line for a Service whose ready check couldn't be started: "notch: target '<name>'
// failed: cannot run its ready check: <reason>".
void writeCheckStartFailure(std::ostream &log, std::string_view shown_name, const StepStartError &error);

// What the last ready check of a Service did. First one of these lines:
// - "notch: the last ready check of '<name>' exited with <code>";
// - "notch: the last ready check of '<name>' was killed by signal <n>", where n is 2 for
//   one that an interrupt ended;
// - "notch: the last ready check of '<name>' was still running", when check has no result.
// Then its output, all to log: stdout first, then stderr, each as the lines that
// PrefixedOutput makes with shown_name and name_width, and each ending with a newline when
// it isn't empty. name_width is as for PrefixedOutput.
void writeLastCheck(std::ostream &log, std::string_view shown_name, std::size_t name_width, const LastCheck &check);

// The line for a run that an interrupt ended: "notch: interrupted".
void writeInterrupted(std::ostream &log);

// The line for Targets that are stopped because another one failed: "notch:
// stopping '<a>', '<b>'". shown_names are the Targets that started and haven't
// finished, ready Services included, without the failed one, in the order to name them.
// Writes nothing when shown_names is empty.
void writeStopping(std::ostream &log, std::span<const std::string> shown_names);

// The summary that ends a run with --keep-going in which a Target failed: "notch:
// failed: '<a>', '<b>'", and then "notch: skipped: '<a>', '<b>'" when skipped isn't
// empty. failed isn't empty. Both hold shown names in Run order, and are written in
// the order given. A Parallel Target is never in failed: its listed Targets are. A
// skipped one is in skipped itself, without the Targets that it would have started.
void writeSummary(std::ostream &log, std::span<const std::string> failed, std::span<const std::string> skipped);

}  // namespace notch

#endif  // NOTCH_STEP_REPORT_H_
