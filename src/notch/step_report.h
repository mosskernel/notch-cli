#ifndef NOTCH_STEP_REPORT_H_
#define NOTCH_STEP_REPORT_H_

// Internal to notch_core: the lines that notch itself writes about a run, for
// runTargets and runParallel. Every function writes its lines to log and flushes
// them. shown_name is the Target's name as the run shows it, plain or qualified, and
// number is that of the Step in its Target, counted from 1. Failing to write isn't
// reported here: look at the state of the stream.

#include <cstddef>
#include <ostream>
#include <span>
#include <string>
#include <string_view>

#include "notch/process.h"

namespace notch {

// The line before a Step starts: "> <name>: <step>".
void writeEcho(std::ostream &log, std::string_view shown_name, std::string_view step);

// The line for a Step that couldn't be started or waited for.
void writeStartFailure(std::ostream &log, std::string_view shown_name, std::size_t number, const StepStartError &error);

// The line for a Step that failed. result is that of a Step which exited with
// another code than 0 or was killed by a signal, not of an interrupted one.
void writeFailure(std::ostream &log, std::string_view shown_name, std::size_t number, const StepResult &result);

// The line for a run that an interrupt ended: "notch: interrupted".
void writeInterrupted(std::ostream &log);

// The line for Targets that are stopped because another one failed: "notch:
// stopping '<a>', '<b>'". shown_names are the Targets that started and haven't
// finished, without the failed one, in the order to name them. Writes nothing when
// shown_names is empty.
void writeStopping(std::ostream &log, std::span<const std::string> shown_names);

// The summary that ends a run with --keep-going in which a Target failed: "notch:
// failed: '<a>', '<b>'", and then "notch: skipped: '<a>', '<b>'" when skipped isn't
// empty. failed isn't empty. Both hold shown names in Run order, and are written in
// the order given. A Parallel Target is never in failed: its listed Targets are. A
// skipped one is in skipped itself, without the Targets that it would have started.
void writeSummary(std::ostream &log, std::span<const std::string> failed, std::span<const std::string> skipped);

}  // namespace notch

#endif  // NOTCH_STEP_REPORT_H_
