#include "notch/step_report.h"

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <ostream>
#include <span>
#include <string>
#include <string_view>

#include "notch/prefixed_output.h"
#include "notch/process.h"

namespace notch {
namespace {

// SIGINT, also on Windows, where a failure line looks the same.
constexpr int kInterruptSignal = 2;

// Starts the failure line of a Target.
std::ostream &startFailureLine(std::ostream &log, std::string_view shown_name) {
    return log << "notch: target '" << shown_name << "' failed: ";
}

// Ends a line with names, which isn't empty: "'<a>', '<b>'".
void writeNames(std::ostream &log, std::span<const std::string> names) {
    const char *separator = "";
    for (const std::string &name : names) {
        log << separator << "'" << name << "'";
        separator = ", ";
    }
    log << '\n';
}

}  // namespace

void writeEcho(std::ostream &log, std::string_view shown_name, std::string_view step) {
    log << "> " << shown_name << ": " << step << '\n'
        << std::flush;
}

void writeUpToDate(std::ostream &log, std::string_view shown_name) {
    log << "> " << shown_name << ": up to date\n"
        << std::flush;
}

void writeUnmatchedInput(std::ostream &log, std::string_view shown_name, std::string_view entry) {
    log << "notch: warning: input '" << entry << "' of target '" << shown_name << "' matches no file, so it always runs\n"
        << std::flush;
}

void writeUnmatchedSharedInput(std::ostream &log, std::string_view project, std::string_view entry) {
    log << "notch: warning: input '" << entry << "' of project '" << project << "' matches no file, so targets that use it always run\n"
        << std::flush;
}

void writeUnreadableInput(std::ostream &log, std::string_view shown_name, std::string_view path, std::string_view reason) {
    log << "notch: warning: cannot read input '" << path << "' of target '" << shown_name << "': " << reason << '\n'
        << std::flush;
}

void writeStoreProblem(std::ostream &log, const std::filesystem::path &path, std::string_view reason) {
    // string() would give the ANSI code page on Windows, and throw for what isn't in it.
    const std::u8string text = path.u8string();

    log << "notch: warning: cannot update " << std::string(text.begin(), text.end()) << ": " << reason << '\n'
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

void writeEndedWhileNeeded(std::ostream &log, std::string_view shown_name) {
    startFailureLine(log, shown_name) << "it ended while other targets need it\n"
                                      << std::flush;
}

void writeNotReady(std::ostream &log, std::string_view shown_name, std::chrono::seconds timeout) {
    startFailureLine(log, shown_name) << "not ready after " << timeout.count() << " seconds\n"
                                      << std::flush;
}

void writeCheckStartFailure(std::ostream &log, std::string_view shown_name, const StepStartError &error) {
    startFailureLine(log, shown_name) << "cannot run its ready check: " << error.what() << '\n'
                                      << std::flush;
}

void writeLastCheck(std::ostream &log, std::string_view shown_name, std::size_t name_width, const LastCheck &check) {
    log << "notch: the last ready check of '" << shown_name << "' ";
    if (!check.result) {
        log << "was still running\n";
    } else if (check.result->end == StepResult::End::kExited) {
        log << "exited with " << check.result->code << '\n';
    } else {
        // The result of an interrupted check has no signal number.
        const bool interrupted = check.result->end == StepResult::End::kInterrupted;
        log << "was killed by signal " << (interrupted ? kInterruptSignal : check.result->code) << '\n';
    }

    PrefixedOutput output(shown_name, name_width, log);
    for (const std::string_view text : {std::string_view(check.out), std::string_view(check.err)}) {
        output.write(text);
        output.finish();
    }

    log << std::flush;
}

void writeInterrupted(std::ostream &log) {
    log << "notch: interrupted\n"
        << std::flush;
}

void writeStopping(std::ostream &log, std::span<const std::string> shown_names) {
    if (shown_names.empty()) return;

    writeNames(log << "notch: stopping ", shown_names);
    log << std::flush;
}

void writeSummary(std::ostream &log, std::span<const std::string> failed, std::span<const std::string> skipped) {
    writeNames(log << "notch: failed: ", failed);
    if (!skipped.empty()) {
        writeNames(log << "notch: skipped: ", skipped);
    }
    log << std::flush;
}

}  // namespace notch
