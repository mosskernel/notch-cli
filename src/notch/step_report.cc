#include "notch/step_report.h"

#include <cstddef>
#include <ostream>
#include <string_view>

#include "notch/process.h"

namespace notch {
namespace {

// Starts the failure line of a Target.
std::ostream &startFailureLine(std::ostream &log, std::string_view shown_name) {
    return log << "notch: target '" << shown_name << "' failed: ";
}

}  // namespace

void writeEcho(std::ostream &log, std::string_view shown_name, std::string_view step) {
    log << "> " << shown_name << ": " << step << '\n'
        << std::flush;
}

void writeStartFailure(std::ostream &log, std::string_view shown_name, std::size_t number, const StepStartError &error) {
    startFailureLine(log, shown_name) << "cannot run step " << number << ": " << error.what() << '\n'
                                      << std::flush;
}

void writeFailure(std::ostream &log, std::string_view shown_name, std::size_t number, const StepResult &result) {
    const char *how = result.end == StepResult::End::kSignaled ? " was killed by signal " : " exited with ";

    startFailureLine(log, shown_name) << "step " << number << how << result.code << '\n'
                                      << std::flush;
}

void writeInterrupted(std::ostream &log) {
    log << "notch: interrupted\n"
        << std::flush;
}

}  // namespace notch
