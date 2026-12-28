// End-to-end tests of Parallel Targets, through the notch binary on real
// folders. On Unix they also send signals to it, as a terminal or a supervisor
// does. The Steps use sh syntax, so nothing runs here when the Shell is cmd.exe.

#ifndef _WIN32
#include <errno.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "notch/cli.h"
#include "notch/process.h"
#include "test_support.h"

namespace notch {
namespace {

using namespace std::chrono_literals;

// The whole content of file, or empty when it can't be read.
std::string readFile(const std::filesystem::path &file) {
    std::ifstream stream(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

// A Project file for the Project name with the given [targets.*] tables.
std::string projectFile(std::string_view name, std::string_view targets) {
    return "[project]\nname = \"" + std::string(name) + "\"\nversion = \"1.0.0\"\n" + std::string(targets);
}

// The table of a Target with one Step, which may hold any quotes. more holds
// further lines of the table.
std::string target(const std::string &name, const std::string &step, const std::string &more = "") {
    return "[targets." + name + "]\ncommand = '''" + step + "'''\n" + more;
}

// The table of the Parallel Target dev. entries is the list as TOML.
std::string dev(const std::string &entries, const std::string &more = "") {
    return "[targets.dev]\nparallel = [" + entries + "]\n" + more;
}

// The lines of text that start with prefix, without it.
std::vector<std::string> linesAfter(const std::string &text, std::string_view prefix) {
    std::istringstream stream(text);
    std::vector<std::string> lines;
    for (std::string line; std::getline(stream, line);) {
        if (line.starts_with(prefix)) {
            lines.push_back(line.substr(prefix.size()));
        }
    }

    return lines;
}

// Each test gets a Project folder in a TempDir. notch runs there with its stdout
// and stderr redirected into out.txt and err.txt.
class ParallelEndToEndTest : public ::testing::Test {
protected:
    void SetUp() override {
        if (findShell().kind == ShellKind::kCmd) GTEST_SKIP() << "these Steps use sh syntax";
    }

    void writeProject(std::string_view targets) const { dir_.write("notch.toml", projectFile("demo", targets)); }

    // Runs a line of sh in folder, inside the TempDir, and returns its exit code.
    int runLine(const std::string &line, const std::filesystem::path &folder = {}) const {
        const StepResult result = runStep(findShell(), line, dir_.path() / folder, {});
        EXPECT_EQ(result.end, StepResult::End::kExited);

        return result.code;
    }

    // Runs notch with args in folder until it ends, and returns its exit code.
    int runBinary(const std::string &args, const std::filesystem::path &folder = {}) const {
        return runLine(kNotch + args + " > \"" + file("out.txt") + "\" 2> \"" + file("err.txt") + "\"", folder);
    }

    // The path of name in the TempDir, as sh takes it.
    std::string file(const std::string &name) const { return (dir_.path() / name).generic_string(); }

    std::string read(const std::string &name) const { return readFile(dir_.path() / name); }

    bool exists(const std::string &name) const { return std::filesystem::exists(dir_.path() / name); }

    std::string out() const { return read("out.txt"); }

    // notch writes some of its stderr in text mode, which ends lines with \r\n on
    // Windows.
    std::string err() const {
        std::string text = read("err.txt");
        std::erase(text, '\r');
        return text;
    }

    // What notch itself wrote, besides the echo lines.
    std::vector<std::string> notices() const { return linesAfter(err(), "notch: "); }

    inline static const std::string kNotch = "\"" + std::string(NOTCH_BINARY) + "\" ";

    TempDir dir_;
};

using Lines = std::vector<std::string>;

// Running and output

TEST_F(ParallelEndToEndTest, TargetsThatWaitForEachOthersFileBothSucceed) {
    const std::string wait = "; n=0; while [ ! -f \"$OTHER\" ] && [ $n -lt 400 ]; do sleep 0.05; n=$((n+1)); done; [ -f \"$OTHER\" ]";
    writeProject(
            target("backend", "echo > backend.txt" + wait, "env = { OTHER = \"frontend.txt\" }\n") +
            target("frontend", "echo > frontend.txt" + wait, "env = { OTHER = \"backend.txt\" }\n") +
            dev("\"backend\", \"frontend\""));

    const int code = runBinary("run dev");

    EXPECT_EQ(code, kExitOk) << err();
    EXPECT_EQ(notices(), Lines{});
}

TEST_F(ParallelEndToEndTest, BusyTargetsGiveWholeLinesInOrder) {
    const std::string count = "n=0; while [ $n -lt 10000 ]; do echo \"line $n of $NAME\"; n=$((n+1)); done";
    writeProject(
            target("a", count, "env = { NAME = \"first\" }\n") + target("b", count, "env = { NAME = \"second\" }\n") +
            dev("\"a\", \"b\""));
    Lines first;
    Lines second;
    for (int n = 0; n < 10000; ++n) {
        first.push_back("line " + std::to_string(n) + " of first");
        second.push_back("line " + std::to_string(n) + " of second");
    }

    const int code = runBinary("run dev");

    const std::string text = out();
    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(std::count(text.begin(), text.end(), '\n'), 20000);
    // Not EXPECT_EQ, which would print all of them.
    EXPECT_TRUE(linesAfter(text, "a | ") == first);
    EXPECT_TRUE(linesAfter(text, "b | ") == second);
}

TEST_F(ParallelEndToEndTest, StdoutAndStderrStayApartAndNotchsLinesGoToStderr) {
    writeProject(
            target("build", "echo built") + target("backend", "echo out; echo err >&2", "depends_on = [\"build\"]\n") +
            target("web", "echo page") + dev("\"backend\", \"web\""));

    const int code = runBinary("run dev");

    EXPECT_EQ(code, kExitOk);
    EXPECT_TRUE(out() == "built\nbackend | out\nweb     | page\n" || out() == "built\nweb     | page\nbackend | out\n") << out();
    EXPECT_EQ(linesAfter(err(), "> "), (Lines{"build: echo built", "backend: echo out; echo err >&2", "web: echo page"}));
    EXPECT_EQ(linesAfter(err(), "backend | "), Lines{"err"});
    EXPECT_EQ(linesAfter(err(), "").size(), 4U) << err();
}

TEST_F(ParallelEndToEndTest, AListedTargetRunAloneHasNoPrefixAndReadsNotchsStdin) {
    writeProject(target("backend", "cat") + target("frontend", "echo never") + dev("\"backend\", \"frontend\""));

    const int code = runLine("echo hi | " + kNotch + "run backend > out.txt 2> err.txt");

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(out(), "hi\n");
    EXPECT_EQ(err(), "> backend: cat\n");
}

TEST_F(ParallelEndToEndTest, AFailureStopsTheOthersAndExits1) {
    writeProject(
            target("backend", "while [ ! -f ready.txt ]; do sleep 0.05; done; echo in use >&2; exit 3") +
            target("frontend", "echo > ready.txt; n=0; while [ $n -lt 1200 ]; do sleep 0.05; n=$((n+1)); done") +
            dev("\"backend\", \"frontend\""));

    const int code = runBinary("run dev");

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(linesAfter(err(), "backend  | "), Lines{"in use"});
    Lines expected = {"target 'backend' failed: step 1 exited with 3", "stopping 'frontend'"};
#ifdef _WIN32
    // Git's sh.exe doesn't always end on Ctrl-Break while it starts a program in a
    // loop. notch then has to kill it.
    if (notices().size() > expected.size()) {
        expected.push_back("killed 'frontend': still running after 5 seconds");
    }
#endif
    EXPECT_EQ(notices(), expected);
}

// Workspaces

TEST_F(ParallelEndToEndTest, TargetsOfOtherProjectsRunInTheirOwnFoldersWithQualifiedNames) {
    dir_.write("notch-workspace.toml", "[workspace]\nmembers = [\"app\", \"api\", \"web\"]\n");
    dir_.write("app/notch.toml", projectFile("app", dev("\"api/dev\", \"web/dev\"")));
    dir_.write("api/notch.toml", projectFile("api", target("dev", "echo api > here.txt; echo serving")));
    dir_.write("web/notch.toml", projectFile("web", target("dev", "echo web > here.txt; echo bundling >&2")));

    const int code = runBinary("run dev", "app");

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(read("api/here.txt"), "api\n");
    EXPECT_EQ(read("web/here.txt"), "web\n");
    EXPECT_FALSE(exists("app/here.txt"));
    EXPECT_EQ(out(), "api/dev | serving\n");
    EXPECT_EQ(linesAfter(err(), "> "), (Lines{"api/dev: echo api > here.txt; echo serving", "web/dev: echo web > here.txt; echo bundling >&2"}));
    EXPECT_EQ(linesAfter(err(), "web/dev | "), Lines{"bundling"});
}

TEST_F(ParallelEndToEndTest, WithoutAWorkspaceFileOnlyTheParallelTargetIsRefused) {
    writeProject(target("own", "echo ran > own.txt") + dev("\"own\", \"api/dev\""));

    const int code = runBinary("run dev");

    EXPECT_EQ(code, kExitProject);
    EXPECT_EQ(err(), "notch: target 'dev' runs 'api/dev' in parallel, but no notch-workspace.toml was found in " + dir_.path().string() + " or its parents\n");
    EXPECT_FALSE(exists("own.txt"));

    EXPECT_EQ(runBinary("run own"), kExitOk);
    EXPECT_TRUE(exists("own.txt"));
}

#ifndef _WIN32
// Signals and what they leave behind, on Unix

// Runs for a minute, unless it is stopped.
const std::string kIdle = "n=0; while [ $n -lt 1200 ]; do sleep 0.05; n=$((n+1)); done";

// Runs for a minute, and says so when it is asked to stop.
const std::string kStubborn = "trap \"echo asked\" INT TERM; echo $$ > stubborn.pid; echo ready; " + kIdle;

// Whether done returns true within half a minute.
template <typename Condition>
bool eventually(const Condition &done) {
    const auto deadline = std::chrono::steady_clock::now() + 30s;
    while (!done()) {
        if (std::chrono::steady_clock::now() >= deadline) return false;

        std::this_thread::sleep_for(5ms);
    }

    return true;
}

// notch, started by a line of sh that becomes it with exec, so that both have the
// same process id.
class RunningNotch {
public:
    RunningNotch(const std::string &line, const std::filesystem::path &folder) {
        const std::string folder_name = folder.string();
        pid_ = fork();
        if (pid_ == 0) {
            // Whoever runs the tests may ignore some of these, and sh can't undo that.
            for (const int signal : {SIGINT, SIGQUIT, SIGTERM, SIGHUP, SIGPIPE}) {
                ::signal(signal, SIG_DFL);
            }
            if (chdir(folder_name.c_str()) == 0) {
                execl("/bin/sh", "sh", "-c", line.c_str(), static_cast<char *>(nullptr));
            }
            _exit(127);
        }
    }

    RunningNotch(const RunningNotch &) = delete;
    RunningNotch &operator=(const RunningNotch &) = delete;

    // Only has something to stop when the test failed.
    ~RunningNotch() {
        if (pid_ <= 0 || ended_) return;

        kill(pid_, SIGTERM);
        if (!eventually([this] { return hasEnded(); })) {
            kill(pid_, SIGKILL);
            waitpid(pid_, nullptr, 0);
        }
    }

    void send(int signal) const {
        ASSERT_GT(pid_, 0);
        ASSERT_EQ(kill(pid_, signal), 0);
    }

    bool hasEnded() {
        if (!ended_) {
            ended_ = waitpid(pid_, &status_, WNOHANG) == pid_;
        }

        return ended_;
    }

    // Waits until notch ends. Returns its exit code, or minus the signal that ended it.
    int wait() {
        if (!eventually([this] { return hasEnded(); })) {
            ADD_FAILURE() << "notch still runs";
            return 0;
        }

        return WIFSIGNALED(status_) ? -WTERMSIG(status_) : WEXITSTATUS(status_);
    }

private:
    pid_t pid_ = -1;
    int status_ = 0;
    bool ended_ = false;
};

// The Steps of these tests write their process ids in *.pid files before they
// write "ready".
class ParallelEndToEndSignalTest : public ParallelEndToEndTest {
protected:
    static constexpr const char *kRunDev = "run dev > out.txt 2> err.txt < /dev/null";

    // Waits until every text is a whole line of stdout.
    void waitForLines(const Lines &lines) const {
        ASSERT_TRUE(eventually([&] {
            const Lines shown = linesAfter(out(), "");
            return std::all_of(lines.begin(), lines.end(), [&](const std::string &line) { return std::find(shown.begin(), shown.end(), line) != shown.end(); });
        })) << out()
            << err();
    }

    // The process ids in all *.pid files. Expects count of them.
    std::vector<pid_t> processes(std::size_t count) const {
        std::vector<pid_t> pids;
        for (const std::filesystem::directory_entry &entry : std::filesystem::directory_iterator(dir_.path())) {
            pid_t pid = 0;
            if (entry.path().extension() == ".pid" && std::ifstream(entry.path()) >> pid) {
                pids.push_back(pid);
            }
        }
        EXPECT_EQ(pids.size(), count);

        return pids;
    }

    static bool isRunning(pid_t pid) { return kill(pid, 0) == 0 || errno == EPERM; }

    // Expects that count processes wrote their id and that none of them is left.
    // notch doesn't wait for killed children of a Shell, so they get a moment.
    void expectNothingRuns(std::size_t count) const {
        for (const pid_t pid : processes(count)) {
            EXPECT_TRUE(eventually([&] { return !isRunning(pid); })) << pid;
        }
    }
};

TEST_F(ParallelEndToEndSignalTest, CtrlCStopsEverythingAndExits130AlsoWhenTheProcessesExitWithZero) {
    // The backend's Shell waits for a child, and both get the signal.
    const std::string child = "sh -c 'echo $$ > child.pid; echo ready; " + kIdle + "'";
    const std::string on_interrupt = "trap \"echo bye; exit 0\" INT; ";
    dir_.write("backend.sh", on_interrupt + "echo $$ > backend.pid; " + child + "; exit 5\n");
    writeProject(
            target("build", "echo built") + target("backend", "exec sh backend.sh", "depends_on = [\"build\"]\n") +
            target("frontend", on_interrupt + "echo $$ > frontend.pid; echo ready; " + kIdle) + dev("\"backend\", \"frontend\""));
    RunningNotch notch("exec " + kNotch + kRunDev, dir_.path());
    waitForLines({"built", "backend  | ready", "frontend | ready"});

    notch.send(SIGINT);

    EXPECT_EQ(notch.wait(), kExitInterrupted);
    EXPECT_EQ(linesAfter(out(), "backend  | "), (Lines{"ready", "bye"}));
    EXPECT_EQ(linesAfter(out(), "frontend | "), (Lines{"ready", "bye"}));
    EXPECT_EQ(notices(), Lines{"interrupted"});
    EXPECT_TRUE(err().ends_with("\nnotch: interrupted\n")) << err();
    expectNothingRuns(3);
}

TEST_F(ParallelEndToEndSignalTest, ASecondCtrlCKillsAtOnce) {
    writeProject(target("a", kStubborn) + target("b", "echo $$ > b.pid; echo ready; " + kIdle) + dev("\"a\", \"b\""));
    RunningNotch notch("exec " + kNotch + kRunDev, dir_.path());
    waitForLines({"a | ready", "b | ready"});
    notch.send(SIGINT);
    waitForLines({"a | asked"});

    notch.send(SIGINT);

    EXPECT_EQ(notch.wait(), kExitInterrupted);
    // Without a line that says it was killed after 5 seconds.
    EXPECT_EQ(notices(), Lines{"interrupted"});
    expectNothingRuns(2);
}

TEST_F(ParallelEndToEndSignalTest, CtrlCAfterAFailureKillsAtOnceAndExits1) {
    writeProject(
            target("a", kStubborn) +
            target("b", "echo $$ > b.pid; echo ready; while [ ! -f go.txt ]; do sleep 0.05; done; exit 3") + dev("\"a\", \"b\""));
    RunningNotch notch("exec " + kNotch + kRunDev, dir_.path());
    waitForLines({"a | ready", "b | ready"});
    dir_.write("go.txt", "");
    waitForLines({"a | asked"});

    notch.send(SIGINT);

    EXPECT_EQ(notch.wait(), kExitTargetFailed);
    EXPECT_EQ(notices(), (Lines{"target 'b' failed: step 1 exited with 3", "stopping 'a'"}));
    expectNothingRuns(2);
}

TEST_F(ParallelEndToEndSignalTest, WhatIgnoresCtrlCIsKilledAfter5Seconds) {
    writeProject(target("a", kStubborn) + target("b", "echo $$ > b.pid; echo ready; " + kIdle) + dev("\"a\", \"b\""));
    RunningNotch notch("exec " + kNotch + kRunDev, dir_.path());
    waitForLines({"a | ready", "b | ready"});
    const auto start = std::chrono::steady_clock::now();

    notch.send(SIGINT);

    EXPECT_EQ(notch.wait(), kExitInterrupted);
    EXPECT_GE(std::chrono::steady_clock::now() - start, 5s);
    EXPECT_EQ(notices(), (Lines{"killed 'a': still running after 5 seconds", "interrupted"}));
    expectNothingRuns(2);
}

TEST_F(ParallelEndToEndSignalTest, ARequestToEndStopsEverythingAndNotchEndsByItsSignal) {
    // The first Shell ends and leaves its child behind.
    writeProject(
            target("a", "sleep 60 & echo $! > child.pid; echo ready") + target("b", "echo $$ > b.pid; echo ready; " + kIdle) +
            dev("\"a\", \"b\""));

    for (const int signal : {SIGTERM, SIGHUP}) {
        RunningNotch notch("exec " + kNotch + kRunDev, dir_.path());
        waitForLines({"a | ready", "b | ready"});

        notch.send(signal);

        EXPECT_EQ(notch.wait(), -signal);
        EXPECT_EQ(notices(), Lines{});
        expectNothingRuns(2);

        // The next one waits for its own lines.
        std::filesystem::remove(dir_.path() / "out.txt");
    }
}

TEST_F(ParallelEndToEndSignalTest, UnderNohupSighupStopsNothing) {
    const std::string step = "echo ready; while [ ! -f go.txt ]; do sleep 0.05; done; echo still here; " + kIdle;
    writeProject(target("a", "echo $$ > a.pid; " + step) + target("b", "echo $$ > b.pid; " + step) + dev("\"a\", \"b\""));
    RunningNotch notch("exec nohup " + kNotch + kRunDev, dir_.path());
    waitForLines({"a | ready", "b | ready"});

    notch.send(SIGHUP);

    dir_.write("go.txt", "");
    waitForLines({"a | still here", "b | still here"});
    EXPECT_FALSE(notch.hasEnded());
    for (const pid_t pid : processes(2)) {
        EXPECT_TRUE(isRunning(pid));
    }

    notch.send(SIGINT);

    EXPECT_EQ(notch.wait(), kExitInterrupted);
    expectNothingRuns(2);
}

TEST_F(ParallelEndToEndSignalTest, NothingKeepsRunningWhenHeadClosesThePipe) {
    writeProject(
            target("busy", "echo $$ > busy.pid; while [ ! -s quiet.pid ]; do sleep 0.05; done; n=0; while [ $n -lt 1200 ]; do echo line; sleep 0.05; n=$((n+1)); done") +
            target("quiet", "echo $$ > quiet.pid; " + kIdle) + dev("\"busy\", \"quiet\""));

    runLine("{ " + kNotch + "run dev 2> err.txt; echo $? > code.txt; } | head -n 1 > out.txt");

    EXPECT_EQ(out(), "busy  | line\n");
    EXPECT_EQ(read("code.txt"), "1\n");
    EXPECT_EQ(notices(), Lines{});
    expectNothingRuns(2);
}
#endif

}  // namespace
}  // namespace notch
