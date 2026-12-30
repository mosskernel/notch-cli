#ifndef NOTCH_PROCESS_H_
#define NOTCH_PROCESS_H_

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>

namespace notch {

// Which command-line syntax a Shell takes: sh -c, or cmd.exe /d /s /c.
enum class ShellKind {
    kSh,
    kCmd,
};

// The program that runs each Step.
struct Shell {
    ShellKind kind;
    std::filesystem::path program;  // absolute: /bin/sh, sh.exe found on PATH, or cmd.exe
};

// Unix: /bin/sh. Windows: the first sh.exe on PATH, otherwise cmd.exe from
// the Windows system folder. Throws StepStartError on Windows when the system
// folder can't be read; never throws on Unix.
Shell findShell();

// How a Step's process ended.
struct StepResult {
    enum class End {
        kExited,
        kSignaled,
        kInterrupted,
    };
    End end;
    int code;  // exit code for kExited, signal number for kSignaled; 0 for kInterrupted

    // Whether notch itself got a Ctrl-C, or a Ctrl-Break on Windows, while the Step
    // ran. Set by runStep only, and separate from end: a Step that catches the
    // Ctrl-C can end in any way, and one can end by an interrupt that notch didn't
    // get. ProcessGroup leaves it false, since it gives Interrupted events.
    bool notch_interrupted = false;

    // Whether notch itself got a SIGQUIT while the Step ran, which asks it to end. Set
    // by runStep only, always false on Windows, and separate from end, as
    // notch_interrupted is. ProcessGroup leaves it false, since it gives EndRequested
    // events.
    bool notch_quit = false;
};

// Thrown by runStep and runCaptured when the process can't be started or
// waited for, or its output can't be read, by ProcessGroup when it can't be set
// up or can't start a Step, and by findShell when no Shell can be found. what()
// is the reason.
class StepStartError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// Runs step through shell in cwd, with env merged over notch's own
// environment, stdio inherited, and waits for it. While it waits, SIGINT and
// SIGQUIT (Unix) or Ctrl-C and Ctrl-Break (Windows) don't end notch, and the
// Step receives them with their default action. notch's own handling of them is
// as before once it returns or throws.
//
// The result's notch_interrupted tells whether notch got a SIGINT (Unix) or a
// Ctrl-C or Ctrl-Break (Windows) during this call. It says nothing about an earlier
// Step. SIGQUIT doesn't count. On Windows, one that comes just as the Step ends can
// be missed. notch_quit tells the same about a SIGQUIT, on Unix only. The caller
// decides whether notch then goes on or calls endNotchByQuit.
//
// Throws StepStartError when the process can't be started, waited for or its
// exit code read.
StepResult runStep(const Shell &shell, std::string_view step,
                   const std::filesystem::path &cwd,
                   const std::map<std::string, std::string> &env);

// Ends notch by the default action of SIGQUIT, so that whoever started notch sees how
// it ended. Call it only after a result with notch_quit. No destructor runs and no
// stream is flushed, so flush them first. On Windows, where notch_quit is never set, it
// ends notch with exit code 1.
[[noreturn]] void endNotchByQuit();

// How a program run by runCaptured ended, and everything it wrote.
struct CapturedResult {
    int exit_code;    // the program's own, or 128 + signal when a signal ended it (Unix)
    std::string out;  // stdout, byte for byte; may hold NUL bytes
    std::string err;  // stderr, byte for byte; may hold NUL bytes
};

// The absolute path of the first program called name in the folders on PATH,
// in PATH order, or std::nullopt when there is none or PATH is not set. name
// has no folder and no extension. Unix: a regular file notch may execute.
// Windows: a regular file called <name>.exe; no other extension is tried.
// Empty PATH entries are skipped. Never runs the program.
std::optional<std::filesystem::path> findOnPath(std::string_view name);

// Runs program directly, without the Shell, in cwd, and waits for it.
//
// program is an absolute path, such as findOnPath returns. args are its
// arguments without the program name; each reaches the program exactly as
// given, whatever spaces, quotes or newlines it holds, and may be empty. The
// program gets notch's own environment unchanged and reads an empty stdin.
// Its stdout and stderr are captured whole, however much it writes to either.
// notch's own signal handling is left alone, so Ctrl-C may end notch.
//
// A non-zero exit code is not an error: it is in the result. Throws
// StepStartError when the program can't be started (it is missing, or cwd is
// not a folder), its output can't be read, or it can't be waited for.
CapturedResult runCaptured(const std::filesystem::path &program, std::span<const std::string> args,
                           const std::filesystem::path &cwd);

// Which of its two output streams a Step wrote to.
enum class OutputStream {
    kOut,
    kErr,
};

// How ProcessGroup::askToStop asks the processes to stop.
enum class StopRequest {
    kEnd,        // SIGTERM on Unix
    kInterrupt,  // SIGINT on Unix; both are Ctrl-Break on Windows
};

// Runs several Steps at the same time, and stops them together with every process
// they started: on Unix the process group of each Step, on Windows its job. A
// process that leaves its process group, such as a daemon, is out of reach on Unix.
//
// The caller starts Steps and calls next in a loop, which gives what happens as
// one event at a time. To finish, also when every Step ended by itself, it calls
// askToStop or killAll, and then next until that returns std::nullopt.
//
// A Step here has no terminal: its stdin never gives input and never ends while
// the object lives, and its stdout and stderr come out of next as Output. Ctrl-C
// reaches notch and not the Steps, so the caller decides what it does.
//
// While an object lives:
// - It is the only one: at most one ProcessGroup exists at a time. It is used from
//   one thread.
// - It takes over how notch handles interrupts and requests to end, and gives them
//   as Interrupted and EndRequested. A SIGHUP that was ignored when the object was
//   constructed, as under nohup, stays ignored, also in the Steps, and gives no
//   event.
// - Writing to a closed pipe is an error for notch, on its streams, instead of its
//   end. The Steps don't inherit that.
// - On Windows, notch's own stdout and stderr don't translate line ends, so that
//   Output can be written byte for byte. For that, callers flush both before they
//   construct the object and before they destroy it.
class ProcessGroup {
public:
    // Tells the Steps of one ProcessGroup apart. The first Step that starts gets
    // 0, and each next one the number after it; a start that throws uses none.
    using StepId = std::size_t;

    // Bytes that a Step, or a process it started, wrote. They are in the order
    // written within one stream of one Step, split at any place, never empty, and
    // may hold NUL bytes. The order between the two streams isn't known.
    struct Output {
        StepId id;
        OutputStream stream;
        std::string bytes;
    };

    // A Step's Shell ended, with result as runStep would give it, except that
    // notch_interrupted and notch_quit are always false. What it started may still
    // run, until the group is stopped.
    struct Ended {
        StepId id;
        StepResult result;
    };

    // Something of the Step still ran when the grace period was over, and was
    // killed: its Shell, or a process that it started.
    struct Killed {
        StepId id;
    };

    // The user pressed Ctrl-C, or Ctrl-Break on Windows: SIGINT on Unix.
    struct Interrupted {};

    // notch was asked to end, by SIGTERM, SIGHUP or SIGQUIT. Unix only. The caller
    // stops everything, and then calls endNotch.
    struct EndRequested {};

    // The moment that next was asked to wait until has passed.
    struct TimedOut {};

    using Event = std::variant<Output, Ended, Killed, Interrupted, EndRequested, TimedOut>;

    // A group without Steps. grace_period is how long processes get to stop after
    // askToStop; it isn't negative, and 0 gives them no time. Throws StepStartError
    // when the group can't be set up, and then leaves notch's signal handling as it
    // was.
    explicit ProcessGroup(std::chrono::milliseconds grace_period);

    ProcessGroup(const ProcessGroup &) = delete;
    ProcessGroup &operator=(const ProcessGroup &) = delete;

    // Kills what still runs, without a grace period, and puts back all signal
    // handling, and on Windows the line ends, as they were before the constructor.
    // A signal that came in but that next hasn't reported is then raised again, so
    // that it isn't lost; that may end notch.
    ~ProcessGroup();

    // Starts step through shell in cwd, with env merged over notch's own
    // environment, as runStep does, and returns without waiting for it to end.
    // Not to be called after askToStop or killAll. Throws StepStartError when the
    // Step can't be started, for example because cwd doesn't exist. The other Steps
    // aren't affected by that, and no event follows for the one that failed.
    StepId start(const Shell &shell, std::string_view step, const std::filesystem::path &cwd,
                 const std::map<std::string, std::string> &env);

    // Waits until there is an event and returns it. Returns std::nullopt only after
    // askToStop or killAll, once everything has ended and all output was given, and
    // keeps doing so. Before that it goes on waiting when no Step runs, since a
    // Ctrl-C can still come. Doesn't throw StepStartError.
    //
    // With until, it waits no longer than that moment. Events that are there come
    // first. Once until has passed, next looks once more at what happened, gives that,
    // one event for each call as always, and then gives TimedOut. So until may be in the
    // past, which asks for what is there without waiting, and a Step that never stops
    // writing can't hold TimedOut up. A call without until never gives TimedOut. Each call
    // has its own until: a moment that an earlier call was given means nothing any more.
    //
    // Every started Step gives exactly one Ended, unless it is discarded before that:
    // when its Shell ends, after all output that the Shell itself wrote. Output with that
    // id can still follow, from processes it left behind. Every Ctrl-C gives one
    // Interrupted, also while the group is stopping, and a request to end gives
    // EndRequested. Neither stops anything by itself.
    //
    // The grace period is watched here, so keep calling next after askToStop. When
    // it is over, whatever still runs is killed, with one Killed for each Step
    // concerned, in start order. Don't rely on whether a Step's Killed or its Ended
    // comes first.
    //
    // A process that is out of reach isn't waited for, also when it still holds an
    // output stream of its Step; what it writes afterwards is lost. A Shell that
    // notch may not signal can still run when next returns std::nullopt, and then
    // gives no Ended.
    std::optional<Event> next(std::optional<std::chrono::steady_clock::time_point> until = std::nullopt);

    // Kills at once everything that the Step called id still has: its Shell and what
    // that started, also what an ended Shell left behind. Drops its events that weren't
    // given yet, and frees what the group keeps for it: its process table entry,
    // descriptors and buffers. next gives no event with that id afterwards, also no
    // Killed, and stopping doesn't concern it any more. The id isn't used again, and other
    // Steps and their ids don't change.
    //
    // id is that of a Step that start returned. This may be called before or after its
    // Ended was given, and before or after askToStop. A second call for the same id does
    // nothing. It doesn't wait for a process that notch may not signal: that can go on,
    // and is freed later, when it ends while the group lives.
    //
    // Only for ready checks. What an ordinary Step leaves in the background has to run
    // until the group is stopped, and this would kill it.
    void discard(StepId id);

    // Asks every process of every Step to stop, also those that a Step which
    // already ended left behind, and starts the grace period. Returns without
    // waiting for them. How they end is still given by next. A second call does
    // nothing, whatever its request, and neither does one after killAll.
    void askToStop(StopRequest request);

    // Kills every process of every Step at once, also during the grace period.
    // Returns without giving events: next still gives the output that is left and
    // the Ended of every Shell that hadn't ended, but no Killed for this. A second
    // call does nothing.
    void killAll();

    // Ends notch by the default action of the signal behind the last EndRequested,
    // so that whoever started notch sees how it ended. Call it only after an
    // EndRequested, once next returned std::nullopt. No destructor runs and no
    // stream is flushed, so flush them first. On Windows, where there is no
    // EndRequested, it ends notch with exit code 1.
    [[noreturn]] void endNotch();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace notch

#endif  // NOTCH_PROCESS_H_
