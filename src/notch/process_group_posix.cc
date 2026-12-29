// notch/process.h is this file's own header. clang-format would move it
// into the project group, since its name differs from this file's.
// clang-format off
#include "notch/process.h"
// clang-format on

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "notch/process_posix_support.h"
#include "notch/process_support.h"

namespace notch {
namespace {

using Clock = std::chrono::steady_clock;

// How often a group whose Shell ended is checked for processes that still run:
// nothing tells notch when those end.
constexpr std::chrono::milliseconds kProbeInterval{5};

// How often such a group is searched for processes that ended but that nobody waited
// for. That reads about every process of the system, so it is done less often.
constexpr std::chrono::milliseconds kZombieCheckInterval{100};

constexpr std::size_t kReadSize = 64 * 1024;

// The signals whose handling changes while a ProcessGroup lives.
constexpr std::array<int, 6> kSignals = {SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGCHLD, SIGPIPE};

// Where the signal handler writes the number of the signal, as one byte.
std::atomic<int> signal_pipe{-1};
static_assert(std::atomic<int>::is_always_lock_free, "the signal handler reads it");

void writeSignal(int signal) {
    const int old_errno = errno;
    const auto byte = static_cast<unsigned char>(signal);
    // When the pipe is full there is nothing better to do than to lose the signal.
    [[maybe_unused]] const ssize_t written = write(signal_pipe.load(), &byte, 1);
    errno = old_errno;
}

struct sigaction actionFor(void (*handler)(int)) {
    struct sigaction action{};
    action.sa_handler = handler;
    action.sa_flags = SA_RESTART | SA_NOCLDSTOP;
    sigemptyset(&action.sa_mask);

    return action;
}

bool isIgnored(const struct sigaction &action) {
    return (action.sa_flags & SA_SIGINFO) == 0 && action.sa_handler == SIG_IGN;
}

// Sends the signals of kSignals to a pipe for as long as it lives, except SIGPIPE,
// which it ignores, and a SIGHUP that was ignored already. Then restores the
// actions and the signal mask they had before.
class SignalTakeover {
public:
    explicit SignalTakeover(int write_fd) {
        signal_pipe = write_fd;

        for (std::size_t i = 0; i < kSignals.size(); ++i) {
            sigaction(kSignals[i], nullptr, &old_actions_[i]);
            if (kSignals[i] == SIGHUP && isIgnored(old_actions_[i])) continue;

            const struct sigaction action = actionFor(kSignals[i] == SIGPIPE ? SIG_IGN : writeSignal);
            sigaction(kSignals[i], &action, nullptr);
        }

        // Whoever started notch may have left SIGCHLD blocked, and next relies on it.
        sigset_t child_signal;
        sigemptyset(&child_signal);
        sigaddset(&child_signal, SIGCHLD);
        sigprocmask(SIG_UNBLOCK, &child_signal, &old_mask_);
    }

    SignalTakeover(const SignalTakeover &) = delete;
    SignalTakeover &operator=(const SignalTakeover &) = delete;

    ~SignalTakeover() {
        sigprocmask(SIG_SETMASK, &old_mask_, nullptr);
        for (std::size_t i = 0; i < kSignals.size(); ++i) {
            sigaction(kSignals[i], &old_actions_[i], nullptr);
        }
        signal_pipe = -1;
    }

    // Gives a forked child, in which every signal is blocked, the signal handling
    // its Step starts with: that of notch before the takeover, but SIGINT and SIGQUIT
    // at their default. Makes only async-signal-safe calls.
    void restoreInChild() const {
        const struct sigaction ignore = actionFor(SIG_IGN);
        const struct sigaction by_default = actionFor(SIG_DFL);

        for (std::size_t i = 0; i < kSignals.size(); ++i) {
            const int signal = kSignals[i];
            const bool stays_ignored = signal != SIGINT && signal != SIGQUIT && isIgnored(old_actions_[i]);

            // A Ctrl-C that came before the child had its own process group was for
            // notch, which got it too. Ignoring a signal discards a waiting one.
            sigaction(signal, &ignore, nullptr);
            if (!stays_ignored) {
                sigaction(signal, &by_default, nullptr);
            }
        }

        sigprocmask(SIG_SETMASK, &old_mask_, nullptr);
    }

private:
    std::array<struct sigaction, kSignals.size()> old_actions_{};
    sigset_t old_mask_{};
};

// Blocks every signal for as long as it lives.
class BlockSignals {
public:
    BlockSignals() {
        sigset_t all;
        sigfillset(&all);
        sigprocmask(SIG_SETMASK, &all, &old_);
    }

    BlockSignals(const BlockSignals &) = delete;
    BlockSignals &operator=(const BlockSignals &) = delete;

    ~BlockSignals() { sigprocmask(SIG_SETMASK, &old_, nullptr); }

private:
    sigset_t old_{};
};

// Makes reads and writes on fd return instead of wait. Throws StepStartError when
// that can't be done.
void setNonBlocking(const FileDescriptor &fd) {
    const int flags = fcntl(fd.get(), F_GETFL);
    if (flags < 0 || fcntl(fd.get(), F_SETFL, flags | O_NONBLOCK) != 0) {
        throw StepStartError("cannot set up a pipe: " + errorText(errno));
    }
}

// The pipe for signals. Throws StepStartError when it can't be made.
Pipe makeSignalPipe() {
    Pipe pipe = makePipe();
    setNonBlocking(pipe.read_end);
    setNonBlocking(pipe.write_end);

    return pipe;
}

// Reads at most size bytes of what is in the pipe fd now, and closes fd when it
// won't give any more. Returns nothing when the pipe is empty.
std::string readAvailable(FileDescriptor &fd, std::size_t size) {
    std::string bytes(size, '\0');

    ssize_t count;
    do {
        count = read(fd.get(), bytes.data(), bytes.size());
    } while (count < 0 && errno == EINTR);

    if (count == 0 || (count < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
        fd.close();
    }
    bytes.resize(count > 0 ? static_cast<std::size_t>(count) : 0);

    return bytes;
}

// How a Shell ended, from what waitid says about it.
StepResult resultOf(const siginfo_t &info) {
    if (info.si_code == CLD_EXITED) return {StepResult::End::kExited, info.si_status & 0xff};
    if (info.si_status == SIGINT) return {StepResult::End::kInterrupted, 0};

    return {StepResult::End::kSignaled, info.si_status};
}

#ifdef __linux__
// Whether process group group has processes that ended, and none that still runs.
// Processes stay in their group until their parent waits for them, and in a container
// maybe nobody does that for orphans. Returns false when /proc can't tell.
bool hasOnlyZombies(pid_t group) {
    namespace fs = std::filesystem;

    // The ids in the /proc of another PID namespace mean other processes.
    std::error_code error;
    if (fs::read_symlink("/proc/self", error) != std::to_string(getpid())) return false;

    bool found = false;
    fs::directory_iterator entry("/proc", error);
    for (; !error && entry != fs::directory_iterator(); entry.increment(error)) {
        const std::string name = entry->path().filename().string();
        if (name.find_first_not_of("0123456789") != std::string::npos) continue;

        // "<pid> (<name>) <state> <parent> <group> ...", where the name may hold anything.
        std::ifstream file(entry->path() / "stat", std::ios::binary);
        // Not through the buffer's iterators: those throw when the process is gone by now.
        std::string stat;
        std::getline(file, stat, '\0');
        const std::size_t name_end = stat.rfind(')');
        if (name_end == std::string::npos) continue;

        std::istringstream fields(stat.substr(name_end + 1));
        char state = '\0';
        pid_t parent = 0;
        pid_t process_group = 0;
        fields >> state >> parent >> process_group;
        if (!fields || process_group != group) continue;

        // The number of threads is 14 fields further on. A process whose first thread
        // ended looks like a zombie while its other threads run.
        std::string skipped;
        for (int i = 0; i < 14; ++i) {
            fields >> skipped;
        }
        long threads = 0;
        fields >> threads;
        if ((state != 'Z' && state != 'X') || !fields || threads > 1) return false;

        found = true;
    }

    return found && !error;
}
#else
// Only done on Linux. On macOS kill itself fails for a group with only zombies.
bool hasOnlyZombies(pid_t /*group*/) {
    return false;
}
#endif

// Whether error, which kill gave for a process group, means that nothing in it runs.
// macOS gives EPERM when only zombies are left. Elsewhere that means processes that
// notch may not signal, such as those of another user.
bool meansGone(int error) {
#ifdef __APPLE__
    if (error == EPERM) return true;
#endif

    return error == ESRCH;
}

// A started Step. Its Shell's process id is also the id of its process group.
struct Step {
    pid_t pid;
    FileDescriptor input;  // the write end of its stdin, only kept open: see closeUnreadInputs
    FileDescriptor out;
    FileDescriptor err;
    bool ended = false;   // its Shell ended
    bool reaped = false;  // and was waited for, so the system may use its id again
    bool gone = false;    // nothing in its process group is left to wait for
};

}  // namespace

struct ProcessGroup::Impl {
    enum class Phase {
        kRunning,
        kAsked,
        kKilled,
        kFinished,
    };

    explicit Impl(std::chrono::milliseconds grace)
        : grace_period(grace), signals(makeSignalPipe()), takeover(std::in_place, signals.write_end.get()) {}

    // Puts the signals that came in into caught, except SIGCHLD, which only has to
    // wake poll.
    void readSignals() {
        while (true) {
            const std::string bytes = readAvailable(signals.read_end, 256);
            if (bytes.empty()) return;

            for (const char byte : bytes) {
                if (byte != SIGCHLD) {
                    caught.push_back(byte);
                }
            }
        }
    }

    // Gives at most size bytes that a stream of Step id holds as an event.
    void readOutput(StepId id, OutputStream stream, std::size_t size) {
        FileDescriptor &fd = stream == OutputStream::kOut ? steps.at(id).out : steps.at(id).err;
        if (fd.get() < 0) return;

        std::string bytes = readAvailable(fd, size);
        if (!bytes.empty()) {
            events.push_back(Output{id, stream, std::move(bytes)});
        }
    }

    // Gives everything both streams of Step id hold at this moment. What a process
    // goes on writing meanwhile is left, so this always ends.
    void drain(StepId id) {
        for (const OutputStream stream : {OutputStream::kOut, OutputStream::kErr}) {
            const FileDescriptor &fd = stream == OutputStream::kOut ? steps.at(id).out : steps.at(id).err;
            int size = 0;
            if (fd.get() < 0 || ioctl(fd.get(), FIONREAD, &size) != 0 || size <= 0) continue;

            readOutput(id, stream, static_cast<std::size_t>(size));
        }
    }

    // Gives Ended when the Shell of Step id ended, after what it wrote. Leaves the
    // Shell unreaped: until the stop its id has to stay that of the process group.
    void checkShell(StepId id) {
        Step &step = steps.at(id);
        if (step.ended) return;

        siginfo_t info{};
        int result;
        do {
            result = waitid(P_PID, static_cast<id_t>(step.pid), &info, WEXITED | WNOHANG | WNOWAIT);
        } while (result != 0 && errno == EINTR);
        if (result == 0 && info.si_pid == 0) return;

        step.ended = true;
        drain(id);
        if (result == 0) {
            events.push_back(Ended{id, resultOf(info)});
        } else {
            // Something else in notch waited for it, so how it ended isn't known.
            step.reaped = true;
            events.push_back(Ended{id, {StepResult::End::kExited, 1}});
        }
    }

    // Closes the stdin of each ended Step that no process reads any more, so that a
    // group can run more Steps than notch may have descriptors open. The end of the
    // Shell isn't enough: what it left behind may still read, and must see no end.
    void closeUnreadInputs() {
        std::vector<Step *> candidates;
        std::vector<pollfd> polled;
        for (auto &[id, step] : steps) {
            if (!step.ended || step.input.get() < 0) continue;

            candidates.push_back(&step);
            // macOS reports nothing for an entry that asks for no events.
            polled.push_back({step.input.get(), POLLOUT, 0});
        }
        if (polled.empty() || poll(polled.data(), static_cast<nfds_t>(polled.size()), 0) <= 0) return;

        for (std::size_t i = 0; i < polled.size(); ++i) {
            // Without a reader Linux gives POLLERR, and macOS POLLHUP.
            if ((polled[i].revents & (POLLERR | POLLHUP)) != 0) {
                candidates[i]->input.close();
            }
        }
    }

    // During a stop: reaps the Shell of step once it ended, and notes whether
    // anything in its process group is left to wait for. Only looks for zombies when
    // check_zombies is true.
    void settle(Step &step, bool check_zombies) const {
        if (step.gone) return;

        if (!step.ended) {
            step.gone = phase == Phase::kKilled && isOutOfReach(step);
            return;
        }

        if (!step.reaped) {
            if (phase == Phase::kKilled) {
                // For a process that was being started while the first one was sent.
                kill(-step.pid, SIGKILL);
            }
            reap(step);
        }

        // Killed processes aren't waited for: in a container maybe nobody reaps
        // them, and then the group never gets empty.
        step.gone = phase == Phase::kKilled || (kill(-step.pid, 0) != 0 && meansGone(errno)) ||
                    (check_zombies && hasOnlyZombies(step.pid));
    }

    void settleAll(bool check_zombies) {
        for (auto &[id, step] : steps) {
            settle(step, check_zombies);
        }
    }

    // Whether notch may not signal the Shell of step, as when that became sudo.
    static bool isOutOfReach(const Step &step) { return kill(step.pid, 0) != 0 && errno == EPERM; }

    // Waits for the Shell of step, which ended or was killed. One that is out of reach
    // may go on, so that is only reaped when it ended.
    static void reap(Step &step) {
        while (waitpid(step.pid, nullptr, isOutOfReach(step) ? WNOHANG : 0) < 0 && errno == EINTR) {
        }
        step.ended = true;
        step.reaped = true;
    }

    // Reaps the Shell pid of a discarded Step, and before that kills what was started in
    // its process group since the first SIGKILL. Returns false when the Shell still runs,
    // which is only possible when waits is false.
    static bool reapDiscarded(pid_t pid, bool waits) {
        siginfo_t info{};
        int result;
        do {
            result = waitid(P_PID, static_cast<id_t>(pid), &info, WEXITED | WNOWAIT | (waits ? 0 : WNOHANG));
        } while (result != 0 && errno == EINTR);
        // On a failure something else in notch waited for it, so its id may be that of
        // another process.
        if (result != 0) return true;
        if (info.si_pid == 0) return false;

        kill(-pid, SIGKILL);
        while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {
        }

        return true;
    }

    // Reaps the Shells of discarded Steps that were out of reach and have ended since.
    void reapDiscardedShells() {
        std::erase_if(discarded_shells, [](pid_t pid) { return reapDiscarded(pid, false); });
    }

    void discard(StepId id) {
        const auto entry = steps.find(id);
        if (entry == steps.end()) return;

        const Step &step = entry->second;
        if (!step.reaped) {
            // The id is still that of this Shell, since nobody waited for it.
            kill(-step.pid, SIGKILL);
            const bool is_out_of_reach = kill(step.pid, SIGKILL) != 0 && errno == EPERM;
            if (!reapDiscarded(step.pid, !is_out_of_reach)) {
                discarded_shells.push_back(step.pid);
            }
        } else if (!step.gone) {
            kill(-step.pid, SIGKILL);
        }

        steps.erase(entry);
        std::erase_if(events, [id](const Event &event) { return isOf(event, id); });
    }

    // Whether event is about Step id.
    static bool isOf(const Event &event, StepId id) {
        if (const auto *output = std::get_if<Output>(&event)) return output->id == id;
        if (const auto *ended = std::get_if<Ended>(&event)) return ended->id == id;
        if (const auto *killed = std::get_if<Killed>(&event)) return killed->id == id;

        return false;
    }

    // Sends signal to every process group that may have processes left.
    void signalAll(int signal) const {
        for (const auto &[id, step] : steps) {
            if (!step.gone) {
                kill(-step.pid, signal);
            }
        }
    }

    void killAll() {
        if (phase == Phase::kKilled || phase == Phase::kFinished) return;

        signalAll(SIGKILL);
        phase = Phase::kKilled;
    }

    // Brings the stop further: kills what is left when the grace period is over, and
    // finishes when nothing is left.
    void continueStop() {
        const Clock::time_point now = Clock::now();
        const bool is_over = phase == Phase::kAsked && now >= deadline;
        const bool check_zombies = is_over || now >= next_zombie_check;
        if (check_zombies) {
            next_zombie_check = now + kZombieCheckInterval;
        }
        settleAll(check_zombies);

        if (is_over) {
            for (const auto &[id, step] : steps) {
                // This fails when all that is left is out of reach.
                if (!step.gone && kill(-step.pid, SIGKILL) == 0) {
                    events.push_back(Killed{id});
                }
            }
            phase = Phase::kKilled;
            settleAll(false);
        }

        if (!std::all_of(steps.begin(), steps.end(), [](const auto &entry) { return entry.second.gone; })) return;

        // Not until the end of each stream: a process that left its group may hold
        // it open.
        for (const auto &[id, step] : steps) {
            drain(id);
        }
        phase = Phase::kFinished;
    }

    // Takes in everything that happened, without waiting.
    void update() {
        readSignals();
        reapDiscardedShells();
        for (const auto &[id, step] : steps) {
            readOutput(id, OutputStream::kOut, kReadSize);
            readOutput(id, OutputStream::kErr, kReadSize);
            checkShell(id);
        }

        if (phase == Phase::kAsked || phase == Phase::kKilled) {
            continueStop();
        }
    }

    // How long poll may wait, in milliseconds; -1 is until something happens. Rounds up,
    // so that waiting for a moment doesn't take many short polls.
    int pollTimeout(std::optional<Clock::time_point> until) const {
        const bool is_asked = phase == Phase::kAsked;
        if (!is_asked && !until) return -1;

        Clock::time_point moment = is_asked ? deadline : *until;
        if (until) {
            moment = std::min(moment, *until);
        }

        const bool probes = is_asked && std::any_of(steps.begin(), steps.end(), [](const auto &entry) { return entry.second.ended && !entry.second.gone; });
        const auto left = std::chrono::ceil<std::chrono::milliseconds>(moment - Clock::now());
        const std::chrono::milliseconds longest = probes ? kProbeInterval : std::chrono::minutes(1);

        return static_cast<int>(std::clamp(left, std::chrono::milliseconds(0), longest).count());
    }

    // Waits until update may have something to do, or until has passed. A failing poll
    // only makes that sooner.
    void wait(std::optional<Clock::time_point> until) const {
        std::vector<pollfd> polled = {{signals.read_end.get(), POLLIN, 0}};
        for (const auto &[id, step] : steps) {
            // poll skips an entry whose descriptor is negative, but macOS counts it.
            for (const int fd : {step.out.get(), step.err.get()}) {
                if (fd >= 0) {
                    polled.push_back({fd, POLLIN, 0});
                }
            }
        }

        poll(polled.data(), static_cast<nfds_t>(polled.size()), pollTimeout(until));
    }

    const std::chrono::milliseconds grace_period;
    Pipe signals;
    std::optional<SignalTakeover> takeover;  // empty once the signal handling is restored
    std::map<StepId, Step> steps;            // those that weren't discarded
    StepId next_id = 0;
    std::vector<pid_t> discarded_shells;  // of discarded Steps, that may still run and weren't reaped
    std::deque<int> caught;               // signals to report, oldest first
    std::deque<Event> events;             // what else to report, oldest first
    Phase phase = Phase::kRunning;
    Clock::time_point deadline{};  // the end of the grace period, once asked
    Clock::time_point next_zombie_check{};
    // When the last update of next began, if the until of that call had passed by then.
    // Empty again once next gave TimedOut, so that every TimedOut follows a look of its own.
    std::optional<Clock::time_point> last_look;
    int end_signal = SIGTERM;  // the signal behind the last EndRequested
};

ProcessGroup::ProcessGroup(std::chrono::milliseconds grace_period)
    : impl_(std::make_unique<Impl>(grace_period)) {
}

ProcessGroup::~ProcessGroup() {
    impl_->killAll();
    for (auto &[id, step] : impl_->steps) {
        if (!step.reaped) {
            Impl::reap(step);
        }
    }
    impl_->reapDiscardedShells();

    impl_->takeover.reset();
    impl_->readSignals();
    for (const int signal : impl_->caught) {
        raise(signal);
    }
}

ProcessGroup::StepId ProcessGroup::start(const Shell &shell, std::string_view step, const std::filesystem::path &cwd,
                                         const std::map<std::string, std::string> &env) {
    // Everything the child needs is built here, so it doesn't allocate.
    std::vector<std::string> arguments = {shell.program.string(), "-c", std::string(step)};
    std::vector<char *> argv = pointersTo(arguments);
    std::vector<std::string> environment = mergeEnvironment(ownEnvironment(), env, false);
    std::vector<char *> envp = pointersTo(environment);
    const std::string folder = cwd.string();

    impl_->closeUnreadInputs();

    // Each Step has its own stdin: a program that makes its stdin non-blocking
    // would otherwise change that of the others.
    Pipe in_pipe = makePipe();
    Pipe out_pipe = makePipe();
    Pipe err_pipe = makePipe();
    Pipe report = makePipe();
    setNonBlocking(out_pipe.read_end);
    setNonBlocking(err_pipe.read_end);

    // Nothing may throw between the fork and keeping the Step.
    const StepId id = impl_->next_id;
    std::map<StepId, Step> started;
    started.try_emplace(id, Step{-1, std::move(in_pipe.write_end), std::move(out_pipe.read_end), std::move(err_pipe.read_end)});

    pid_t pid;
    int fork_error;
    {
        // A signal between the fork and restoreInChild would run notch's handler in the
        // child, which writes to notch's pipe: one Ctrl-C would then count twice.
        const BlockSignals block_signals;

        pid = fork();
        fork_error = errno;
        if (pid == 0) {
            setpgid(0, 0);
            impl_->takeover->restoreInChild();

            const int report_fd = report.write_end.get();
            redirect(in_pipe.read_end.get(), STDIN_FILENO, report_fd);
            redirect(out_pipe.write_end.get(), STDOUT_FILENO, report_fd);
            redirect(err_pipe.write_end.get(), STDERR_FILENO, report_fd);
            execChild(folder.c_str(), argv.data(), envp.data(), report_fd);
        }
    }
    if (pid < 0) throw StepStartError("cannot start a process: " + errorText(fork_error));

    // The child does this too. Whoever is first, the group is there from here on.
    setpgid(pid, pid);
    report.write_end.close();

    ChildError failure{};
    if (readChildError(report.read_end.get(), failure)) {
        waitFor(pid, "the step");
        throw startError(failure, arguments[0], folder);
    }

    started.at(id).pid = pid;
    impl_->steps.merge(started);
    ++impl_->next_id;

    return id;
}

std::optional<ProcessGroup::Event> ProcessGroup::next(std::optional<std::chrono::steady_clock::time_point> until) {
    while (true) {
        if (!impl_->caught.empty()) {
            const int signal = impl_->caught.front();
            impl_->caught.pop_front();
            if (signal == SIGINT) return Interrupted{};

            impl_->end_signal = signal;
            return EndRequested{};
        }

        if (!impl_->events.empty()) {
            Event event = std::move(impl_->events.front());
            impl_->events.pop_front();
            return event;
        }

        if (impl_->phase == Impl::Phase::kFinished) return std::nullopt;

        if (until && impl_->last_look && *impl_->last_look >= *until) {
            impl_->last_look.reset();
            return TimedOut{};
        }

        const Clock::time_point now = Clock::now();
        const bool has_passed = until && now >= *until;
        impl_->last_look = has_passed ? std::optional(now) : std::nullopt;
        impl_->update();

        const bool has_event = !impl_->caught.empty() || !impl_->events.empty();
        if (!has_event && !has_passed && impl_->phase != Impl::Phase::kFinished) {
            impl_->wait(until);
        }
    }
}

void ProcessGroup::discard(StepId id) {
    impl_->discard(id);
}

void ProcessGroup::askToStop(StopRequest request) {
    if (impl_->phase != Impl::Phase::kRunning) return;

    impl_->signalAll(request == StopRequest::kInterrupt ? SIGINT : SIGTERM);
    const Clock::time_point now = Clock::now();
    impl_->deadline = now + impl_->grace_period;
    impl_->next_zombie_check = now + kZombieCheckInterval;
    impl_->phase = Impl::Phase::kAsked;
}

void ProcessGroup::killAll() {
    impl_->killAll();
}

void ProcessGroup::endNotch() {
    endBySignal(impl_->end_signal);
}

}  // namespace notch
