#ifndef NOTCH_STEP_REPORT_H_
#define NOTCH_STEP_REPORT_H_

// Internal to notch_core: the echo and failure lines of a Step, which
// runTargets and runParallel both write. Every function writes its line to log and
// flushes it. shown_name is the Target's name as the run shows it, and number is
// that of the Step in its Target, counted from 1.

#include <cstddef>
#include <ostream>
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

}  // namespace notch

#endif  // NOTCH_STEP_REPORT_H_
