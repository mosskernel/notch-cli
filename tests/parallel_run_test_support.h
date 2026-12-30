#ifndef NOTCH_TESTS_PARALLEL_RUN_TEST_SUPPORT_H_
#define NOTCH_TESTS_PARALLEL_RUN_TEST_SUPPORT_H_

// Header-only fixture for the tests of runParallel, and Steps for every test that runs
// several Targets or a Service.

#ifndef _WIN32
#include <errno.h>
#include <signal.h>
#include <sys/types.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <deque>
#include <filesystem>
#include <functional>
#include <iterator>
#include <map>
#include <ostream>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "notch/parallel_run.h"
#include "notch/process.h"
#include "notch/project.h"
#include "target_check_test_support.h"
#include "test_support.h"

namespace notch {

// So long that a test in which it runs out fails or is noticed.
constexpr std::chrono::milliseconds kLongGrace = std::chrono::seconds(20);

// A Step that runs for a minute, unless it is stopped.
inline const std::string kIdle = "n=0; while [ $n -lt 1200 ]; do sleep 0.05; n=$((n+1)); done";

// A Step that ends once file exists, or fails when that takes too long.
inline std::string waitFor(const std::string &file) {
    return "n=0; while [ ! -f " + file + " ] && [ $n -lt 400 ]; do sleep 0.05; n=$((n+1)); done; [ -f " + file + " ]";
}

// A Step of a Service that writes its process id in <name>.pid and a line in <name>.runs,
// and goes on until it is stopped.
inline std::string serve(const std::string &name) {
    return "echo $$ > " + name + ".pid; echo x >> " + name + ".runs; " + kIdle;
}

// A ready check for serve that leaves <name>.passed when it passes.
inline std::string whenServing(const std::string &name) {
    return "[ -f " + name + ".runs ] && touch " + name + ".passed";
}

// A command for a ready check of which only the first run does step, which exits. Each later
// one goes on without output until it is stopped, so at the time limit the first is the last
// that has something to show. The process id of the latest is in check.pid.
inline std::string onlyFirstCheck(const std::string &step) {
    return "echo $$ > check.pid; [ ! -f checked.txt ] || exec sleep 60; touch checked.txt; " + step;
}

// Lets a Target take part in counting how many run at once: name is there while step
// runs. Give each Target its own name.
inline std::string whileRunning(const std::string &name, const std::string &step) {
    return "touch run." + name + "; " + step + "; rm run." + name;
}

// Adds a line to counts.txt with how many Steps in whileRunning run now.
inline const std::string kCountRunning = "set -- run.*; echo $# >> counts.txt";

// The highest of the numbers in counts, such as kCountRunning writes, or 0 without any.
inline int highestOf(const std::string &counts) {
    std::istringstream numbers(counts);
    int highest = 0;
    for (int number = 0; numbers >> number;) {
        highest = std::max(highest, number);
    }

    return highest;
}

// Keeps what is written, and does something once certain texts have been flushed.
class WatchedBuffer : public std::stringbuf {
public:
    // Does action once everything in shown is there. Several are done in the order added.
    void whenShown(std::vector<std::string> shown, std::function<void()> action) {
        reactions_.push_back({std::move(shown), std::move(action)});
    }

    // Makes every later flush fail.
    void breakDown() { broken_ = true; }

protected:
    int sync() override {
        while (!broken_ && !reactions_.empty() && isShown(reactions_.front().shown)) {
            const std::function<void()> action = std::move(reactions_.front().action);
            reactions_.pop_front();
            action();
        }

        return broken_ ? -1 : 0;
    }

private:
    struct Reaction {
        std::vector<std::string> shown;
        std::function<void()> action;
    };

    bool isShown(const std::vector<std::string> &texts) const {
        const std::string content = str();
        return std::all_of(texts.begin(), texts.end(), [&](const std::string &text) { return content.find(text) != std::string::npos; });
    }

    std::deque<Reaction> reactions_;
    bool broken_ = false;
};

// Also writes a line to the log for every finish: "(succeeded <name>)" or "(failed <name>)",
// so that the log shows what came before it.
class WritingCheck : public RecordingCheck {
public:
    WritingCheck(std::set<std::string> up_to_date, std::ostream &log)
        : RecordingCheck(std::move(up_to_date), log), log_(log) {}

    void finish(const Target &target, bool succeeded) override {
        RecordingCheck::finish(target, succeeded);
        log_ << '(' << calls().back() << ")\n"
             << std::flush;
    }

private:
    std::ostream &log_;
};

// The names of the Targets in a stage, of those that it waits for, and of the Services
// that the stage itself needs. It also waits for every Service that it or one of its
// Targets needs, so those need not be in waits_for.
struct StageNames {
    std::vector<std::string> targets;
    std::vector<std::string> waits_for = {};
    std::vector<std::string> needs = {};
};

using Names = std::vector<std::string>;

inline ParallelOptions withJobs(std::size_t jobs) {
    return {jobs, false, kLongGrace};
}

inline ParallelOptions keepGoing(std::size_t jobs, std::chrono::milliseconds grace_period = kLongGrace) {
    return {jobs, true, grace_period};
}

inline Names namesOf(const std::vector<const Target *> &targets) {
    Names names;
    for (const Target *target : targets) {
        names.push_back(target->name);
    }

    return names;
}

// Runs Targets at the same time, in a TempDir, through the real Shell.
class ParallelRunTest : public ::testing::Test {
protected:
    void SetUp() override {
        if (findShell().kind == ShellKind::kCmd) GTEST_SKIP() << "these Steps use sh syntax";
    }

    void addTarget(const std::string &name, const std::vector<std::string> &steps,
                   const std::filesystem::path &cwd = {}, const std::map<std::string, std::string> &env = {}) {
        targets_.push_back(Target{name, "", steps, cwd, env, {}});
    }

    // Adds a Service with one Step or more. It only gets a ready check in a run when
    // something there needs it.
    void addService(const std::string &name, const std::vector<std::string> &steps, const std::string &ready,
                    std::chrono::seconds ready_timeout = std::chrono::seconds(60)) {
        addTarget(name, steps);
        targets_.back().ready = ready;
        targets_.back().ready_timeout = ready_timeout;
    }

    // Lets the Target called name need services in runStages.
    void letNeed(const std::string &name, const std::vector<std::string> &services) { needs_[name] = services; }

    // Runs every Target that was added, and returns the exit code.
    int runAll(std::chrono::milliseconds grace_period = kLongGrace) {
        ParallelStage stage;
        std::size_t width = 0;
        for (const Target &target : targets_) {
            stage.targets.push_back({target.name, &target, root_.path()});
            width = std::max(width, target.name.size());
        }

        ParallelOptions options;
        options.grace_period = grace_period;

        AlwaysRun check;
        return runParallel({&stage, 1}, width, options, check, findShell(), out_, log_).exit_code;
    }

    // Runs the Targets that were added, in stages. args are those of the Target
    // called args_target.
    ParallelResult runStages(const std::vector<StageNames> &names, const ParallelOptions &options,
                             const std::string &args_target = "", const std::vector<std::string> &args = {}) {
        AlwaysRun check;
        return runStagesWith(check, names, options, args_target, args);
    }

    // Like runStages, with check.
    ParallelResult runStagesWith(TargetCheck &check, const std::vector<StageNames> &names, const ParallelOptions &options,
                                 const std::string &args_target = "", const std::vector<std::string> &args = {}) {
        std::set<std::string> needed;
        for (const StageNames &stage_names : names) {
            needed.insert(stage_names.needs.begin(), stage_names.needs.end());
            for (const std::string &name : stage_names.targets) {
                needed.insert(needs_[name].begin(), needs_[name].end());
            }
        }

        std::vector<ParallelStage> stages;
        std::size_t width = 0;
        for (const StageNames &stage_names : names) {
            ParallelStage &stage = stages.emplace_back();
            for (const std::string &name : stage_names.targets) {
                stage.targets.push_back({name, targetNamed(name), root_.path()});
                stage.targets.back().is_needed_service = needed.contains(name);
                for (const std::string &service : needs_[name]) {
                    stage.targets.back().needs.push_back(targetNamed(service));
                    stage.waits_for.push_back(targetNamed(service));
                }
                if (name == args_target) {
                    stage.targets.back().args = args;
                }
                width = std::max(width, name.size());
            }
            for (const std::string &name : stage_names.waits_for) {
                stage.waits_for.push_back(targetNamed(name));
            }
            for (const std::string &name : stage_names.needs) {
                stage.needs.push_back(targetNamed(name));
                stage.waits_for.push_back(targetNamed(name));
            }
        }

        return runParallel(stages, width, options, check, findShell(), out_, log_);
    }

    const Target *targetNamed(const std::string &name) const {
        const auto found = std::find_if(targets_.begin(), targets_.end(), [&](const Target &target) { return target.name == name; });
        return &*found;
    }

    // The names of the Targets whose Steps were echoed, one for each Step, in order.
    std::vector<std::string> echoedNames() const {
        std::istringstream lines(log_buffer_.str());
        std::vector<std::string> names;
        for (std::string line; std::getline(lines, line);) {
            if (line.starts_with("> ")) {
                names.push_back(line.substr(2, line.find(':') - 2));
            }
        }

        return names;
    }

    // The highest number in counts.txt, or 0 when there is none.
    int highestCount() const { return highestOf(read("counts.txt")); }

    // The content of file in the folder, or empty when it can't be read.
    std::string read(const std::string &file) const {
        return contentOf(root_.path() / file);
    }

    bool exists(const std::string &file) const { return std::filesystem::exists(root_.path() / file); }

    std::string out() const { return out_buffer_.str(); }

    // The log without the echo lines, which repeat whole Steps.
    std::string log() const {
        std::istringstream lines(log_buffer_.str());
        std::string rest;
        for (std::string line; std::getline(lines, line);) {
            if (!line.starts_with("> ")) {
                rest += line + '\n';
            }
        }

        return rest;
    }

    // The lines of the log that notch itself wrote, without the echo lines.
    std::string linesOfNotch() const {
        std::istringstream lines(log());
        std::string own;
        for (std::string line; std::getline(lines, line);) {
            if (line.starts_with("notch: ")) {
                own += line + '\n';
            }
        }

        return own;
    }

    TempDir root_;
    std::deque<Target> targets_;
    std::map<std::string, std::vector<std::string>> needs_;  // by the name of what needs them
    WatchedBuffer out_buffer_;
    WatchedBuffer log_buffer_;
    std::ostream out_{&out_buffer_};
    std::ostream log_{&log_buffer_};
};

// What stops processes that go on needs signals: on Windows, sh.exe only takes part
// in that when the tests run on a console.
#ifndef _WIN32

// Goes before a trap for SIGTERM: a Shell may write to stderr that its sleep was
// terminated too.
inline const std::string kSilent = "exec 2>/dev/null; ";

// Goes on until a signal ends it, in place of kIdle where that is SIGINT. It starts no
// program: bash 3.2, the sh of macOS, loses a SIGINT that comes just as a program it
// waited for ended. It keeps a core busy, so use it only for a Step that has a trap and
// gets its SIGINT soon.
inline const std::string kBusy = "while :; do :; done";

// A Step that says "ready", and on signal "stopping" before it exits with 0.
inline std::string stopsOn(const std::string &signal) {
    return kSilent + "trap 'echo stopping; exit 0' " + signal + "; echo ready; : > ready.txt; " + (signal == "INT" ? kBusy : kIdle);
}

// A Step that says "ready", and ignores every request to stop.
inline const std::string kStubborn = "trap '' TERM INT; echo ready; touch stubborn.txt; " + kIdle;

// Starts step in the background of a Shell that then ends, once file exists.
inline std::string leaveBehind(const std::string &step, const std::string &file) {
    return "{ " + step + "; } & echo $! > left.pid; " + waitFor(file);
}

// Whether the process whose id is in text ends soon: a killed one that isn't
// notch's own child may take a moment to disappear.
inline bool isGone(const std::string &text) {
    if (text.empty()) {
        ADD_FAILURE() << "there is no process id";
        return false;
    }

    const auto pid = static_cast<pid_t>(std::stol(text));
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (kill(pid, 0) == 0) {
        if (std::chrono::steady_clock::now() > deadline) return false;

        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }

    return errno == ESRCH;
}

#endif

}  // namespace notch

#endif  // NOTCH_TESTS_PARALLEL_RUN_TEST_SUPPORT_H_
