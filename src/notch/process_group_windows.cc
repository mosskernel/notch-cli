// notch/process.h is this file's own header. clang-format would move it
// into the project group, since its name differs from this file's.
// clang-format off
#include "notch/process.h"
// clang-format on

#include <fcntl.h>
#include <io.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "notch/process_support.h"
#include "notch/process_windows_support.h"

// Everything a group waits for arrives as a packet on one completion port: reads
// from the Steps' pipes, Shells that ended, and Ctrl-C. next takes one packet at a
// time, so no thread of notch's own reads, and what is held in memory is limited to
// one buffer for each stream: a Step that writes faster than next is called blocks.

namespace notch {
namespace {

using Clock = std::chrono::steady_clock;

// How much of a Step's output is read at a time, and how much a pipe holds.
constexpr std::size_t kReadSize = 16 * 1024;
constexpr DWORD kPipeSize = 64 * 1024;

// How often a stopping group looks whether its jobs are empty.
constexpr std::chrono::milliseconds kJobPollInterval(5);

// How long the destructor waits for killed processes to be gone.
constexpr std::chrono::seconds kKillWait(5);

// The exit code of processes that notch kills, and of notch in endNotch.
constexpr UINT kKilledExit = 1;

// The completion keys: kInterruptKey, and after it kKeysPerStep for each Step.
constexpr ULONG_PTR kInterruptKey = 0;
constexpr ULONG_PTR kKeysPerStep = 3;

// What happened to a Step, as an offset in its completion keys.
constexpr ULONG_PTR kShellEnded = 0;
constexpr ULONG_PTR kOutRead = 1;
constexpr ULONG_PTR kErrRead = 2;

constexpr ULONG_PTR completionKey(ProcessGroup::StepId id, ULONG_PTR what) {
    return 1 + static_cast<ULONG_PTR>(id) * kKeysPerStep + what;
}

// The error of the Windows call that just failed, while doing what.
StepStartError systemError(const char *what) {
    const DWORD error = GetLastError();
    return StepStartError(std::string(what) + ": " + errorText(error));
}

Handle makePort() {
    Handle port(CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1));
    if (port.get() == nullptr) throw systemError("cannot create a completion port");

    return port;
}

// Where onInterrupt, which runs on a thread of its own, sends a Ctrl-C.
struct InterruptTarget {
    std::mutex mutex;
    HANDLE port = nullptr;       // nullptr when there is no group
    std::size_t unreported = 0;  // sent, and not yet given by next
};

constinit InterruptTarget interrupt_target;

BOOL WINAPI onInterrupt(DWORD type) {
    if (type != CTRL_C_EVENT && type != CTRL_BREAK_EVENT) return FALSE;

    const std::lock_guard lock(interrupt_target.mutex);
    if (interrupt_target.port == nullptr) return FALSE;
    if (PostQueuedCompletionStatus(interrupt_target.port, 0, kInterruptKey, nullptr) == FALSE) return FALSE;

    ++interrupt_target.unreported;
    return TRUE;
}

// Sends each Ctrl-C and Ctrl-Break that notch gets to a port, for as long as it lives.
class InterruptWatch {
public:
    // Throws StepStartError when the handler can't be installed.
    explicit InterruptWatch(HANDLE port) {
        setPort(port);
        if (SetConsoleCtrlHandler(onInterrupt, TRUE) == FALSE) {
            const StepStartError error = systemError("cannot handle Ctrl-C");
            setPort(nullptr);
            throw error;
        }
    }

    InterruptWatch(const InterruptWatch &) = delete;
    InterruptWatch &operator=(const InterruptWatch &) = delete;

    ~InterruptWatch() { stop(); }

    // Notes that next gives one Ctrl-C to its caller.
    void report() {
        const std::lock_guard lock(interrupt_target.mutex);
        --interrupt_target.unreported;
    }

    // Stops watching. Returns whether a Ctrl-C came in that was never reported.
    // Doesn't hold the mutex while it removes the handler, which Windows may make
    // wait for a handler that runs.
    bool stop() {
        if (stopped_) return false;

        stopped_ = true;
        SetConsoleCtrlHandler(onInterrupt, FALSE);
        return setPort(nullptr) > 0;
    }

private:
    // Returns how many Ctrl-C the previous port still had unreported.
    static std::size_t setPort(HANDLE port) {
        const std::lock_guard lock(interrupt_target.mutex);
        interrupt_target.port = port;
        return std::exchange(interrupt_target.unreported, 0);
    }

    bool stopped_ = false;
};

// Stops one of notch's own streams from translating line ends, for as long as it lives.
class BinaryMode {
public:
    explicit BinaryMode(std::FILE *stream)
        : descriptor_(_fileno(stream)) {
        // Negative when notch was started without this stream.
        if (descriptor_ >= 0) {
            previous_ = _setmode(descriptor_, _O_BINARY);
        }
    }

    BinaryMode(const BinaryMode &) = delete;
    BinaryMode &operator=(const BinaryMode &) = delete;

    ~BinaryMode() {
        if (previous_ != -1) {
            _setmode(descriptor_, previous_);
        }
    }

private:
    int descriptor_;
    int previous_ = -1;
};

// The attribute that lets a new process inherit exactly the given handles.
class InheritedHandles {
public:
    // Throws StepStartError when the attribute can't be made.
    explicit InheritedHandles(const std::array<HANDLE, 3> &handles)
        : handles_(handles) {
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        storage_.resize(size);

        if (InitializeProcThreadAttributeList(get(), 1, 0, &size) == FALSE) throw systemError("cannot prepare a step");
        if (UpdateProcThreadAttribute(get(), 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles_.data(), sizeof(handles_), nullptr, nullptr) == FALSE) {
            const StepStartError error = systemError("cannot prepare a step");
            DeleteProcThreadAttributeList(get());
            throw error;
        }
    }

    InheritedHandles(const InheritedHandles &) = delete;
    InheritedHandles &operator=(const InheritedHandles &) = delete;

    ~InheritedHandles() { DeleteProcThreadAttributeList(get()); }

    LPPROC_THREAD_ATTRIBUTE_LIST get() { return reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage_.data()); }

private:
    std::array<HANDLE, 3> handles_;  // the attribute points to it
    std::vector<std::byte> storage_;
};

// A pipe for a Step's stdin, whose read end the Step inherits.
Pipe makeInputPipe() {
    HANDLE read_end = nullptr;
    HANDLE write_end = nullptr;
    if (CreatePipe(&read_end, &write_end, nullptr, 0) == FALSE) throw systemError("cannot create a pipe");

    Pipe pipe{Handle(read_end), Handle(write_end)};
    if (SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT) == FALSE) throw systemError("cannot create a pipe");

    return pipe;
}

// A pipe for one of a Step's output streams, whose write end the Step inherits. Reads
// from it end up on port with key. An anonymous pipe can't be read that way, so it has
// a name, which nothing else uses.
Pipe makeOutputPipe(HANDLE port, ULONG_PTR key) {
    static std::atomic<unsigned> counter{0};
    const std::wstring name = L"\\\\.\\pipe\\notch-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(counter++);

    Handle read_end(CreateNamedPipeW(name.c_str(), PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                     PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 0, kPipeSize, 0, nullptr));
    if (read_end.get() == INVALID_HANDLE_VALUE) throw systemError("cannot create a pipe");

    SECURITY_ATTRIBUTES inheritable{};
    inheritable.nLength = static_cast<DWORD>(sizeof(inheritable));
    inheritable.bInheritHandle = TRUE;
    Handle write_end(CreateFileW(name.c_str(), GENERIC_WRITE | FILE_READ_ATTRIBUTES, 0, &inheritable, OPEN_EXISTING, 0, nullptr));
    if (write_end.get() == INVALID_HANDLE_VALUE) throw systemError("cannot open a pipe");

    if (CreateIoCompletionPort(read_end.get(), port, key, 0) == nullptr) throw systemError("cannot watch a pipe");

    return Pipe{std::move(read_end), std::move(write_end)};
}

// A job that ends every process in it when its last handle closes, so also when notch
// itself is killed. Processes can't leave it.
Handle makeJob() {
    Handle job(CreateJobObjectW(nullptr, nullptr));
    if (job.get() == nullptr) throw systemError("cannot create a job");

    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, static_cast<DWORD>(sizeof(limits))) == FALSE) {
        throw systemError("cannot set up a job");
    }

    return job;
}

// Sends a packet with key to port once process ends.
class EndWatch {
public:
    // Throws StepStartError when Windows can't watch the process.
    EndWatch(HANDLE process, HANDLE port, ULONG_PTR key)
        : port_(port), key_(key) {
        if (RegisterWaitForSingleObject(&wait_, process, onEnd, this, INFINITE, WT_EXECUTEONLYONCE | WT_EXECUTEINWAITTHREAD) == FALSE) {
            throw systemError("cannot watch a step");
        }
    }

    EndWatch(const EndWatch &) = delete;
    EndWatch &operator=(const EndWatch &) = delete;

    // Waits for onEnd when it runs. After this it never does.
    ~EndWatch() { UnregisterWaitEx(wait_, INVALID_HANDLE_VALUE); }

private:
    static void CALLBACK onEnd(void *context, BOOLEAN /*timed_out*/) {
        const EndWatch *watch = static_cast<const EndWatch *>(context);
        PostQueuedCompletionStatus(watch->port_, 0, watch->key_, nullptr);
    }

    HANDLE wait_ = nullptr;
    HANDLE port_;
    ULONG_PTR key_;
};

// Reads one output stream of a Step. While the pipe is open, one read is always under
// way, except within a call.
class StreamReader {
public:
    // pipe is the read end of makeOutputPipe.
    explicit StreamReader(Handle pipe)
        : pipe_(std::move(pipe)) {}

    StreamReader(const StreamReader &) = delete;
    StreamReader &operator=(const StreamReader &) = delete;

    bool isOpen() const { return pipe_.get() != nullptr; }

    void startRead() {
        overlapped_ = OVERLAPPED{};
        reading_ = ReadFile(pipe_.get(), buffer_.data(), static_cast<DWORD>(buffer_.size()), nullptr, &overlapped_) != FALSE ||
                   GetLastError() == ERROR_IO_PENDING;

        // Without a read there comes no packet: every write end is closed.
        if (!reading_) {
            pipe_.close();
        }
    }

    // Makes hasCaughtUp true once everything that is in the pipe by now was read. That
    // is only known when no read is under way, so this cancels the current one.
    void catchUp() {
        catching_up_ = true;
        left_.reset();
        if (reading_) {
            CancelIoEx(pipe_.get(), &overlapped_);
        }
    }

    // Whether everything is read that was in the pipe at the last catchUp.
    bool hasCaughtUp() const { return !isOpen() || (catching_up_ && left_ == 0U); }

    // Takes the result of the read that ended with error, or ERROR_SUCCESS, and returns
    // its bytes. The caller starts the next read when the pipe is still open.
    std::string finishRead(std::size_t count, DWORD error) {
        reading_ = false;
        std::string bytes(buffer_.data(), count);

        if (error != ERROR_SUCCESS && error != ERROR_OPERATION_ABORTED) {
            pipe_.close();
            return bytes;
        }

        if (left_) {
            *left_ -= std::min(*left_, count);
        } else if (catching_up_) {
            measure();
        }

        return bytes;
    }

    // Only when no read is under way.
    void close() { pipe_.close(); }

private:
    // Notes how much is in the pipe.
    void measure() {
        DWORD available = 0;
        if (PeekNamedPipe(pipe_.get(), nullptr, 0, nullptr, &available, nullptr) == FALSE) {
            pipe_.close();
            return;
        }

        left_ = available;
    }

    Handle pipe_;
    OVERLAPPED overlapped_{};
    std::array<char, kReadSize> buffer_{};
    bool reading_ = false;
    bool catching_up_ = false;
    std::optional<std::size_t> left_;  // still to read since the last catchUp, once measured
};

// A Step that was started, and the job with everything it started.
struct RunningStep {
    RunningStep(Handle step_job, Handle step_process, DWORD step_process_id, Handle step_input, Handle out, Handle err)
        : job(std::move(step_job)), process(std::move(step_process)), process_id(step_process_id), input(std::move(step_input)), readers{StreamReader(std::move(out)), StreamReader(std::move(err))} {}

    // Whether any process of the Step still runs.
    bool isRunning() const {
        JOBOBJECT_BASIC_ACCOUNTING_INFORMATION accounting{};
        if (QueryInformationJobObject(job.get(), JobObjectBasicAccountingInformation, &accounting,
                                      static_cast<DWORD>(sizeof(accounting)), nullptr) == FALSE) {
            return false;
        }

        return accounting.ActiveProcesses > 0;
    }

    void kill() const { TerminateJobObject(job.get(), kKilledExit); }

    Handle job;
    Handle process;                       // the Shell; while this is open, its id isn't used again
    DWORD process_id;                     // also the id of the Step's process group
    Handle input;                         // never written to
    std::array<StreamReader, 2> readers;  // stdout, stderr
    std::optional<EndWatch> end_watch;
    bool shell_ended = false;
    bool end_given = false;
};

}  // namespace

struct ProcessGroup::Impl {
    explicit Impl(std::chrono::milliseconds grace)
        : grace_period(grace), port(makePort()), out_mode(stdout), err_mode(stderr), interrupts(port.get()) {}

    // Waits at most timeout for a packet and handles it, which may add events.
    // Returns false when there was none.
    bool handlePacket(DWORD timeout);

    void handleShellEnd(StepId id);
    void handleRead(StepId id, std::size_t reader, std::size_t count, DWORD error);

    // Adds the Ended of a Step whose Shell ended, once its output was given.
    void giveEnd(StepId id);

    // Kills what still runs when the grace period is over.
    void enforceGracePeriod();

    // Whether every Shell ended and no process runs any more.
    bool allGone() const;

    // Reads what is left in the pipes and closes them. Returns whether that is done.
    bool readRest();

    void killEverything();

    // How long next may wait for a packet.
    DWORD waitTime() const;

    std::chrono::milliseconds grace_period;
    Handle port;
    BinaryMode out_mode;
    BinaryMode err_mode;
    std::vector<std::unique_ptr<RunningStep>> steps;  // by StepId
    std::deque<Event> events;
    std::optional<Clock::time_point> deadline;  // while stopping, before the kill
    bool stopping = false;                      // asked to stop, or killed
    bool reading_rest = false;
    bool done = false;
    InterruptWatch interrupts;  // last, since nothing may fail after it
};

bool ProcessGroup::Impl::handlePacket(DWORD timeout) {
    DWORD count = 0;
    ULONG_PTR key = 0;
    OVERLAPPED *overlapped = nullptr;
    const BOOL succeeded = GetQueuedCompletionStatus(port.get(), &count, &key, &overlapped, timeout);
    const DWORD error = succeeded == FALSE ? GetLastError() : ERROR_SUCCESS;
    if (succeeded == FALSE && overlapped == nullptr) return false;

    if (key == kInterruptKey) {
        events.push_back(Interrupted{});
        return true;
    }

    const StepId id = static_cast<StepId>((key - 1) / kKeysPerStep);
    const ULONG_PTR what = (key - 1) % kKeysPerStep;
    if (what == kShellEnded) {
        handleShellEnd(id);
    } else {
        handleRead(id, what == kOutRead ? 0 : 1, count, error);
    }

    return true;
}

void ProcessGroup::Impl::handleShellEnd(StepId id) {
    RunningStep &step = *steps[id];
    step.shell_ended = true;

    // What the Shell wrote is in the pipes by now. A process it left behind may keep
    // them open, so their end can't tell that all of it was read.
    for (StreamReader &reader : step.readers) {
        reader.catchUp();
    }

    giveEnd(id);
}

void ProcessGroup::Impl::handleRead(StepId id, std::size_t reader_index, std::size_t count, DWORD error) {
    StreamReader &reader = steps[id]->readers[reader_index];

    std::string bytes = reader.finishRead(count, error);
    if (!bytes.empty()) {
        events.push_back(Output{id, reader_index == 0 ? OutputStream::kOut : OutputStream::kErr, std::move(bytes)});
    }

    if (reading_rest && reader.hasCaughtUp()) {
        reader.close();
    }
    if (reader.isOpen()) {
        reader.startRead();
    }

    giveEnd(id);
}

void ProcessGroup::Impl::giveEnd(StepId id) {
    RunningStep &step = *steps[id];
    if (!step.shell_ended || step.end_given) return;
    if (!step.readers[0].hasCaughtUp() || !step.readers[1].hasCaughtUp()) return;

    // This can't fail for a process that ended.
    DWORD exit_code = kKilledExit;
    GetExitCodeProcess(step.process.get(), &exit_code);

    step.end_given = true;
    events.push_back(Ended{id, stepResult(exit_code)});
}

void ProcessGroup::Impl::enforceGracePeriod() {
    if (!deadline || Clock::now() < *deadline) return;

    deadline.reset();
    for (StepId id = 0; id < steps.size(); ++id) {
        if (!steps[id]->isRunning()) continue;

        steps[id]->kill();
        events.push_back(Killed{id});
    }
}

bool ProcessGroup::Impl::allGone() const {
    return std::all_of(steps.begin(), steps.end(), [](const std::unique_ptr<RunningStep> &step) {
        return step->end_given && !step->isRunning();
    });
}

bool ProcessGroup::Impl::readRest() {
    if (!reading_rest) {
        reading_rest = true;
        for (const std::unique_ptr<RunningStep> &step : steps) {
            step->readers[0].catchUp();
            step->readers[1].catchUp();
        }
    }

    return std::all_of(steps.begin(), steps.end(), [](const std::unique_ptr<RunningStep> &step) {
        return !step->readers[0].isOpen() && !step->readers[1].isOpen();
    });
}

void ProcessGroup::Impl::killEverything() {
    stopping = true;
    deadline.reset();
    for (const std::unique_ptr<RunningStep> &step : steps) {
        step->kill();
    }
}

DWORD ProcessGroup::Impl::waitTime() const {
    // Once the processes are gone, only cancelled reads are left, which always end.
    if (!stopping || reading_rest) return INFINITE;

    // Nothing announces that a job became empty.
    std::chrono::milliseconds time = kJobPollInterval;
    if (deadline) {
        time = std::min(time, std::chrono::ceil<std::chrono::milliseconds>(*deadline - Clock::now()));
    }

    return static_cast<DWORD>(std::max(time, std::chrono::milliseconds(0)).count());
}

ProcessGroup::ProcessGroup(std::chrono::milliseconds grace_period)
    : impl_(std::make_unique<Impl>(grace_period)) {
}

ProcessGroup::~ProcessGroup() {
    impl_->killEverything();

    const Clock::time_point give_up = Clock::now() + kKillWait;
    for (const std::unique_ptr<RunningStep> &step : impl_->steps) {
        while (step->isRunning() && Clock::now() < give_up) {
            Sleep(1);
        }
    }

    // Windows writes to the buffer of a read until its packet has come.
    while (!impl_->readRest()) {
        impl_->handlePacket(INFINITE);
    }

    const bool interrupted = impl_->interrupts.stop();
    impl_.reset();

    // What Windows does on a Ctrl-C that nothing handles. Generating a new one would
    // send it to every process on the console.
    if (interrupted) {
        ExitProcess(kControlCExit);
    }
}

ProcessGroup::StepId ProcessGroup::start(const Shell &shell, std::string_view step, const std::filesystem::path &cwd,
                                         const std::map<std::string, std::string> &env) {
    const StepId id = impl_->steps.size();
    const HANDLE port = impl_->port.get();

    std::wstring command_line = widen(windowsCommandLine(shell, step));
    std::wstring environment = environmentBlock(env);
    const std::filesystem::path directory = std::filesystem::path(cwd).make_preferred();

    Pipe input = makeInputPipe();
    Pipe out = makeOutputPipe(port, completionKey(id, kOutRead));
    Pipe err = makeOutputPipe(port, completionKey(id, kErrRead));
    Handle job = makeJob();

    // Only these: a write end in another Step would keep the pipe open.
    const std::array<HANDLE, 3> inherited = {input.read.get(), out.write.get(), err.write.get()};
    InheritedHandles handles(inherited);

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = static_cast<DWORD>(sizeof(startup));
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = input.read.get();
    startup.StartupInfo.hStdOutput = out.write.get();
    startup.StartupInfo.hStdError = err.write.get();
    startup.lpAttributeList = handles.get();
    PROCESS_INFORMATION created{};

    // Suspended, so that it can't start anything before it is in its job. The process
    // group of its own keeps Ctrl-C away, and lets notch send Ctrl-Break to it alone.
    const BOOL started = CreateProcessW(shell.program.c_str(), command_line.data(), nullptr, nullptr, TRUE,
                                        CREATE_SUSPENDED | CREATE_NEW_PROCESS_GROUP | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT,
                                        environment.data(), directory.empty() ? nullptr : directory.c_str(), &startup.StartupInfo, &created);
    if (started == FALSE) throw StepStartError(startFailure(GetLastError(), directory));

    Handle process(created.hProcess);
    const Handle thread(created.hThread);
    if (AssignProcessToJobObject(job.get(), process.get()) == FALSE) {
        const StepStartError error = systemError("cannot add a step to its job");
        TerminateProcess(process.get(), kKilledExit);
        throw error;
    }

    // From here on, closing the job ends the process when something throws. The watch
    // goes first then, so that it can't report the end of a Step that didn't start.
    auto running = std::make_unique<RunningStep>(std::move(job), std::move(process), created.dwProcessId, std::move(input.write), std::move(out.read), std::move(err.read));
    running->end_watch.emplace(running->process.get(), port, completionKey(id, kShellEnded));
    impl_->steps.reserve(id + 1);
    if (ResumeThread(thread.get()) == static_cast<DWORD>(-1)) throw systemError("cannot start a step");

    impl_->steps.push_back(std::move(running));

    // The pipes only end once every write end is closed, notch's own included.
    input.read.close();
    out.write.close();
    err.write.close();
    for (StreamReader &reader : impl_->steps.back()->readers) {
        reader.startRead();
    }

    return id;
}

// A stub: it ignores the moment to wait until.
std::optional<ProcessGroup::Event> ProcessGroup::next(std::optional<std::chrono::steady_clock::time_point> /*until*/) {
    while (!impl_->done) {
        impl_->enforceGracePeriod();

        if (!impl_->events.empty()) {
            Event event = std::move(impl_->events.front());
            impl_->events.pop_front();
            if (std::holds_alternative<Interrupted>(event)) {
                impl_->interrupts.report();
            }
            return event;
        }

        if (impl_->stopping && impl_->allGone() && impl_->readRest()) {
            // Only a Ctrl-C can still be there.
            impl_->done = !impl_->handlePacket(0);
        } else {
            impl_->handlePacket(impl_->waitTime());
        }
    }

    return std::nullopt;
}

// A stub: it does nothing yet.
void ProcessGroup::discard(StepId /*id*/) {
}

void ProcessGroup::askToStop(StopRequest /*request*/) {
    if (impl_->stopping) return;

    impl_->stopping = true;
    impl_->deadline = Clock::now() + impl_->grace_period;

    // The group of a Shell that ended lives on in what it left behind. When this fails,
    // as without a console, the grace period decides.
    for (const std::unique_ptr<RunningStep> &step : impl_->steps) {
        if (step->isRunning()) {
            GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, step->process_id);
        }
    }
}

void ProcessGroup::killAll() {
    impl_->killEverything();
}

void ProcessGroup::endNotch() {
    ExitProcess(kKilledExit);
}

}  // namespace notch
