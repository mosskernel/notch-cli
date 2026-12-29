#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <fcntl.h>
#include <io.h>
#include <windows.h>
// After windows.h, which it needs.
#include <shellapi.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <gtest/gtest.h>

#include "notch/cli.h"
#include "notch/parallel_run.h"
#include "notch/process.h"
#include "notch/project.h"
#include "target_check_test_support.h"
#include "test_support.h"

namespace notch {
namespace {

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;
using std::chrono::seconds;

// The Steps in these tests run this test executable itself. With kChildVariable
// set it acts as the named program and exits before GoogleTest starts. Its last
// argument, which is the whole Step when it stands in for the Shell, is what the
// program works with.
constexpr const char *kChildVariable = "NOTCH_TEST_GROUP_CHILD";

// The program that a "leave" or "hold" child starts.
constexpr const char *kGrandchildVariable = "NOTCH_TEST_GROUP_GRANDCHILD";

// More than any pipe holds.
constexpr std::size_t kFloodSize = 2 * 1024 * 1024;

// A grace period, or a time to wait, that passes only when something is broken.
constexpr seconds kLong(60);

// A grace period that is meant to pass.
constexpr milliseconds kShort(300);

// How long a child that waits to be stopped lives at most, so that a failing test
// leaves nothing behind for long.
constexpr DWORD kChildLife = 90 * 1000;

// The exit code of a console process ended by Ctrl-C or Ctrl-Break.
constexpr DWORD kControlCExit = 0xC000013A;

void writeAll(DWORD stream, std::string_view text) {
    const HANDLE handle = GetStdHandle(stream);
    while (!text.empty()) {
        DWORD written = 0;
        if (WriteFile(handle, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) == FALSE) {
            ExitProcess(90);
        }

        text.remove_prefix(written);
    }
}

std::string toUtf8(const std::wstring &text) {
    const std::u8string utf8 = std::filesystem::path(text).u8string();
    return std::string(utf8.begin(), utf8.end());
}

std::wstring toWide(const std::string &ascii) {
    return std::wstring(ascii.begin(), ascii.end());
}

std::string variable(const char *name) {
    char value[256] = {};
    const DWORD length = GetEnvironmentVariableA(name, value, static_cast<DWORD>(sizeof(value)));
    return std::string(value, length < sizeof(value) ? length : 0);
}

std::filesystem::path testExecutable() {
    std::wstring file(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, file.data(), static_cast<DWORD>(file.size()));
    file.resize(length);

    return std::filesystem::path(file);
}

std::string contentOf(const std::filesystem::path &file) {
    std::ifstream stream(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

// Waits until condition holds, for at most kLong. Returns whether it does.
bool waitFor(const std::function<bool()> &condition) {
    const Clock::time_point give_up = Clock::now() + kLong;
    while (!condition()) {
        if (Clock::now() > give_up) return false;

        Sleep(5);
    }

    return true;
}

bool fileExists(const std::filesystem::path &file) {
    return GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES;
}

// A Shell that is this executable: the Step is the argument of the child program.
Shell childShell() {
    return Shell{ShellKind::kSh, testExecutable()};
}

// The env that makes a Step act as program, and what that starts as grandchild.
std::map<std::string, std::string> as(const std::string &program, const std::string &grandchild = "none") {
    return {{kChildVariable, program}, {kGrandchildVariable, grandchild}};
}

// Everything that next gave.
struct Seen {
    std::map<ProcessGroup::StepId, std::string> out;
    std::map<ProcessGroup::StepId, std::string> err;
    std::map<ProcessGroup::StepId, StepResult> ended;
    std::map<ProcessGroup::StepId, std::string> out_at_end;  // out when Ended came
    std::vector<ProcessGroup::StepId> killed;
    std::size_t end_count = 0;
    int interrupts = 0;
    int timed_out = 0;
    bool finished = false;  // next returned std::nullopt
};

// Whether any event was about Step id.
bool sawStep(const Seen &seen, ProcessGroup::StepId id) {
    return seen.out.contains(id) || seen.err.contains(id) || seen.ended.contains(id) ||
           std::find(seen.killed.begin(), seen.killed.end(), id) != seen.killed.end();
}

// Handles one event.
void see(ProcessGroup &group, Seen &seen, std::optional<Clock::time_point> until = std::nullopt) {
    const std::optional<ProcessGroup::Event> event = group.next(until);
    if (!event) {
        seen.finished = true;
    } else if (const auto *output = std::get_if<ProcessGroup::Output>(&*event)) {
        std::string &text = output->stream == OutputStream::kOut ? seen.out[output->id] : seen.err[output->id];
        text += output->bytes;
    } else if (const auto *ended = std::get_if<ProcessGroup::Ended>(&*event)) {
        ++seen.end_count;
        seen.ended.insert_or_assign(ended->id, ended->result);
        seen.out_at_end[ended->id] = seen.out[ended->id];
    } else if (const auto *killed = std::get_if<ProcessGroup::Killed>(&*event)) {
        seen.killed.push_back(killed->id);
    } else if (std::holds_alternative<ProcessGroup::Interrupted>(*event)) {
        ++seen.interrupts;
    } else if (std::holds_alternative<ProcessGroup::TimedOut>(*event)) {
        ++seen.timed_out;
    }
}

// Until next gives TimedOut for until.
void seeUntilTimedOut(ProcessGroup &group, Seen &seen, Clock::time_point until) {
    const int before = seen.timed_out;
    while (seen.timed_out == before && !seen.finished) {
        see(group, seen, until);
    }
}

void seeUntilEnded(ProcessGroup &group, Seen &seen, std::size_t count) {
    while (seen.end_count < count && !seen.finished) {
        see(group, seen);
    }
}

// Until Step id wrote text to stdout.
void seeUntilOutput(ProcessGroup &group, Seen &seen, ProcessGroup::StepId id, std::string_view text) {
    while (seen.out[id].find(text) == std::string::npos && !seen.finished) {
        see(group, seen);
    }
}

void seeAll(ProcessGroup &group, Seen &seen) {
    while (!seen.finished) {
        see(group, seen);
    }
}

// How many handles this process has open.
DWORD openHandles() {
    DWORD count = 0;
    GetProcessHandleCount(GetCurrentProcess(), &count);
    return count;
}

// How many handles more than before still count as none left behind, since Windows opens
// some of its own, such as for the threads that it waits with.
constexpr DWORD kHandleMargin = 15;

// Calls next until no more handles are open than before. That can take a moment, since a
// job may become empty just after its Shell ended. Returns whether it came to that.
bool handlesGoBackTo(ProcessGroup &group, Seen &seen, DWORD before) {
    return waitFor([&] {
        seeUntilTimedOut(group, seen, Clock::now());
        return openHandles() < before + kHandleMargin;
    });
}

// How many pipes there are for the output of this process's Steps, by the names that
// ProcessGroup gives them. A pipe is there until both of its ends are closed.
std::size_t openOutputPipes() {
    const std::wstring prefix = L"notch-" + std::to_wstring(GetCurrentProcessId()) + L"-";
    WIN32_FIND_DATAW pipe{};
    const HANDLE search = FindFirstFileW(L"\\\\.\\pipe\\*", &pipe);
    if (search == INVALID_HANDLE_VALUE) return 0;

    std::size_t count = 0;
    do {
        if (std::wstring_view(pipe.cFileName).starts_with(prefix)) {
            ++count;
        }
    } while (FindNextFileW(search, &pipe) != FALSE);

    FindClose(search);
    return count;
}

// How many Steps runFreedSteps starts.
constexpr std::size_t kFreedSteps = 12;

// Runs kFreedSteps short Steps in cwd, one after another, and calls next until the group
// has freed them. Returns whether it did.
bool runFreedSteps(ProcessGroup &group, Seen &seen, const std::filesystem::path &cwd) {
    DWORD before = 0;
    for (std::size_t count = 0; count < kFreedSteps; ++count) {
        // The first ones also start the threads that Windows waits with. The ones after
        // them would leave at least three handles each: a job, a process and a stdin.
        if (count == 2) {
            seeUntilTimedOut(group, seen, Clock::now());
            before = openHandles();
        }
        group.start(childShell(), "x", cwd, as("streams"));
        seeUntilEnded(group, seen, seen.end_count + 1);
    }

    return handlesGoBackTo(group, seen, before);
}

// Starts this executable as program, with flags for CreateProcessW, and the current
// folder and environment of this process. Returns its process handle, or nullptr.
HANDLE startSelf(const std::string &program, const std::string &argument, DWORD flags, bool inherit) {
    const ScopedEnvironmentVariable child(kChildVariable, program);
    std::wstring command_line = L"\"" + testExecutable().native() + L"\" \"" + toWide(argument) + L"\"";

    STARTUPINFOW startup{};
    startup.cb = static_cast<DWORD>(sizeof(startup));
    PROCESS_INFORMATION process{};
    if (CreateProcessW(nullptr, command_line.data(), nullptr, nullptr, inherit ? TRUE : FALSE, flags, nullptr, nullptr, &startup, &process) == FALSE) {
        return nullptr;
    }

    CloseHandle(process.hThread);
    return process.hProcess;
}

// Child programs.

BOOL WINAPI ignoreBreak(DWORD type) {
    return type == CTRL_BREAK_EVENT ? TRUE : FALSE;
}

BOOL WINAPI endPolitely(DWORD type) {
    if (type != CTRL_BREAK_EVENT) return FALSE;

    writeAll(STD_OUTPUT_HANDLE, "bye");
    ExitProcess(0);
}

// Stops after a while, long enough for a test to press a key meanwhile.
BOOL WINAPI endSlowly(DWORD type) {
    if (type != CTRL_BREAK_EVENT) return FALSE;

    writeAll(STD_OUTPUT_HANDLE, "asked\n");
    Sleep(3000);
    writeAll(STD_OUTPUT_HANDLE, "bye\n");
    ExitProcess(0);
}

// Says that it was asked to stop, but goes on.
BOOL WINAPI goOn(DWORD type) {
    if (type != CTRL_BREAK_EVENT) return FALSE;

    writeAll(STD_OUTPUT_HANDLE, "asked\n");
    return TRUE;
}

// Holds the file argument as long as this process lives, so that a test can see when
// it is gone.
void holdFile(const std::string &argument) {
    const HANDLE file = CreateFileW(toWide(argument).c_str(), GENERIC_WRITE, FILE_SHARE_DELETE, nullptr, CREATE_ALWAYS,
                                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        ExitProcess(91);
    }
}

// Holds the file argument, writes "ready" and waits to be stopped.
void stay(const std::string &argument) {
    holdFile(argument);
    writeAll(STD_OUTPUT_HANDLE, "ready");
    Sleep(kChildLife);
}

// Holds the file argument and never stops writing to both streams.
void babble(const std::string &argument) {
    holdFile(argument);
    const std::string text(100, 'b');
    const ULONGLONG give_up = GetTickCount64() + kChildLife;
    while (GetTickCount64() < give_up) {
        writeAll(STD_OUTPUT_HANDLE, text);
        writeAll(STD_ERROR_HANDLE, text);
    }
}

// Writes its process id as a line, waits for the file argument, writes "done" and exits
// with what this returns.
UINT awaitFile(const std::string &argument) {
    writeAll(STD_OUTPUT_HANDLE, std::to_string(GetCurrentProcessId()) + "\n");
    if (!waitFor([&] { return fileExists(toWide(argument)); })) {
        return 98;
    }

    writeAll(STD_OUTPUT_HANDLE, "done");
    return 4;
}

// Creates <argument>.txt and waits for the file of the other of "a" and "b".
void meet(const std::string &argument) {
    std::ofstream(argument + ".txt").close();
    const std::filesystem::path other = argument == "a" ? "b.txt" : "a.txt";
    if (!waitFor([&] { return fileExists(other); })) {
        ExitProcess(92);
    }
}

DWORD WINAPI readInput(void * /*context*/) {
    char byte = 0;
    DWORD count = 0;
    ReadFile(GetStdHandle(STD_INPUT_HANDLE), &byte, 1, &count, nullptr);
    return 0;
}

// Writes whether reading stdin gives anything, its end included, within a second.
void tryInput() {
    const HANDLE thread = CreateThread(nullptr, 0, readInput, nullptr, 0, nullptr);
    writeAll(STD_OUTPUT_HANDLE, WaitForSingleObject(thread, 1000) == WAIT_TIMEOUT ? "silent" : "input");
}

// Starts the grandchild and waits until it is there.
HANDLE startGrandchild(const std::string &argument) {
    const HANDLE process = startSelf(variable(kGrandchildVariable), argument, 0, true);
    if (process == nullptr || !waitFor([&] { return fileExists(toWide(argument)); })) {
        ExitProcess(94);
    }

    return process;
}

// Holds the file argument until the file "release" is there. Never writes.
void stayUntilReleased(const std::string &argument) {
    holdFile(argument);
    const ULONGLONG give_up = GetTickCount64() + kChildLife;
    while (!fileExists("release") && GetTickCount64() < give_up) {
        Sleep(5);
    }
}

// Writes its process id as a line, holds the file argument until the file "release" is
// there, and then writes "late".
void writeOnceReleased(const std::string &argument) {
    writeAll(STD_OUTPUT_HANDLE, std::to_string(GetCurrentProcessId()) + "\n");
    stayUntilReleased(argument);
    writeAll(STD_OUTPUT_HANDLE, "late");
}

// Starts the grandchild without this process's streams, and waits until it is there.
void startGrandchildWithoutStreams(const std::string &argument) {
    // Windows gives a console program copies of these, also when it inherits no handles.
    for (const DWORD stream : {STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE}) {
        SetStdHandle(stream, nullptr);
    }

    const HANDLE process = startSelf(variable(kGrandchildVariable), argument, 0, false);
    if (process == nullptr || !waitFor([&] { return fileExists(toWide(argument)); })) {
        ExitProcess(88);
    }
}

// Acts as the Service mail, or as its ready check, which has the same env: that one has
// "check" as its argument, and fails until the Service holds its file. The Service waits
// for a check that failed before it does that, so at least two checks run.
void serve(const std::string &argument) {
    if (argument == "check") {
        writeAll(STD_OUTPUT_HANDLE, "checked\n");
        if (fileExists("mail")) return;

        std::ofstream("refused").close();
        ExitProcess(5);
    }

    SetConsoleCtrlHandler(endPolitely, TRUE);
    if (!waitFor([] { return fileExists("refused"); })) {
        ExitProcess(97);
    }

    holdFile(argument);
    Sleep(kChildLife);
}

// Writes a line, and exits with 0 only while the Service mail runs.
void seed() {
    writeAll(STD_OUTPUT_HANDLE, "seeded\n");
    if (!fileExists("mail")) {
        ExitProcess(6);
    }
}

// The drivers use a ProcessGroup of their own, in a process that a test can send a
// Ctrl-C, or end. They return the exit code: 0 when all is well.

void pressCtrlC() {
    GenerateConsoleCtrlEvent(CTRL_C_EVENT, 0);
}

// Gets two Ctrl-C and a Ctrl-Break while a Step runs that would end by Ctrl-C.
UINT driveInterrupts() {
    ProcessGroup group(kLong);
    Seen seen;
    group.start(childShell(), "alive", {}, as("stubborn"));
    seeUntilOutput(group, seen, 0, "ready");

    for (int count = 1; count <= 2; ++count) {
        pressCtrlC();
        while (seen.interrupts < count && seen.end_count == 0) {
            see(group, seen);
        }
    }
    if (seen.end_count > 0) return 1;

    GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, 0);
    while (seen.interrupts < 3 && seen.end_count == 0) {
        see(group, seen);
    }
    if (seen.end_count > 0) return 2;

    group.killAll();
    seeAll(group, seen);
    return seen.interrupts == 3 && seen.killed.empty() ? 0 : 3;
}

// Gets two Ctrl-C after Steps were freed, asks the others to stop on the first one and
// kills them on the second one.
UINT driveInterruptsAfterFreedSteps() {
    ProcessGroup group(kLong);
    Seen seen;
    const ProcessGroup::StepId first = group.start(childShell(), "one", {}, as("stubborn"));
    if (!runFreedSteps(group, seen, {})) return 1;

    const ProcessGroup::StepId last = group.start(childShell(), "two", {}, as("stubborn"));
    seeUntilOutput(group, seen, first, "ready");
    seeUntilOutput(group, seen, last, "ready");

    pressCtrlC();
    while (seen.interrupts < 1 && seen.end_count == kFreedSteps) {
        see(group, seen);
    }
    group.askToStop(StopRequest::kInterrupt);

    pressCtrlC();
    while (seen.interrupts < 2 && seen.end_count == kFreedSteps) {
        see(group, seen);
    }
    if (seen.end_count != kFreedSteps) return 2;

    group.killAll();
    seeAll(group, seen);
    return seen.interrupts == 2 && seen.end_count == kFreedSteps + 2 && seen.killed.empty() ? 0 : 3;
}

// Gets a Ctrl-C while the group is stopping, and kills on it.
UINT driveInterruptWhileStopping() {
    ProcessGroup group(kLong);
    Seen seen;
    group.start(childShell(), "alive", {}, as("stubborn"));
    seeUntilOutput(group, seen, 0, "ready");
    group.askToStop(StopRequest::kInterrupt);
    pressCtrlC();
    while (seen.interrupts == 0 && !seen.finished) {
        see(group, seen);
    }
    if (seen.end_count > 0) return 1;

    group.killAll();
    seeAll(group, seen);
    return seen.interrupts == 1 && seen.end_count == 1 && seen.killed.empty() ? 0 : 2;
}

// Gets a Ctrl-C while next waits until a moment that is far away.
UINT driveInterruptWhileWaiting() {
    ProcessGroup group(kLong);
    Seen seen;
    pressCtrlC();
    see(group, seen, Clock::now() + kLong);

    return seen.interrupts == 1 && seen.timed_out == 0 ? 0 : 1;
}

// Destroys a group that got a Ctrl-C which next never gave.
UINT driveMissedInterrupt() {
    {
        const ProcessGroup group(kLong);
        pressCtrlC();
        Sleep(500);
    }

    // Reached only for a moment, if the Ctrl-C comes this late.
    Sleep(10000);
    return 1;
}

// Gets a Ctrl-C after the group is gone.
UINT driveInterruptAfterwards() {
    {
        const ProcessGroup group(kLong);
    }

    pressCtrlC();
    Sleep(10000);
    return 1;
}

// Starts a Step and ends without stopping it.
UINT driveSuddenEnd(bool with_end_notch) {
    ProcessGroup group(kLong);
    Seen seen;
    group.start(childShell(), "alive", {}, as("stubborn"));
    seeUntilOutput(group, seen, 0, "ready");

    if (with_end_notch) {
        group.endNotch();
    }

    TerminateProcess(GetCurrentProcess(), 7);
    return 8;
}

// Stops a Step without a console to send Ctrl-Break on.
UINT driveWithoutConsole() {
    ProcessGroup group(kShort);
    Seen seen;
    group.start(childShell(), "alive", {}, as("stubborn"));
    seeUntilOutput(group, seen, 0, "ready");
    group.askToStop(StopRequest::kEnd);
    seeAll(group, seen);
    return seen.end_count == 1 && seen.killed.size() == 1 ? 0 : 1;
}

// Where a driver that runs Targets leaves what they and notch wrote, since it has
// no streams of its own.
constexpr const char *kOutFile = "out.txt";
constexpr const char *kLogFile = "log.txt";

// Keeps what is written, also in kOutFile, and does an action once, when text has been
// flushed.
class ReactingBuffer : public std::stringbuf {
public:
    ReactingBuffer(std::string text, std::function<void()> action)
        : text_(std::move(text)), action_(std::move(action)) {}

protected:
    int sync() override {
        std::ofstream(kOutFile, std::ios::binary) << str();
        if (action_ && str().find(text_) != std::string::npos) {
            std::exchange(action_, nullptr)();
        }

        return 0;
    }

private:
    std::string text_;
    std::function<void()> action_;
};

// Long for a Step that stops, but over before runDriver gives up.
constexpr seconds kDriverGrace(20);

// Runs two Targets, with one Step each, which act as first and second, and does action
// once text is in their output. Returns that output, or nothing when the run wasn't
// interrupted or had to kill something after the grace period.
std::string outputOfInterruptedRun(const std::string &first, const std::string &second,
                                   const std::string &text, const std::function<void()> &action) {
    const std::vector<Target> targets = {Target{"first", "", {"first"}, {}, as(first), {}}, Target{"second", "", {"second"}, {}, as(second), {}}};
    const std::filesystem::path root = std::filesystem::current_path();
    const std::vector<ParallelStage> stages = {{{{"first", &targets[0], root}, {"second", &targets[1], root}}, {}}};
    ParallelOptions options;
    options.grace_period = kDriverGrace;
    ReactingBuffer buffer(text, action);
    std::ostream out(&buffer);
    std::ofstream log(kLogFile, std::ios::binary);

    AlwaysRun check;
    const int code = runParallel(stages, 6, options, check, childShell(), out, log).exit_code;
    if (code != kExitInterrupted || contentOf(kLogFile).find("notch: killed") != std::string::npos) return {};

    return buffer.str();
}

// Gets a Ctrl-C while the first Step stops because the second one was interrupted. It
// stands for the Ctrl-Break that ended the second one, which reaches notch later.
UINT driveKeyPressThatEndedAStep() {
    const std::string output = outputOfInterruptedRun("slow", "interrupted", "asked", [] {
        pressCtrlC();
        Sleep(500);
    });

    return output.find("bye") != std::string::npos ? 0 : 1;
}

// Gets a further Ctrl-C after that one, without which the first Step goes on.
UINT driveFurtherKeyPress() {
    const std::string output = outputOfInterruptedRun("endless", "interrupted", "asked", [] {
        pressCtrlC();
        Sleep(500);
        pressCtrlC();
    });

    return output.find("asked") != std::string::npos ? 0 : 1;
}

// Gets one real Ctrl-Break, which goes to every process on the console.
UINT driveCtrlBreak() {
    const std::string output = outputOfInterruptedRun("slow", "sleep", "started", [] {
        waitFor([] { return fileExists("first") && fileExists("second"); });
        GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, 0);
    });

    return output.find("bye") != std::string::npos ? 0 : 1;
}

// Runs the Service mail, with "check" as its ready check, and the Target seed, which needs
// it. The Step of each is its name, and mail and its check act as service. Leaves what the
// run wrote in kOutFile and kLogFile, and returns its exit code.
UINT driveService(const std::string &service, seconds ready_timeout) {
    Target mail{"mail", "", {"mail"}, {}, as(service), {}};
    mail.ready = "check";
    mail.ready_timeout = ready_timeout;
    const Target needing{"seed", "", {"seed"}, {}, as("seed"), {}};

    const std::filesystem::path root = std::filesystem::current_path();
    StageTarget needed_service{"mail", &mail, root};
    needed_service.is_needed_service = true;
    StageTarget dependent{"seed", &needing, root};
    dependent.needs.push_back(&mail);
    const std::vector<ParallelStage> stages = {ParallelStage{{needed_service}, {}}, ParallelStage{{dependent}, {&mail}}};

    ParallelOptions options;
    options.grace_period = kDriverGrace;
    ReactingBuffer buffer("", nullptr);
    std::ostream out(&buffer);
    std::ofstream log(kLogFile, std::ios::binary);

    AlwaysRun check;
    return static_cast<UINT>(runParallel(stages, 4, options, check, childShell(), out, log).exit_code);
}

UINT drive(const std::string &driver) {
    // A process group of its own, as some test runners use, starts without Ctrl-C.
    SetConsoleCtrlHandler(nullptr, FALSE);

    if (driver == "interrupts") return driveInterrupts();
    if (driver == "interrupts-after-freed-steps") return driveInterruptsAfterFreedSteps();
    if (driver == "interrupt-while-stopping") return driveInterruptWhileStopping();
    if (driver == "interrupt-while-waiting") return driveInterruptWhileWaiting();
    if (driver == "missed-interrupt") return driveMissedInterrupt();
    if (driver == "interrupt-afterwards") return driveInterruptAfterwards();
    if (driver == "end-notch") return driveSuddenEnd(true);
    if (driver == "killed") return driveSuddenEnd(false);
    if (driver == "without-console") return driveWithoutConsole();
    if (driver == "key-press-that-ended-a-step") return driveKeyPressThatEndedAStep();
    if (driver == "further-key-press") return driveFurtherKeyPress();
    if (driver == "ctrl-break") return driveCtrlBreak();
    if (driver == "service") return driveService("service", kLong);
    if (driver == "service-never-ready") return driveService("sleep", seconds(1));

    return 95;
}

std::string lastArgument() {
    int count = 0;
    wchar_t **arguments = CommandLineToArgvW(GetCommandLineW(), &count);
    if (arguments == nullptr || count == 0) return {};

    const std::string last = toUtf8(arguments[count - 1]);
    LocalFree(arguments);
    return last;
}

// Acts as the program named by kChildVariable and exits, or returns false when it
// isn't set.
bool runAsChild() {
    const std::string program = variable(kChildVariable);
    if (program.empty()) return false;

    const std::string argument = lastArgument();
    if (program == "streams") {
        writeAll(STD_OUTPUT_HANDLE, "out " + argument);
        writeAll(STD_ERROR_HANDLE, "err " + argument);
        ExitProcess(3);
    } else if (program == "bytes") {
        writeAll(STD_OUTPUT_HANDLE, std::string_view("a\0b\r\n\n", 6));
    } else if (program == "flood") {
        writeAll(STD_ERROR_HANDLE, std::string(kFloodSize, 'e'));
        writeAll(STD_OUTPUT_HANDLE, std::string(kFloodSize, 'o'));
    } else if (program == "where") {
        writeAll(STD_OUTPUT_HANDLE, toUtf8(std::filesystem::current_path().native()));
        writeAll(STD_ERROR_HANDLE, variable("NOTCH_TEST_VALUE") + variable("NOTCH_TEST_INHERITED"));
    } else if (program == "meet") {
        meet(argument);
    } else if (program == "input") {
        tryInput();
    } else if (program == "sleep") {
        stay(argument);
    } else if (program == "stubborn") {
        SetConsoleCtrlHandler(ignoreBreak, TRUE);
        stay(argument);
    } else if (program == "polite") {
        SetConsoleCtrlHandler(endPolitely, TRUE);
        stay(argument);
    } else if (program == "slow") {
        SetConsoleCtrlHandler(endSlowly, TRUE);
        // A whole line, since notch holds back an incomplete one.
        writeAll(STD_OUTPUT_HANDLE, "started\n");
        stay(argument);
    } else if (program == "endless") {
        SetConsoleCtrlHandler(goOn, TRUE);
        stay(argument);
    } else if (program == "interrupted") {
        // Not before the first Step can handle the request to stop.
        waitFor([] { return fileExists("first"); });
        ExitProcess(kControlCExit);
    } else if (program == "babble") {
        babble(argument);
    } else if (program == "await") {
        ExitProcess(awaitFile(argument));
    } else if (program == "service") {
        serve(argument);
    } else if (program == "seed") {
        seed();
    } else if (program == "leave") {
        // The grandchild keeps both pipes open.
        startGrandchild(argument);
        writeAll(STD_OUTPUT_HANDLE, std::string(kFloodSize, 'o') + "last");
    } else if (program == "hold") {
        WaitForSingleObject(startGrandchild(argument), kChildLife);
    } else if (program == "leave-without-streams") {
        startGrandchildWithoutStreams(argument);
    } else if (program == "until-released") {
        stayUntilReleased(argument);
    } else if (program == "late") {
        writeOnceReleased(argument);
    } else if (program == "drive") {
        ExitProcess(drive(argument));
    } else {
        ExitProcess(93);
    }

    ExitProcess(0);
}

// Initialized before main, so a child never reaches GoogleTest.
[[maybe_unused]] const bool kIsChild = runAsChild();

// Runs a driver in a console of its own, or without one, in cwd. Returns its exit code.
DWORD runDriver(const std::string &driver, const std::filesystem::path &cwd, DWORD flags = CREATE_NO_WINDOW) {
    const ScopedCurrentPath current(cwd);
    const HANDLE process = startSelf("drive", driver, flags, false);
    if (process == nullptr) return 96;

    DWORD exit_code = 97;
    if (WaitForSingleObject(process, static_cast<DWORD>(milliseconds(kLong).count())) == WAIT_OBJECT_0) {
        GetExitCodeProcess(process, &exit_code);
    } else {
        TerminateProcess(process, 97);
    }
    CloseHandle(process);
    return exit_code;
}

void CALLBACK giveUp(void * /*context*/, BOOLEAN /*timed_out*/) {
    writeAll(STD_ERROR_HANDLE, "the test hangs\n");
    TerminateProcess(GetCurrentProcess(), 99);
}

class ProcessGroupWindowsTest : public testing::Test {
protected:
    ProcessGroupWindowsTest() {
        // Ctrl-Break needs a console, which a test runner may not have.
        if (GetConsoleCP() == 0) {
            AllocConsole();
        }

        CreateTimerQueueTimer(&timer_, nullptr, giveUp, nullptr, 180 * 1000, 0, WT_EXECUTEONLYONCE);
    }

    ~ProcessGroupWindowsTest() override {
        DeleteTimerQueueTimer(nullptr, timer_, INVALID_HANDLE_VALUE);
    }

    bool isGone(const std::string &name) const {
        return waitFor([&] { return !fileExists(dir_.path() / name); });
    }

    // Starts Step 0, which acts as "await", lets it end and waits until its process is
    // gone. Its "done" and its end are then still to be given.
    void startAndEndUnseen(ProcessGroup &group, Seen &seen) const {
        ASSERT_EQ(group.start(childShell(), "go", dir_.path(), as("await")), 0U);
        seeUntilOutput(group, seen, 0, "\n");

        const HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(std::stoul(seen.out[0])));
        ASSERT_NE(process, nullptr);
        dir_.write("go", "");
        const DWORD waited = WaitForSingleObject(process, static_cast<DWORD>(milliseconds(kLong).count()));
        CloseHandle(process);
        ASSERT_EQ(waited, WAIT_OBJECT_0);
    }

    // Checks that 110 Steps, which act as program and of which at_a_time run at the same
    // time, leave no more handles behind than the first 10 of them.
    void expectNoHandlesLeftBehind(const std::string &program, std::size_t at_a_time) const {
        ProcessGroup group(kLong);
        Seen seen;
        const auto run = [&](std::size_t count) {
            for (std::size_t started = 0; started < count; started += at_a_time) {
                for (std::size_t index = 0; index < at_a_time; ++index) {
                    group.start(childShell(), "x", dir_.path(), as(program));
                }
                seeUntilEnded(group, seen, seen.end_count + at_a_time);
            }
        };

        // These also start the threads that Windows waits with.
        run(10);
        seeUntilTimedOut(group, seen, Clock::now());
        const DWORD before = openHandles();
        run(100);

        EXPECT_TRUE(handlesGoBackTo(group, seen, before)) << before << " handles before, " << openHandles() << " after";
        EXPECT_EQ(seen.end_count, 110U);
    }

    // What a driver that runs Targets left in its folder.
    std::string whatItLeft() const {
        std::string text = "files:";
        for (const std::filesystem::directory_entry &entry : std::filesystem::directory_iterator(dir_.path())) {
            text += " " + entry.path().filename().string();
        }

        return text + "\nstdout:\n" + contentOf(dir_.path() / kOutFile) + "\nstderr:\n" + contentOf(dir_.path() / kLogFile);
    }

    const TempDir dir_;

private:
    HANDLE timer_ = nullptr;
};

TEST_F(ProcessGroupWindowsTest, StepGivesItsStreamsApartAndThenItsEnd) {
    ProcessGroup group(kLong);
    Seen seen;

    const ProcessGroup::StepId id = group.start(childShell(), "two words", dir_.path(), as("streams"));
    seeUntilEnded(group, seen, 1);

    EXPECT_EQ(id, 0U);
    EXPECT_EQ(seen.out[id], "out two words");
    EXPECT_EQ(seen.err[id], "err two words");
    EXPECT_EQ(seen.ended.at(id).end, StepResult::End::kExited);
    EXPECT_EQ(seen.ended.at(id).code, 3);
}

TEST_F(ProcessGroupWindowsTest, OutputIsGivenByteForByte) {
    ProcessGroup group(kLong);
    Seen seen;

    group.start(childShell(), "x", dir_.path(), as("bytes"));
    seeUntilEnded(group, seen, 1);

    EXPECT_EQ(seen.out[0], std::string("a\0b\r\n\n", 6));
}

TEST_F(ProcessGroupWindowsTest, StepsRunAtTheSameTime) {
    ProcessGroup group(kLong);
    Seen seen;

    group.start(childShell(), "a", dir_.path(), as("meet"));
    group.start(childShell(), "b", dir_.path(), as("meet"));
    seeUntilEnded(group, seen, 2);

    EXPECT_EQ(seen.ended.at(0).code, 0);
    EXPECT_EQ(seen.ended.at(1).code, 0);
}

TEST_F(ProcessGroupWindowsTest, MoreStepsRunThanWindowsCanWaitForAtOnce) {
    constexpr std::size_t kSteps = 70;
    ProcessGroup group(kLong);
    Seen seen;

    for (std::size_t index = 0; index < kSteps; ++index) {
        ASSERT_EQ(group.start(childShell(), std::to_string(index), dir_.path(), as("streams")), index);
    }
    seeUntilEnded(group, seen, kSteps);

    for (std::size_t index = 0; index < kSteps; ++index) {
        EXPECT_EQ(seen.out[index], "out " + std::to_string(index));
        EXPECT_EQ(seen.err[index], "err " + std::to_string(index));
    }
}

TEST_F(ProcessGroupWindowsTest, StepsCanFillBothStreams) {
    ProcessGroup group(kLong);
    Seen seen;

    group.start(childShell(), "x", dir_.path(), as("flood"));
    group.start(childShell(), "x", dir_.path(), as("flood"));
    seeUntilEnded(group, seen, 2);

    // Not EXPECT_EQ, which would print megabytes on failure.
    for (const ProcessGroup::StepId id : {0U, 1U}) {
        EXPECT_TRUE(seen.out[id] == std::string(kFloodSize, 'o')) << seen.out[id].size() << " bytes";
        EXPECT_TRUE(seen.err[id] == std::string(kFloodSize, 'e')) << seen.err[id].size() << " bytes";
    }
}

TEST_F(ProcessGroupWindowsTest, StepRunsInCwdWithEnvOverTheInheritedOne) {
    const ScopedEnvironmentVariable inherited("NOTCH_TEST_INHERITED", "old");
    const std::filesystem::path sub = dir_.mkdir("sub folder");
    std::map<std::string, std::string> env = as("where");
    env["NOTCH_TEST_VALUE"] = "new ";
    ProcessGroup group(kLong);
    Seen seen;

    group.start(childShell(), "x", sub, env);
    seeUntilEnded(group, seen, 1);

    EXPECT_EQ(seen.out[0], toUtf8(sub.native()));
    EXPECT_EQ(seen.err[0], "new old");
}

TEST_F(ProcessGroupWindowsTest, MissingCwdThrowsNamingTheFolderAndLeavesTheOthersAlone) {
    const std::filesystem::path missing = dir_.path() / "missing";
    ProcessGroup group(kLong);
    Seen seen;

    try {
        group.start(childShell(), "x", missing, as("streams"));
        ADD_FAILURE() << "expected StepStartError";
    } catch (const StepStartError &error) {
        EXPECT_NE(std::string(error.what()).find(toUtf8(missing.native())), std::string::npos) << error.what();
    }
    const ProcessGroup::StepId id = group.start(childShell(), "x", dir_.path(), as("streams"));
    seeUntilEnded(group, seen, 1);
    group.askToStop(StopRequest::kEnd);
    seeAll(group, seen);

    EXPECT_EQ(id, 0U);
    EXPECT_EQ(seen.out[id], "out x");
    EXPECT_EQ(seen.end_count, 1U);
}

TEST_F(ProcessGroupWindowsTest, MissingShellThrows) {
    ProcessGroup group(kLong);

    EXPECT_THROW(group.start(Shell{ShellKind::kSh, dir_.path() / "missing.exe"}, "x", dir_.path(), {}), StepStartError);
}

TEST_F(ProcessGroupWindowsTest, StdinNeitherGivesInputNorEnds) {
    ProcessGroup group(kLong);
    Seen seen;

    group.start(childShell(), "x", dir_.path(), as("input"));
    seeUntilEnded(group, seen, 1);

    EXPECT_EQ(seen.out[0], "silent");
}

TEST_F(ProcessGroupWindowsTest, EndComesAfterTheShellsOutputWhileAChildHoldsThePipes) {
    ProcessGroup group(kLong);
    Seen seen;

    group.start(childShell(), "alive", dir_.path(), as("leave", "sleep"));
    seeUntilEnded(group, seen, 1);

    EXPECT_TRUE(fileExists(dir_.path() / "alive"));
    EXPECT_EQ(seen.ended.at(0).code, 0);
    EXPECT_EQ(std::count(seen.out_at_end[0].begin(), seen.out_at_end[0].end(), 'o'), static_cast<std::ptrdiff_t>(kFloodSize));
    EXPECT_NE(seen.out_at_end[0].find("last"), std::string::npos);
}

TEST_F(ProcessGroupWindowsTest, StopReachesAChildOfAnEndedShell) {
    ProcessGroup group(kLong);
    Seen seen;
    group.start(childShell(), "alive", dir_.path(), as("leave", "polite"));
    seeUntilOutput(group, seen, 0, "ready");
    seeUntilEnded(group, seen, 1);

    group.askToStop(StopRequest::kEnd);
    seeAll(group, seen);

    EXPECT_TRUE(seen.out[0].ends_with("bye"));
    EXPECT_EQ(seen.end_count, 1U);
    EXPECT_TRUE(seen.killed.empty());
    EXPECT_TRUE(isGone("alive"));
}

TEST_F(ProcessGroupWindowsTest, StopReachesAChildOfARunningShell) {
    ProcessGroup group(kLong);
    Seen seen;
    group.start(childShell(), "alive", dir_.path(), as("hold", "polite"));
    seeUntilOutput(group, seen, 0, "ready");

    group.askToStop(StopRequest::kInterrupt);
    seeAll(group, seen);

    EXPECT_EQ(seen.out[0], "readybye");
    EXPECT_EQ(seen.ended.at(0).end, StepResult::End::kInterrupted);
    EXPECT_TRUE(seen.killed.empty());
    EXPECT_TRUE(isGone("alive"));
}

TEST_F(ProcessGroupWindowsTest, WhatIgnoresTheRequestIsKilledAfterTheGracePeriodInStartOrder) {
    ProcessGroup group(kShort);
    Seen seen;
    group.start(childShell(), "one", dir_.path(), as("stubborn"));
    group.start(childShell(), "two", dir_.path(), as("leave", "stubborn"));
    group.start(childShell(), "x", dir_.path(), as("streams"));
    seeUntilOutput(group, seen, 0, "ready");
    seeUntilEnded(group, seen, 2);

    const Clock::time_point asked = Clock::now();
    group.askToStop(StopRequest::kEnd);
    group.askToStop(StopRequest::kInterrupt);
    seeAll(group, seen);

    EXPECT_GE(Clock::now() - asked, kShort);
    EXPECT_EQ(seen.killed, (std::vector<ProcessGroup::StepId>{0, 1}));
    EXPECT_EQ(seen.end_count, 3U);
    EXPECT_TRUE(isGone("one"));
    EXPECT_TRUE(isGone("two"));
}

TEST_F(ProcessGroupWindowsTest, KillAllDuringTheGracePeriodKillsAtOnce) {
    ProcessGroup group(kLong);
    Seen seen;
    group.start(childShell(), "one", dir_.path(), as("stubborn"));
    group.start(childShell(), "two", dir_.path(), as("hold", "stubborn"));
    seeUntilOutput(group, seen, 0, "ready");
    seeUntilOutput(group, seen, 1, "ready");

    const Clock::time_point asked = Clock::now();
    group.askToStop(StopRequest::kEnd);
    group.killAll();
    group.killAll();
    seeAll(group, seen);

    EXPECT_LT(Clock::now() - asked, kLong);
    EXPECT_EQ(seen.end_count, 2U);
    EXPECT_TRUE(seen.killed.empty());
    EXPECT_TRUE(isGone("one"));
    EXPECT_TRUE(isGone("two"));
}

TEST_F(ProcessGroupWindowsTest, StopWithNothingRunningFinishesAtOnceAndStaysFinished) {
    ProcessGroup group(kLong);
    Seen seen;
    group.start(childShell(), "x", dir_.path(), as("streams"));
    seeUntilEnded(group, seen, 1);

    const Clock::time_point asked = Clock::now();
    group.askToStop(StopRequest::kEnd);
    seeAll(group, seen);

    EXPECT_LT(Clock::now() - asked, kLong);
    EXPECT_FALSE(group.next().has_value());
    EXPECT_EQ(seen.end_count, 1U);
}

TEST_F(ProcessGroupWindowsTest, GroupWithoutStepsFinishesOnceItIsStopped) {
    ProcessGroup group(kLong);

    group.askToStop(StopRequest::kEnd);

    EXPECT_FALSE(group.next().has_value());
}

TEST_F(ProcessGroupWindowsTest, DestructorKillsWhatRuns) {
    {
        ProcessGroup group(kLong);
        Seen seen;
        group.start(childShell(), "one", dir_.path(), as("stubborn"));
        group.start(childShell(), "two", dir_.path(), as("leave", "stubborn"));
        group.start(childShell(), "x", dir_.path(), as("flood"));
        seeUntilOutput(group, seen, 0, "ready");
        seeUntilOutput(group, seen, 1, "ready");
    }

    EXPECT_TRUE(isGone("one"));
    EXPECT_TRUE(isGone("two"));
}

// Waiting until a moment.

TEST_F(ProcessGroupWindowsTest, NextGivesTimedOutOnceTheMomentHasPassed) {
    ProcessGroup group(kLong);
    Seen seen;
    group.start(childShell(), "alive", dir_.path(), as("sleep"));
    seeUntilOutput(group, seen, 0, "ready");

    const Clock::time_point until = Clock::now() + kShort;
    see(group, seen, until);

    EXPECT_GE(Clock::now(), until);
    EXPECT_EQ(seen.timed_out, 1);
}

TEST_F(ProcessGroupWindowsTest, AMomentInThePastGivesTimedOutEachTime) {
    ProcessGroup group(kLong);
    Seen seen;

    see(group, seen, Clock::now());
    see(group, seen, Clock::time_point::min());
    see(group, seen, Clock::time_point::min());

    EXPECT_EQ(seen.timed_out, 3);
}

TEST_F(ProcessGroupWindowsTest, AnEventComesBeforeAMomentThatIsFarAway) {
    ProcessGroup group(kLong);
    Seen seen;
    group.start(childShell(), "x", dir_.path(), as("streams"));

    while (seen.end_count == 0 && seen.timed_out == 0) {
        see(group, seen, Clock::time_point::max());
    }

    EXPECT_EQ(seen.out[0], "out x");
    EXPECT_EQ(seen.timed_out, 0);
}

TEST_F(ProcessGroupWindowsTest, WhatHappenedBeforeAMomentInThePastIsLookedAtComesBeforeTimedOut) {
    ProcessGroup group(kLong);
    Seen seen;
    ASSERT_NO_FATAL_FAILURE(startAndEndUnseen(group, seen));

    seeUntilTimedOut(group, seen, Clock::time_point::min());

    EXPECT_TRUE(seen.out[0].ends_with("done")) << seen.out[0];
    ASSERT_EQ(seen.end_count, 1U);
    EXPECT_EQ(seen.ended.at(0).code, 4);
}

TEST_F(ProcessGroupWindowsTest, AStepThatNeverStopsWritingDoesNotHoldUpTimedOut) {
    ProcessGroup group(kLong);
    Seen seen;
    group.start(childShell(), "alive", dir_.path(), as("babble"));
    seeUntilOutput(group, seen, 0, "b");

    seeUntilTimedOut(group, seen, Clock::now());
    seeUntilTimedOut(group, seen, Clock::now() + kShort);
    seeUntilTimedOut(group, seen, Clock::time_point::min());

    EXPECT_EQ(seen.timed_out, 3);
    EXPECT_EQ(seen.end_count, 0U);
}

TEST_F(ProcessGroupWindowsTest, AnEarlierMomentDoesNotGiveAnEarlyTimedOut) {
    ProcessGroup group(kLong);
    Seen seen;
    group.start(childShell(), "alive", dir_.path(), as("babble"));
    seeUntilOutput(group, seen, 0, "b");

    for (int round = 0; round < 10; ++round) {
        // Gives output, most of the time, and leaves its own moment behind.
        see(group, seen, Clock::now());

        const Clock::time_point until = Clock::now() + milliseconds(50);
        seeUntilTimedOut(group, seen, until);
        ASSERT_GE(Clock::now(), until);
    }
}

TEST_F(ProcessGroupWindowsTest, ACallWithoutAMomentNeverGivesTimedOut) {
    ProcessGroup group(kLong);
    Seen seen;
    group.start(childShell(), "alive", dir_.path(), as("babble"));
    seeUntilOutput(group, seen, 0, "b");

    for (int round = 0; round < 10; ++round) {
        see(group, seen, Clock::now());
        const int before = seen.timed_out;
        for (int call = 0; call < 5; ++call) {
            see(group, seen);
        }
        ASSERT_EQ(seen.timed_out, before);
    }
}

TEST_F(ProcessGroupWindowsTest, TimedOutComesWhileTheGroupIsStopping) {
    ProcessGroup group(kLong);
    Seen seen;
    group.start(childShell(), "alive", dir_.path(), as("stubborn"));
    seeUntilOutput(group, seen, 0, "ready");
    group.askToStop(StopRequest::kEnd);

    seeUntilTimedOut(group, seen, Clock::now());
    EXPECT_EQ(seen.timed_out, 1);
    EXPECT_EQ(seen.end_count, 0U);

    group.killAll();
    seeAll(group, seen);
    EXPECT_EQ(seen.end_count, 1U);
    EXPECT_FALSE(group.next(Clock::now()).has_value());
}

TEST_F(ProcessGroupWindowsTest, TheGracePeriodEndsWhileNextWaitsForALaterMoment) {
    ProcessGroup group(kShort);
    Seen seen;
    group.start(childShell(), "alive", dir_.path(), as("stubborn"));
    seeUntilOutput(group, seen, 0, "ready");
    group.askToStop(StopRequest::kEnd);

    const Clock::time_point until = Clock::now() + kLong;
    while (!seen.finished && seen.timed_out == 0) {
        see(group, seen, until);
    }

    EXPECT_EQ(seen.timed_out, 0);
    EXPECT_EQ(seen.killed, (std::vector<ProcessGroup::StepId>{0}));
    EXPECT_EQ(seen.end_count, 1U);
}

TEST_F(ProcessGroupWindowsTest, CtrlCWhileWaitingUntilAMomentIsAnEvent) {
    EXPECT_EQ(runDriver("interrupt-while-waiting", dir_.path()), 0U);
}

// Discarding a Step.

TEST_F(ProcessGroupWindowsTest, DiscardKillsARunningStepAndNoOther) {
    ProcessGroup group(kLong);
    Seen before;
    group.start(childShell(), "one", dir_.path(), as("hold", "stubborn"));
    group.start(childShell(), "two", dir_.path(), as("polite"));
    seeUntilOutput(group, before, 0, "ready");
    seeUntilOutput(group, before, 1, "ready");

    group.discard(0);

    EXPECT_TRUE(isGone("one"));
    EXPECT_TRUE(fileExists(dir_.path() / "two"));

    Seen after;
    seeUntilTimedOut(group, after, Clock::now());
    const ProcessGroup::StepId next_id = group.start(childShell(), "x", dir_.path(), as("streams"));
    seeUntilEnded(group, after, 1);
    group.askToStop(StopRequest::kEnd);
    seeAll(group, after);

    EXPECT_FALSE(sawStep(after, 0));
    EXPECT_EQ(next_id, 2U);
    EXPECT_EQ(after.out[2], "out x");
    EXPECT_TRUE(after.out[1].ends_with("bye"));
    EXPECT_EQ(after.end_count, 2U);
}

TEST_F(ProcessGroupWindowsTest, DiscardKillsWhatAnEndedShellLeftBehind) {
    ProcessGroup group(kLong);
    Seen before;
    group.start(childShell(), "alive", dir_.path(), as("leave", "stubborn"));
    seeUntilEnded(group, before, 1);

    group.discard(0);
    group.discard(0);

    EXPECT_TRUE(isGone("alive"));

    Seen after;
    seeUntilTimedOut(group, after, Clock::now());
    group.askToStop(StopRequest::kEnd);
    seeAll(group, after);
    group.discard(0);

    EXPECT_FALSE(sawStep(after, 0));
    EXPECT_FALSE(group.next().has_value());
}

TEST_F(ProcessGroupWindowsTest, DiscardDropsTheEndThatWasNotGivenYet) {
    ProcessGroup group(kLong);
    Seen before;
    ASSERT_NO_FATAL_FAILURE(startAndEndUnseen(group, before));

    group.discard(0);

    Seen after;
    seeUntilTimedOut(group, after, Clock::now());
    group.askToStop(StopRequest::kEnd);
    seeAll(group, after);
    EXPECT_FALSE(sawStep(after, 0));
}

TEST_F(ProcessGroupWindowsTest, DiscardDropsEventsThatWaitToBeGiven) {
    ProcessGroup group(milliseconds(0));
    Seen before;
    group.start(childShell(), "one", dir_.path(), as("stubborn"));
    group.start(childShell(), "two", dir_.path(), as("stubborn"));
    seeUntilOutput(group, before, 0, "ready");
    seeUntilOutput(group, before, 1, "ready");
    group.askToStop(StopRequest::kEnd);

    // Both are killed at once, so the Killed of the second one waits behind this one.
    Seen after;
    see(group, after);
    ASSERT_EQ(after.killed, (std::vector<ProcessGroup::StepId>{0}));
    group.discard(1);
    seeAll(group, after);

    EXPECT_FALSE(sawStep(after, 1));
    EXPECT_EQ(after.end_count, 1U);
    EXPECT_TRUE(isGone("two"));
}

TEST_F(ProcessGroupWindowsTest, DiscardWhileStoppingEndsTheWaitForThatStep) {
    ProcessGroup group(kLong);
    Seen before;
    group.start(childShell(), "one", dir_.path(), as("stubborn"));
    group.start(childShell(), "two", dir_.path(), as("polite"));
    seeUntilOutput(group, before, 0, "ready");
    seeUntilOutput(group, before, 1, "ready");

    const Clock::time_point asked = Clock::now();
    group.askToStop(StopRequest::kEnd);
    group.discard(0);
    Seen after;
    seeAll(group, after);

    EXPECT_LT(Clock::now() - asked, kLong);
    EXPECT_FALSE(sawStep(after, 0));
    EXPECT_EQ(after.end_count, 1U);
    EXPECT_TRUE(after.killed.empty());
    EXPECT_TRUE(isGone("one"));
}

TEST_F(ProcessGroupWindowsTest, AGroupCanBeDestroyedRightAfterADiscard) {
    {
        ProcessGroup group(kLong);
        Seen seen;
        group.start(childShell(), "one", dir_.path(), as("babble"));
        group.start(childShell(), "two", dir_.path(), as("stubborn"));
        seeUntilOutput(group, seen, 0, "b");
        seeUntilOutput(group, seen, 1, "ready");

        group.discard(0);
        group.discard(1);
    }

    EXPECT_TRUE(isGone("one"));
    EXPECT_TRUE(isGone("two"));
}

TEST_F(ProcessGroupWindowsTest, DiscardedStepsLeaveNoHandlesBehindWhileAnotherRuns) {
    const auto handleCount = [] {
        DWORD count = 0;
        GetProcessHandleCount(GetCurrentProcess(), &count);
        return count;
    };
    ProcessGroup group(kLong);
    Seen seen;
    group.start(childShell(), "alive", dir_.path(), as("polite"));
    seeUntilOutput(group, seen, 0, "ready");
    const auto run = [&] {
        const ProcessGroup::StepId id = group.start(childShell(), "x", dir_.path(), as("streams"));
        // Half of them while they may still run.
        if (id % 2 == 0) {
            seeUntilEnded(group, seen, seen.end_count + 1);
        }
        group.discard(id);
    };

    // The first ones also start the threads that Windows waits with.
    run();
    run();
    seeUntilTimedOut(group, seen, Clock::now());
    const DWORD before = handleCount();
    for (int round = 0; round < 100; ++round) {
        run();
    }

    // One left behind each round would give 100. The last ones may take a moment to end.
    EXPECT_TRUE(waitFor([&] {
        seeUntilTimedOut(group, seen, Clock::now());
        return handleCount() < before + 15;
    })) << before
        << " handles before, " << handleCount() << " after";
    EXPECT_TRUE(fileExists(dir_.path() / "alive"));

    group.askToStop(StopRequest::kEnd);
    seeAll(group, seen);
    EXPECT_TRUE(seen.out[0].ends_with("bye"));
}

// Freeing the Steps of which nothing is left.

TEST_F(ProcessGroupWindowsTest, StepsThatRanOneAfterAnotherLeaveNoHandlesBehind) {
    expectNoHandlesLeftBehind("bytes", 1);
}

TEST_F(ProcessGroupWindowsTest, StepsThatRanAtTheSameTimeLeaveNoHandlesBehind) {
    expectNoHandlesLeftBehind("bytes", 10);
}

TEST_F(ProcessGroupWindowsTest, StepsThatFailedLeaveNoHandlesBehind) {
    expectNoHandlesLeftBehind("streams", 1);
}

TEST_F(ProcessGroupWindowsTest, OutputOfAStepThatIsFreedIsCompleteAtItsEnd) {
    ProcessGroup group(kLong);
    Seen seen;
    ASSERT_TRUE(runFreedSteps(group, seen, dir_.path()));
    const DWORD before = openHandles();

    // Not EXPECT_EQ, which would print megabytes on failure.
    for (int round = 0; round < 10; ++round) {
        const ProcessGroup::StepId id = group.start(childShell(), "x", dir_.path(), as("flood"));
        seeUntilEnded(group, seen, seen.end_count + 1);
        EXPECT_TRUE(seen.out[id] == std::string(kFloodSize, 'o')) << seen.out[id].size() << " bytes";
        EXPECT_TRUE(seen.err[id] == std::string(kFloodSize, 'e')) << seen.err[id].size() << " bytes";
    }

    EXPECT_TRUE(handlesGoBackTo(group, seen, before)) << before << " handles before, " << openHandles() << " after";
}

TEST_F(ProcessGroupWindowsTest, WhatAnEndedShellLeftBehindOutlives100LaterSteps) {
    ProcessGroup group(kLong);
    Seen seen;
    const ProcessGroup::StepId writing = group.start(childShell(), "writing", dir_.path(), as("leave", "polite"));
    // Only its job tells that something of this one is left, once its pipes are closed.
    group.start(childShell(), "silent", dir_.path(), as("leave-without-streams", "until-released"));
    seeUntilOutput(group, seen, writing, "ready");
    seeUntilEnded(group, seen, 2);

    // Those of "writing" stay.
    ASSERT_TRUE(waitFor([&] {
        seeUntilTimedOut(group, seen, Clock::now());
        return openOutputPipes() == 2U;
    })) << openOutputPipes()
        << " pipes";

    for (int round = 0; round < 10; ++round) {
        for (int index = 0; index < 10; ++index) {
            group.start(childShell(), "x", dir_.path(), as("streams"));
        }
        seeUntilEnded(group, seen, seen.end_count + 10);
    }

    EXPECT_TRUE(fileExists(dir_.path() / "writing"));
    EXPECT_TRUE(fileExists(dir_.path() / "silent"));

    group.askToStop(StopRequest::kEnd);
    seeAll(group, seen);

    EXPECT_TRUE(seen.out[writing].ends_with("bye"));
    EXPECT_EQ(seen.end_count, 102U);
    EXPECT_TRUE(seen.killed.empty());
    EXPECT_TRUE(isGone("writing"));
    EXPECT_TRUE(isGone("silent"));
}

TEST_F(ProcessGroupWindowsTest, LastOutputOfWhatAnEndedShellLeftBehindIsGivenAfterThatIsGone) {
    ProcessGroup group(kLong);
    Seen seen;
    const ProcessGroup::StepId id = group.start(childShell(), "left", dir_.path(), as("leave", "late"));
    seeUntilEnded(group, seen, 1);
    const std::size_t size_at_end = seen.out[id].size();

    // Its process id came before anything that the Shell wrote.
    const HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(std::stoul(seen.out[id])));
    ASSERT_NE(process, nullptr);
    dir_.write("release", "");
    const DWORD waited = WaitForSingleObject(process, static_cast<DWORD>(milliseconds(kLong).count()));
    CloseHandle(process);
    ASSERT_EQ(waited, WAIT_OBJECT_0);

    // The job is empty when next is called again, and only the pipe still has something.
    seeUntilTimedOut(group, seen, Clock::now());

    EXPECT_EQ(seen.out[id].substr(size_at_end), "late");
}

TEST_F(ProcessGroupWindowsTest, StepsAreFreedOnceWhatTheyLeftBehindEnds) {
    constexpr std::size_t kSteps = 20;
    ProcessGroup group(kLong);
    Seen seen;
    ASSERT_TRUE(runFreedSteps(group, seen, dir_.path()));
    const DWORD before = openHandles();

    for (std::size_t index = 0; index < kSteps; ++index) {
        group.start(childShell(), "left" + std::to_string(index), dir_.path(), as("leave", "until-released"));
    }
    seeUntilEnded(group, seen, kFreedSteps + kSteps);
    EXPECT_GE(openHandles(), before + kHandleMargin);
    dir_.write("release", "");

    EXPECT_TRUE(handlesGoBackTo(group, seen, before)) << before << " handles before, " << openHandles() << " after";
}

TEST_F(ProcessGroupWindowsTest, StopAfterFreedStepsReachesThoseThatRun) {
    ProcessGroup group(kLong);
    Seen seen;
    const ProcessGroup::StepId first = group.start(childShell(), "one", dir_.path(), as("polite"));
    ASSERT_TRUE(runFreedSteps(group, seen, dir_.path()));
    const ProcessGroup::StepId last = group.start(childShell(), "two", dir_.path(), as("polite"));
    seeUntilOutput(group, seen, first, "ready");
    seeUntilOutput(group, seen, last, "ready");

    group.askToStop(StopRequest::kEnd);
    seeAll(group, seen);

    EXPECT_EQ(seen.out[first], "readybye");
    EXPECT_EQ(seen.out[last], "readybye");
    EXPECT_EQ(seen.end_count, kFreedSteps + 2);
    EXPECT_TRUE(seen.killed.empty());
}

TEST_F(ProcessGroupWindowsTest, GracePeriodAfterFreedStepsKillsOnlyThoseThatRun) {
    ProcessGroup group(kShort);
    Seen seen;
    const ProcessGroup::StepId first = group.start(childShell(), "one", dir_.path(), as("stubborn"));
    ASSERT_TRUE(runFreedSteps(group, seen, dir_.path()));
    const ProcessGroup::StepId last = group.start(childShell(), "two", dir_.path(), as("stubborn"));
    seeUntilOutput(group, seen, first, "ready");
    seeUntilOutput(group, seen, last, "ready");

    group.askToStop(StopRequest::kEnd);
    seeAll(group, seen);

    EXPECT_EQ(seen.killed, (std::vector<ProcessGroup::StepId>{first, last}));
    EXPECT_EQ(seen.end_count, kFreedSteps + 2);
    EXPECT_TRUE(isGone("one"));
    EXPECT_TRUE(isGone("two"));
}

TEST_F(ProcessGroupWindowsTest, KillAllAfterFreedStepsKillsThoseThatRun) {
    ProcessGroup group(kLong);
    Seen seen;
    const ProcessGroup::StepId first = group.start(childShell(), "one", dir_.path(), as("stubborn"));
    ASSERT_TRUE(runFreedSteps(group, seen, dir_.path()));
    seeUntilOutput(group, seen, first, "ready");

    group.killAll();
    seeAll(group, seen);

    EXPECT_EQ(seen.end_count, kFreedSteps + 1);
    EXPECT_TRUE(seen.killed.empty());
    EXPECT_TRUE(isGone("one"));
}

TEST_F(ProcessGroupWindowsTest, DestructorAfterFreedStepsKillsWhatRuns) {
    {
        ProcessGroup group(kLong);
        Seen seen;
        const ProcessGroup::StepId first = group.start(childShell(), "one", dir_.path(), as("stubborn"));
        ASSERT_TRUE(runFreedSteps(group, seen, dir_.path()));
        seeUntilOutput(group, seen, first, "ready");
    }

    EXPECT_TRUE(isGone("one"));
}

TEST_F(ProcessGroupWindowsTest, CtrlCTwiceAfterFreedStepsStopsAndKillsThoseThatRun) {
    EXPECT_EQ(runDriver("interrupts-after-freed-steps", dir_.path()), 0U);
    EXPECT_TRUE(isGone("one"));
    EXPECT_TRUE(isGone("two"));
}

TEST_F(ProcessGroupWindowsTest, DiscardOfAFreedStepDoesNothing) {
    ProcessGroup group(kLong);
    Seen before;
    ASSERT_TRUE(runFreedSteps(group, before, dir_.path()));

    for (ProcessGroup::StepId id = 0; id < kFreedSteps; ++id) {
        group.discard(id);
    }
    Seen after;
    seeUntilTimedOut(group, after, Clock::now());
    const ProcessGroup::StepId next_id = group.start(childShell(), "y", dir_.path(), as("streams"));
    seeUntilEnded(group, after, 1);
    group.askToStop(StopRequest::kEnd);
    seeAll(group, after);

    EXPECT_EQ(next_id, kFreedSteps);
    EXPECT_EQ(after.out[next_id], "out y");
    EXPECT_EQ(after.end_count, 1U);
    EXPECT_FALSE(sawStep(after, 0));
    EXPECT_FALSE(sawStep(after, kFreedSteps - 1));
}

TEST_F(ProcessGroupWindowsTest, GroupsLeaveNoHandlesBehind) {
    const auto run = [&] {
        ProcessGroup group(kLong);
        Seen seen;
        group.start(childShell(), "x", dir_.path(), as("streams"));
        EXPECT_THROW(group.start(childShell(), "x", dir_.path() / "missing", {}), StepStartError);
        seeUntilEnded(group, seen, 1);
        group.askToStop(StopRequest::kEnd);
        seeAll(group, seen);
    };
    const auto handleCount = [] {
        DWORD count = 0;
        GetProcessHandleCount(GetCurrentProcess(), &count);
        return count;
    };

    // The first ones also start the threads that Windows waits with.
    run();
    run();
    const DWORD before = handleCount();
    for (int round = 0; round < 20; ++round) {
        run();
    }

    // One left behind each round would give 20.
    EXPECT_LT(handleCount(), before + 15);
}

TEST_F(ProcessGroupWindowsTest, OwnStreamsAreBinaryWhileTheGroupLives) {
    std::fflush(stdout);
    std::fflush(stderr);
    const int old_out = _setmode(_fileno(stdout), _O_TEXT);
    const int old_err = _setmode(_fileno(stderr), _O_TEXT);
    int out = 0;
    int err = 0;

    {
        const ProcessGroup group(kLong);
        out = _setmode(_fileno(stdout), _O_BINARY);
        err = _setmode(_fileno(stderr), _O_BINARY);
    }

    EXPECT_EQ(out, _O_BINARY);
    EXPECT_EQ(err, _O_BINARY);
    EXPECT_EQ(_setmode(_fileno(stdout), old_out), _O_TEXT);
    EXPECT_EQ(_setmode(_fileno(stderr), old_err), _O_TEXT);
}

TEST_F(ProcessGroupWindowsTest, EveryCtrlCIsAnEventAndDoesNotReachTheSteps) {
    EXPECT_EQ(runDriver("interrupts", dir_.path()), 0U);
}

TEST_F(ProcessGroupWindowsTest, CtrlCWhileStoppingIsAnEvent) {
    EXPECT_EQ(runDriver("interrupt-while-stopping", dir_.path()), 0U);
}

TEST_F(ProcessGroupWindowsTest, CtrlCThatWasNotReportedEndsNotch) {
    EXPECT_EQ(runDriver("missed-interrupt", dir_.path()), kControlCExit);
}

TEST_F(ProcessGroupWindowsTest, CtrlCAfterTheGroupEndsNotchAgain) {
    EXPECT_EQ(runDriver("interrupt-afterwards", dir_.path()), kControlCExit);
}

TEST_F(ProcessGroupWindowsTest, EndNotchExitsWith1AndLeavesNothing) {
    EXPECT_EQ(runDriver("end-notch", dir_.path()), 1U);
    EXPECT_TRUE(isGone("alive"));
}

TEST_F(ProcessGroupWindowsTest, NothingOutlivesANotchThatIsKilled) {
    EXPECT_EQ(runDriver("killed", dir_.path()), 7U);
    EXPECT_TRUE(isGone("alive"));
}

TEST_F(ProcessGroupWindowsTest, WithoutAConsoleTheGracePeriodDecides) {
    EXPECT_EQ(runDriver("without-console", dir_.path(), DETACHED_PROCESS), 0U);
}

// A whole run of listed Targets, which gets the key itself.

TEST_F(ProcessGroupWindowsTest, TheKeyPressThatEndedAStepIsNotAFurtherOne) {
    EXPECT_EQ(runDriver("key-press-that-ended-a-step", dir_.path()), 0U) << whatItLeft();
}

TEST_F(ProcessGroupWindowsTest, AFurtherKeyPressKillsAtOnce) {
    EXPECT_EQ(runDriver("further-key-press", dir_.path()), 0U) << whatItLeft();
}

TEST_F(ProcessGroupWindowsTest, OneCtrlBreakLetsTheStepsStopByThemselves) {
    EXPECT_EQ(runDriver("ctrl-break", dir_.path()), 0U) << whatItLeft();
}

// A whole run with a Service that another Target needs.

TEST_F(ProcessGroupWindowsTest, WhatNeedsAServiceRunsOnceItIsReadyAndThenTheServiceIsStopped) {
    EXPECT_EQ(runDriver("service", dir_.path()), static_cast<DWORD>(kExitOk)) << whatItLeft();

    // The Service only says "bye" when it is asked to stop. A kill would be in the log.
    EXPECT_EQ(contentOf(dir_.path() / kOutFile), "seed | seeded\nmail | bye\n");
    EXPECT_EQ(contentOf(dir_.path() / kLogFile), "> mail: mail\n> seed: seed\n");
    EXPECT_TRUE(isGone("mail"));
}

TEST_F(ProcessGroupWindowsTest, AServiceThatIsNeverReadyFailsAndIsStoppedWithItsCheck) {
    EXPECT_EQ(runDriver("service-never-ready", dir_.path()), static_cast<DWORD>(kExitTargetFailed)) << whatItLeft();

    // The check hangs, so it is the first one, however slowly it started. Whether it wrote
    // something by then, which would come next, depends on that.
    const std::string log = contentOf(dir_.path() / kLogFile);
    EXPECT_TRUE(log.starts_with(
            "> mail: mail\n"
            "notch: target 'mail' failed: not ready after 1 seconds\n"
            "notch: the last ready check of 'mail' was still running\n"))
            << log;
    EXPECT_EQ(log.find("> seed"), std::string::npos) << log;
    EXPECT_TRUE(isGone("mail"));
    EXPECT_TRUE(isGone("check"));
}

// The Shells that notch really uses.

TEST_F(ProcessGroupWindowsTest, CmdStepIsStoppedWithTheProgramItRuns) {
    wchar_t folder[MAX_PATH + 1] = {};
    GetSystemDirectoryW(folder, MAX_PATH + 1);
    const Shell cmd{ShellKind::kCmd, std::filesystem::path(folder) / L"cmd.exe"};
    ProcessGroup group(kLong);
    Seen seen;
    group.start(cmd, "\"" + toUtf8(testExecutable().native()) + "\" alive", dir_.path(), as("polite"));
    group.start(cmd, "echo hello& exit /b 3", dir_.path(), {});
    seeUntilOutput(group, seen, 0, "ready");
    seeUntilEnded(group, seen, 1);

    group.askToStop(StopRequest::kInterrupt);
    seeAll(group, seen);

    EXPECT_EQ(seen.out[1], "hello\r\n");
    EXPECT_EQ(seen.ended.at(1).code, 3);
    EXPECT_TRUE(seen.out[0].starts_with("readybye")) << seen.out[0];
    EXPECT_TRUE(seen.killed.empty());
    EXPECT_TRUE(isGone("alive"));
}

TEST_F(ProcessGroupWindowsTest, ShStepIsStoppedWithTheProgramItRuns) {
    const Shell sh = findShell();
    if (sh.kind != ShellKind::kSh) GTEST_SKIP() << "no sh.exe on PATH";

    ProcessGroup group(kLong);
    Seen seen;
    group.start(sh, "'" + toUtf8(testExecutable().generic_wstring()) + "' alive; exit 5", dir_.path(), as("polite"));
    group.start(sh, "echo hello; echo problem >&2; exit 3", dir_.path(), {});
    seeUntilOutput(group, seen, 0, "ready");
    seeUntilEnded(group, seen, 1);

    group.askToStop(StopRequest::kInterrupt);
    seeAll(group, seen);

    EXPECT_EQ(seen.out[1], "hello\n");
    EXPECT_EQ(seen.err[1], "problem\n");
    EXPECT_EQ(seen.ended.at(1).code, 3);
    EXPECT_EQ(seen.out[0], "readybye");
    EXPECT_TRUE(seen.killed.empty());
    EXPECT_TRUE(isGone("alive"));
}

}  // namespace
}  // namespace notch
