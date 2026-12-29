// End-to-end tests of Parallel Targets and of runs with -j and --keep-going, through
// the notch binary on real folders. On Unix they also send signals to it, as a
// terminal or a supervisor does. The Steps use sh syntax, so nothing runs here when
// the Shell is cmd.exe.

#ifndef _WIN32
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/stat.h>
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

#ifdef __linux__
#include "affinity_test_support.h"
#endif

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

// The table of a Target with several Steps, given as a TOML array.
std::string targetWithSteps(const std::string &name, const std::string &steps, const std::string &more = "") {
    return "[targets." + name + "]\ncommand = [" + steps + "]\n" + more;
}

// The line of a table that gives a Target its Dependencies. entries is the list as TOML.
std::string needs(const std::string &entries) {
    return "depends_on = [" + entries + "]\n";
}

// The table of the Parallel Target dev. entries is the list as TOML.
std::string dev(const std::string &entries, const std::string &more = "") {
    return "[targets.dev]\nparallel = [" + entries + "]\n" + more;
}

// A Step that runs for a minute, unless it is stopped.
const std::string kIdle = "n=0; while [ $n -lt 1200 ]; do sleep 0.05; n=$((n+1)); done";

// A Step that ends once file exists, or fails when that takes too long.
std::string waitFor(const std::string &file) {
    return "n=0; while [ ! -f " + file + " ] && [ $n -lt 400 ]; do sleep 0.05; n=$((n+1)); done; [ -f " + file + " ]";
}

// A Step that ends once notch wrote a failure line, or fails when that takes too long.
// Doesn't match its own echo line, which starts with '>'.
const std::string kWaitForAFailure = "n=0; until grep -q '^notch: target ' err.txt; do [ $n -lt 400 ] || exit 9; sleep 0.05; n=$((n+1)); done";

// Lets a Target take part in counting how many run at once, in counts.txt. Give each
// one its own name. With a partner, it waits until that one runs too.
std::string counted(const std::string &name, const std::string &partner = "") {
    const std::string meet = partner.empty() ? "" : "touch in." + name + "; " + waitFor("in." + partner) + " || exit 9; ";
    return "touch run." + name + "; " + meet + "sleep 0.2; set -- run.*; echo $# >> counts.txt; rm run." + name;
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

    // The names of the Targets whose Steps were echoed, one for each Step, in order.
    std::vector<std::string> echoedNames() const {
        std::vector<std::string> names;
        for (const std::string &line : linesAfter(err(), "> ")) {
            names.push_back(line.substr(0, line.find(':')));
        }

        return names;
    }

    // The highest number in counts.txt, or 0 when there is none.
    int highestCount() const {
        std::istringstream counts(read("counts.txt"));
        int highest = 0;
        for (int count = 0; counts >> count;) {
            highest = std::max(highest, count);
        }

        return highest;
    }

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

// Order with Jobs

TEST_F(ParallelEndToEndTest, IndependentTargetsRunAtTheSameTimeWithJobs) {
    dir_.write("notch-workspace.toml", "[workspace]\nmembers = [\"app\", \"lib\"]\n");
    dir_.write("app/notch.toml", projectFile("app", target("test", "echo > ../app.txt; cd ..; " + waitFor("lib.txt")) +
                                                            target("other", "echo > ../lib.txt; cd ..; " + waitFor("app.txt")) +
                                                            target("all", "echo > ../all.txt", needs("\"test\", \"other\""))));
    dir_.write("lib/notch.toml", projectFile("lib", target("test", "echo > ../lib.txt; cd ..; " + waitFor("app.txt"))));

    for (const std::string args : {"run -j 2 all", "run -j 2 test other", "run -j 2 --all test"}) {
        const int code = runBinary(args, "app");

        EXPECT_EQ(code, kExitOk) << args << '\n'
                                 << err();
        EXPECT_EQ(notices(), Lines{}) << args;
        std::filesystem::remove(dir_.path() / "app.txt");
        std::filesystem::remove(dir_.path() / "lib.txt");
    }
    EXPECT_TRUE(exists("all.txt"));
}

TEST_F(ParallelEndToEndTest, NoMoreTargetsRunAtOnceThanThereAreJobs) {
    writeProject(target("a", counted("a", "b")) + target("b", counted("b", "a")) + target("c", counted("c", "d")) + target("d", counted("d", "c")));

    const int code = runBinary("run -j 2 a b c d");

    EXPECT_EQ(code, kExitOk) << err();
    EXPECT_EQ(highestCount(), 2);
    EXPECT_EQ(echoedNames(), (Lines{"a", "b", "c", "d"}));
}

TEST_F(ParallelEndToEndTest, WithOneJobTargetsRunOneByOneInRunOrder) {
    writeProject(target("a", counted("a")) + target("b", counted("b"), needs("\"c\"")) + target("c", counted("c")));

    const int code = runBinary("run -j 1 b a");

    EXPECT_EQ(code, kExitOk) << err();
    EXPECT_EQ(highestCount(), 1);
    EXPECT_EQ(echoedNames(), (Lines{"c", "b", "a"}));
}

TEST_F(ParallelEndToEndTest, ThereMayBeMoreJobsThanTargets) {
    writeProject(target("a", "touch a.txt") + target("b", "touch b.txt"));

    const int code = runBinary("run -j 8 a b");

    EXPECT_EQ(code, kExitOk) << err();
    EXPECT_TRUE(exists("a.txt"));
    EXPECT_TRUE(exists("b.txt"));
}

#ifdef __linux__
TEST_F(ParallelEndToEndTest, AutoGivesOneJobForEachProcessorThatNotchMayRunOn) {
    // notch inherits the affinity of the thread that starts it.
    ScopedAffinity affinity;
    if (!affinity.ok() || affinity.size() < 2) GTEST_SKIP() << "needs two processors";

    writeProject(
            target("a", counted("a", "b")) + target("b", counted("b", "a")) + target("c", counted("c", "d")) + target("d", counted("d", "c")) +
            target("e", counted("e")) + target("f", counted("f")));

    ASSERT_TRUE(affinity.limitTo(2));
    EXPECT_EQ(runBinary("run -j auto a b c d"), kExitOk) << err();
    EXPECT_EQ(highestCount(), 2);

    std::filesystem::remove(dir_.path() / "counts.txt");
    ASSERT_TRUE(affinity.limitTo(1));
    EXPECT_EQ(runBinary("run -j auto e f"), kExitOk) << err();
    EXPECT_EQ(highestCount(), 1);
}
#endif

TEST_F(ParallelEndToEndTest, AFreedJobGoesToTheFirstReadyTargetInRunOrder) {
    // When quick ends, after and last are both ready.
    writeProject(
            target("slow", waitFor("last.txt")) + target("quick", "echo") + target("after", "echo", needs("\"quick\"")) +
            target("last", "touch last.txt"));

    const int code = runBinary("run -j 2 slow after last");

    EXPECT_EQ(code, kExitOk) << err();
    EXPECT_EQ(echoedNames(), (Lines{"slow", "quick", "after", "last"}));
}

TEST_F(ParallelEndToEndTest, ATargetWaitsForItsDependenciesAlsoInAnotherProject) {
    dir_.write("notch-workspace.toml", "[workspace]\nmembers = [\"app\", \"core\"]\n");
    dir_.write("app/notch.toml", projectFile("app", target("generate", "sleep 0.2; touch generated.txt") +
                                                            target("build", "[ -f generated.txt ] && [ -f ../core/built.txt ]", needs("\"generate\", \"core/build\""))));
    dir_.write("core/notch.toml", projectFile("core", targetWithSteps("build", "\"sleep 0.3\", \"touch built.txt\"")));

    const int code = runBinary("run -j 8 --all build", "app");

    EXPECT_EQ(code, kExitOk) << err();
}

TEST_F(ParallelEndToEndTest, ADiamondRunsItsSidesTogetherAndItsBaseOnce) {
    writeProject(
            target("d", "sleep 0.1; echo d >> d.txt") +
            target("b", "[ -f d.txt ] || exit 1; touch b.txt; " + waitFor("c.txt") + " && touch b.done", needs("\"d\"")) +
            target("c", "[ -f d.txt ] || exit 1; touch c.txt; " + waitFor("b.txt") + " && touch c.done", needs("\"d\"")) +
            target("a", "[ -f b.done ] && [ -f c.done ]", needs("\"b\", \"c\"")));

    const int code = runBinary("run -j 2 a");

    EXPECT_EQ(code, kExitOk) << err();
    EXPECT_EQ(read("d.txt"), "d\n");
    EXPECT_EQ(echoedNames(), (Lines{"d", "b", "c", "a"}));
}

TEST_F(ParallelEndToEndTest, ATargetKeepsItsJobBetweenItsSteps) {
    writeProject(targetWithSteps("a", "\"echo one >> order.txt\", \"echo two >> order.txt\"") + target("b", "echo b >> order.txt"));

    const int code = runBinary("run -j 1 a b");

    EXPECT_EQ(code, kExitOk) << err();
    EXPECT_EQ(read("order.txt"), "one\ntwo\nb\n");
}

TEST_F(ParallelEndToEndTest, WithJobsTheTargetArgumentsGoToTheLastStepOfTheNamedTargetOnly) {
    writeProject(target("build", "echo build") + targetWithSteps("test", "\"echo first\", \"echo last\"", needs("\"build\"")));

    const int code = runBinary("run -j 2 test -- x");

    EXPECT_EQ(code, kExitOk) << err();
    EXPECT_EQ(out(), "build | build\ntest  | first\ntest  | last x\n");
}

// Parallel Targets with Jobs

TEST_F(ParallelEndToEndTest, AParallelTargetStartsAsAWholeWithOneJob) {
    writeProject(
            target("a", "touch a.txt; " + waitFor("b.txt") + " && " + waitFor("c.txt")) +
            target("b", "touch b.txt; " + waitFor("a.txt") + " && " + waitFor("c.txt")) +
            target("c", "touch c.txt; " + waitFor("a.txt") + " && " + waitFor("b.txt")) + dev("\"a\", \"b\", \"c\""));

    const int code = runBinary("run -j 1 dev");

    EXPECT_EQ(code, kExitOk) << err();
}

TEST_F(ParallelEndToEndTest, WithTwoJobsAParallelTargetRunsNextToOneOtherAndAThirdWaits) {
    // The list only ends after the third started, so that one needs the Job of other.
    writeProject(
            target("a", "touch a.txt; " + waitFor("other.txt") + " && " + waitFor("third.txt")) +
            target("b", "touch b.txt; " + waitFor("other.txt") + " && " + waitFor("third.txt")) + dev("\"a\", \"b\"") +
            target("other", "touch other.txt; " + waitFor("a.txt") + " && " + waitFor("b.txt") + " && sleep 0.2 && touch other.done") +
            target("third", "touch third.txt; [ -f other.done ]"));

    const int code = runBinary("run -j 2 dev other third");

    EXPECT_EQ(code, kExitOk) << err();
}

TEST_F(ParallelEndToEndTest, WithJobsAParallelTargetWaitsForTheDependenciesOfAllItStarts) {
    writeProject(
            target("own", "sleep 0.1; touch own.txt") + target("build", "sleep 0.3; touch built.txt") +
            target("a", "[ -f own.txt ] && [ -f built.txt ]") + target("b", "[ -f own.txt ] && [ -f built.txt ]", needs("\"build\"")) +
            dev("\"a\", \"b\"", needs("\"own\"")));

    const int code = runBinary("run -j 8 dev");

    EXPECT_EQ(code, kExitOk) << err();
}

TEST_F(ParallelEndToEndTest, WhatDependsOnAListedTargetStartsWhileTheOthersRunAndWhatDependsOnTheListAfterAll) {
    writeProject(
            target("a", "touch a.done") + target("b", waitFor("after_a.txt") + " && sleep 0.2 && touch b.done") + dev("\"a\", \"b\"") +
            target("after_dev", "[ -f a.done ] && [ -f b.done ]", needs("\"dev\"")) +
            target("after_a", "[ -f a.done ] && touch after_a.txt", needs("\"a\"")));

    const int code = runBinary("run -j 2 after_dev after_a");

    EXPECT_EQ(code, kExitOk) << err();
}

TEST_F(ParallelEndToEndTest, AListedTargetThatIsNamedFirstRunsOnceAndWhatDependsOnTheListWaitsForIt) {
    writeProject(
            target("a", waitFor("b.txt") + " && sleep 0.2 && echo ran >> a.txt") + target("b", "touch b.txt") + dev("\"a\", \"b\"") +
            target("after", "[ -f a.txt ]", needs("\"dev\"")));

    const int code = runBinary("run -j 4 a after");

    EXPECT_EQ(code, kExitOk) << err();
    EXPECT_EQ(read("a.txt"), "ran\n");
    EXPECT_EQ(echoedNames(), (Lines{"a", "b", "after"}));
}

TEST_F(ParallelEndToEndTest, WithJobsAParallelTargetWithNothingLeftToRunTakesNoJob) {
    writeProject(target("a", "echo ran >> a.txt") + dev("\"a\"") + target("after", "touch after.txt", needs("\"dev\"")));

    EXPECT_EQ(runBinary("run -j 1 a dev after"), kExitOk) << err();

    EXPECT_EQ(read("a.txt"), "ran\n");
    EXPECT_TRUE(exists("after.txt"));
}

// Output and input with Jobs

TEST_F(ParallelEndToEndTest, WithJobsEveryNameIsPaddedToTheLongestInTheRunOrder) {
    writeProject(
            target("a", "echo out; echo err >&2") + target("longest", "echo page") + target("mid", "echo mid", needs("\"dev\"")) +
            dev("\"longest\""));

    const int code = runBinary("run -j 1 a mid");

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(out(), "a       | out\nlongest | page\nmid     | mid\n");
    EXPECT_EQ(err(), "> a: echo out; echo err >&2\na       | err\n> longest: echo page\n> mid: echo mid\n");

    EXPECT_EQ(runBinary("run -j 1 a"), kExitOk);
    EXPECT_EQ(out(), "a | out\n");
}

TEST_F(ParallelEndToEndTest, WithJobsARunThatUsesTheWorkspaceQualifiesEveryName) {
    dir_.write("notch-workspace.toml", "[workspace]\nmembers = [\"app\", \"core\"]\n");
    dir_.write("app/notch.toml", projectFile("app", target("lint", "echo app") + target("test", "echo test; exit 3", needs("\"lint\", \"core/lint\""))));
    dir_.write("core/notch.toml", projectFile("core", target("lint", "echo core")));

    const int code = runBinary("run -j 1 test", "app");

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(out(), "app/lint  | app\ncore/lint | core\napp/test  | test\n");
    EXPECT_EQ(echoedNames(), (Lines{"app/lint", "core/lint", "app/test"}));
    EXPECT_EQ(notices(), Lines{"target 'app/test' failed: step 1 exited with 3"});
}

TEST_F(ParallelEndToEndTest, WithJobsAStepGetsNeitherInputNorItsEnd) {
    writeProject(
            target("reader", "touch reading.txt; read -r line; echo returned") +
            target("other", waitFor("reading.txt") + "; sleep 0.3; exit 1"));

    const int code = runLine("echo hi | " + kNotch + "run -j 2 reader other > out.txt 2> err.txt");

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(out(), "");
}

// Failure with Jobs

TEST_F(ParallelEndToEndTest, WithJobsAFailureStopsTheRunningTargetAndStartsNoOther) {
    writeProject(
            target("bad", waitFor("ready.txt") + "; exit 3") + target("running", "echo > ready.txt; " + kIdle) +
            target("third", "touch third.txt"));

    const int code = runBinary("run -j 2 bad running third");

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_FALSE(exists("third.txt"));
    Lines expected = {"target 'bad' failed: step 1 exited with 3", "stopping 'running'"};
#ifdef _WIN32
    // As in AFailureStopsTheOthersAndExits1.
    if (notices().size() > expected.size()) {
        expected.push_back("killed 'running': still running after 5 seconds");
    }
#endif
    EXPECT_EQ(notices(), expected);
}

// Names a test after its options, such as "WithJobs4".
std::string nameOfOptions(const ::testing::TestParamInfo<const char *> &tested) {
    const std::string options = tested.param;
    return options.empty() ? "WithoutJobs" : "WithJobs" + options.substr(options.find(' ') + 1);
}

// Going on after a failure, with and without Jobs. The parameter is the options.
class KeepGoingEndToEndTest : public ParallelEndToEndTest, public ::testing::WithParamInterface<const char *> {
protected:
    // Runs notch with the options and names.
    int runKeepGoing(const std::string &names, const std::filesystem::path &folder = {}) const {
        return runBinary("run --keep-going " + std::string(GetParam()) + " " + names, folder);
    }
};

INSTANTIATE_TEST_SUITE_P(Jobs, KeepGoingEndToEndTest, ::testing::Values("", "-j 1", "-j 4"), nameOfOptions);

TEST_P(KeepGoingEndToEndTest, OnlyWhatDependsOnTheFailureIsSkipped) {
    writeProject(
            target("a", "exit 3") + target("b", "touch never.txt", needs("\"a\"")) + target("c", "touch never.txt", needs("\"b\"")) +
            target("d", "touch d.txt"));

    const int code = runKeepGoing("c d");

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(notices(), (Lines{"target 'a' failed: step 1 exited with 3", "failed: 'a'", "skipped: 'b', 'c'"}));
    EXPECT_FALSE(exists("never.txt"));
    EXPECT_TRUE(exists("d.txt"));
}

TEST_P(KeepGoingEndToEndTest, TwoFailuresGiveTwoLinesAndOneSummaryWithoutSkippedTargets) {
    writeProject(target("a", "exit 3") + target("b", kWaitForAFailure + "; exit 4") + target("c", "touch c.txt"));

    const int code = runKeepGoing("a b c");

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(notices(), (Lines{"target 'a' failed: step 1 exited with 3", "target 'b' failed: step 1 exited with 4", "failed: 'a', 'b'"}));
    EXPECT_TRUE(err().ends_with("\nnotch: failed: 'a', 'b'\n")) << err();
    EXPECT_TRUE(exists("c.txt"));
}

TEST_P(KeepGoingEndToEndTest, WithoutAFailureThereIsNoSummary) {
    writeProject(target("a", "touch a.txt") + target("b", "touch b.txt", needs("\"a\"")));

    const int code = runKeepGoing("b");

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(notices(), Lines{});
    EXPECT_TRUE(exists("b.txt"));
}

TEST_P(KeepGoingEndToEndTest, AMissingCwdIsAFailure) {
    writeProject(target("a", "echo", "cwd = \"missing\"\n") + target("b", "touch b.txt"));

    const int code = runKeepGoing("a b");

    EXPECT_EQ(code, kExitTargetFailed);
    ASSERT_EQ(notices().size(), 2U) << err();
    EXPECT_TRUE(notices().front().starts_with("target 'a' failed: cannot run step 1: ")) << err();
    EXPECT_EQ(notices().back(), "failed: 'a'");
    EXPECT_TRUE(exists("b.txt"));
}

TEST_P(KeepGoingEndToEndTest, AfterAFailedStepTheNextStepsOfThatTargetDoNotRun) {
    writeProject(targetWithSteps("a", "\"exit 3\", \"touch never.txt\"") + target("b", "touch b.txt"));

    const int code = runKeepGoing("a b");

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(notices(), (Lines{"target 'a' failed: step 1 exited with 3", "failed: 'a'"}));
    EXPECT_FALSE(exists("never.txt"));
    EXPECT_TRUE(exists("b.txt"));
}

TEST_P(KeepGoingEndToEndTest, TheOthersInAListEndNormallyAndOnlyTheListedTargetIsNamed) {
    writeProject(
            target("a", waitFor("b.started") + "; exit 3") + target("b", "touch b.started; " + kWaitForAFailure + "; touch b.txt") +
            dev("\"a\", \"b\"") + target("after_dev", "touch never.txt", needs("\"dev\"")) +
            target("after_b", "touch after_b.txt", needs("\"b\"")) + target("other", "touch other.txt"));

    const int code = runKeepGoing("after_dev after_b other");

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(notices(), (Lines{"target 'a' failed: step 1 exited with 3", "failed: 'a'", "skipped: 'after_dev'"}));
    EXPECT_FALSE(exists("never.txt"));
    EXPECT_TRUE(exists("b.txt"));
    EXPECT_TRUE(exists("after_b.txt"));
    EXPECT_TRUE(exists("other.txt"));
}

TEST_P(KeepGoingEndToEndTest, AFailedDependencyOfOneListedTargetSkipsTheWholeList) {
    writeProject(
            target("build", "exit 3") + target("a", "touch never.txt") + target("b", "touch never.txt", needs("\"build\"")) +
            dev("\"a\", \"b\""));

    const int code = runKeepGoing("dev");

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(notices(), (Lines{"target 'build' failed: step 1 exited with 3", "failed: 'build'", "skipped: 'dev'"}));
    EXPECT_FALSE(exists("never.txt"));
}

TEST_P(KeepGoingEndToEndTest, SkippingGoesOnThroughAParallelTargetWithNothingLeftToRun) {
    writeProject(
            target("a", "touch a.txt") + target("build", "exit 3") + dev("\"a\"", needs("\"build\"")) +
            target("after", "touch never.txt", needs("\"dev\"")) + target("last", "touch never.txt", needs("\"after\"")));

    const int code = runKeepGoing("a last");

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(notices(), (Lines{"target 'build' failed: step 1 exited with 3", "failed: 'build'", "skipped: 'dev', 'after', 'last'"}));
    EXPECT_TRUE(exists("a.txt"));
    EXPECT_FALSE(exists("never.txt"));
}

TEST_P(KeepGoingEndToEndTest, TheSummaryNamesTargetsOfAllProjectsInRunOrder) {
    dir_.write("notch-workspace.toml", "[workspace]\nmembers = [\"core\", \"web\", \"app\"]\n");
    dir_.write("core/notch.toml", projectFile("core", target("build", "exit 2") + target("test", "touch ../never.txt", needs("\"build\""))));
    dir_.write("web/notch.toml", projectFile("web", target("test", "touch ../web.txt")));
    dir_.write("app/notch.toml", projectFile("app", target("test", "touch ../never.txt", needs("\"core/build\""))));

    const int code = runKeepGoing("--all test", "app");

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(notices(), (Lines{"target 'core/build' failed: step 1 exited with 2", "failed: 'core/build'", "skipped: 'core/test', 'app/test'"}));
    EXPECT_TRUE(exists("web.txt"));
    EXPECT_FALSE(exists("never.txt"));
}

TEST_F(ParallelEndToEndTest, KeepGoingWithoutJobsRunsOneTargetAtATimeWithoutPrefixesAndWithNotchsStdin) {
    writeProject(target("a", counted("a") + "; cat; exit 3") + target("b", counted("b") + "; echo b"));

    const int code = runLine("echo hi | " + kNotch + "run --keep-going a b > out.txt 2> err.txt");

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(out(), "hi\nb\n");
    EXPECT_EQ(highestCount(), 1);
    EXPECT_EQ(notices(), (Lines{"target 'a' failed: step 1 exited with 3", "failed: 'a'"}));
}

#ifndef _WIN32
// Signals and what they leave behind, on Unix

// Runs for a minute, and says so when it is asked to stop.
const std::string kStubborn = "trap \"echo asked\" INT TERM; echo $$ > stubborn.pid; echo ready; " + kIdle;

// Goes before what a Step does, so that Ctrl-C always ends it, by its signal. Without
// a trap, a Shell goes on when the program it waits for just ended by itself.
const std::string kEndOnInterrupt = "trap \"trap - INT; kill -INT $$\" INT; ";

// Keeps this process, and what it starts, from leaving core dumps behind.
void forbidCoreDumps() {
    rlimit limit{};
    getrlimit(RLIMIT_CORE, &limit);
#ifdef __linux__
    // A handler such as systemd-coredump also gets dumps above a limit of 0. For 1, Linux
    // makes none.
    limit.rlim_cur = std::min<rlim_t>(1, limit.rlim_max);
#else
    limit.rlim_cur = 0;
#endif
    setrlimit(RLIMIT_CORE, &limit);
}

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
    // Which process group notch is in.
    enum class Group {
        kOfTheTests,
        kOwn,  // with the Steps that don't get one of their own, as in a terminal
    };

    RunningNotch(const std::string &line, const std::filesystem::path &folder, Group group = Group::kOfTheTests)
        : group_(group) {
        const std::string folder_name = folder.string();
        pid_ = fork();
        if (pid_ == 0) {
            if (group == Group::kOwn && setpgid(0, 0) != 0) {
                _exit(127);
            }
            forbidCoreDumps();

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

        const pid_t receiver = group_ == Group::kOwn ? -pid_ : pid_;
        kill(receiver, SIGTERM);
        if (!eventually([this] { return hasEnded(); })) {
            kill(receiver, SIGKILL);
            waitpid(pid_, nullptr, 0);
        }
    }

    void send(int signal) const {
        ASSERT_GT(pid_, 0);
        ASSERT_EQ(kill(pid_, signal), 0);
    }

    // Sends signal as a key press in a terminal does: to notch and to what is in its
    // group, which must be its own. Something in it must have shown that it runs.
    void sendToGroup(int signal) const {
        ASSERT_GT(pid_, 0);
        ASSERT_EQ(group_, Group::kOwn);
        ASSERT_EQ(kill(-pid_, signal), 0);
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
    Group group_;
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

    void waitForFile(const std::string &name) const {
        ASSERT_TRUE(eventually([&] { return exists(name); })) << name << '\n'
                                                              << err();
    }

    // Waits until something was written to the file, which may exist before that.
    void waitForText(const std::string &name) const {
        ASSERT_TRUE(eventually([&] { return !read(name).empty(); })) << name << '\n'
                                                                     << err();
    }

    // The line of sh that becomes notch with args.
    static std::string lineFor(const std::string &args) { return "exec " + kNotch + args + " > out.txt 2> err.txt < /dev/null"; }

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
    writeProject(target("a", kStubborn) + target("b", kEndOnInterrupt + "echo $$ > b.pid; echo ready; " + kIdle) + dev("\"a\", \"b\""));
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

TEST_F(ParallelEndToEndSignalTest, WithJobsCtrlCStopsEveryRunningTargetAndStartsNoOther) {
    const std::string step = "trap \"exit 0\" INT; ";
    writeProject(
            target("a", step + "echo $$ > a.pid; echo ready; " + kIdle) + target("b", step + "echo $$ > b.pid; echo ready; " + kIdle) +
            target("c", "touch c.txt"));
    RunningNotch notch(lineFor("run -j 2 a b c"), dir_.path());
    waitForLines({"a | ready", "b | ready"});

    notch.send(SIGINT);

    EXPECT_EQ(notch.wait(), kExitInterrupted);
    EXPECT_EQ(notices(), Lines{"interrupted"});
    EXPECT_FALSE(exists("c.txt"));
    expectNothingRuns(2);
}

TEST_F(ParallelEndToEndSignalTest, WithJobsASecondCtrlCKillsAtOnce) {
    writeProject(target("a", kStubborn) + target("b", "echo $$ > b.pid; echo ready; " + kIdle));
    RunningNotch notch(lineFor("run -j 2 a b"), dir_.path());
    waitForLines({"a | ready", "b | ready"});
    notch.send(SIGINT);
    waitForLines({"a | asked"});

    notch.send(SIGINT);

    EXPECT_EQ(notch.wait(), kExitInterrupted);
    EXPECT_EQ(notices(), Lines{"interrupted"});
    expectNothingRuns(2);
}

TEST_F(ParallelEndToEndSignalTest, WithJobsWhatIgnoresCtrlCIsKilledAfter5Seconds) {
    writeProject(target("a", kStubborn) + target("b", kEndOnInterrupt + "echo $$ > b.pid; echo ready; " + kIdle));
    RunningNotch notch(lineFor("run -j 2 a b"), dir_.path());
    waitForLines({"a | ready", "b | ready"});
    const auto start = std::chrono::steady_clock::now();

    notch.send(SIGINT);

    EXPECT_EQ(notch.wait(), kExitInterrupted);
    EXPECT_GE(std::chrono::steady_clock::now() - start, 5s);
    EXPECT_EQ(notices(), (Lines{"killed 'a': still running after 5 seconds", "interrupted"}));
    expectNothingRuns(2);
}

TEST_F(ParallelEndToEndSignalTest, WithJobsSigtermStopsEverythingAndEndsNotch) {
    // The first Target ends and leaves its child behind.
    writeProject(
            target("a", "sleep 60 & echo $! > child.pid; echo ready") + target("b", "echo $$ > b.pid; echo ready; " + kIdle, needs("\"a\"")) +
            target("c", "echo $$ > c.pid; echo ready; " + kIdle) + target("d", "touch d.txt"));
    RunningNotch notch(lineFor("run -j 2 b c d"), dir_.path());
    waitForLines({"a | ready", "b | ready", "c | ready"});

    notch.send(SIGTERM);

    EXPECT_EQ(notch.wait(), -SIGTERM);
    EXPECT_EQ(notices(), Lines{});
    EXPECT_FALSE(exists("d.txt"));
    expectNothingRuns(3);
}

TEST_F(ParallelEndToEndSignalTest, WithJobsWhatAStepLeftBehindRunsUntilTheRunEnds) {
    writeProject(target("server", "sleep 60 & echo $! > server.pid") + target("client", "kill -0 $(cat server.pid)", needs("\"server\"")));

    const int code = runBinary("run -j 1 client");

    EXPECT_EQ(code, kExitOk) << err();
    expectNothingRuns(1);
}

TEST_F(ParallelEndToEndSignalTest, WithJobsNothingKeepsRunningWhenHeadClosesThePipe) {
    writeProject(
            target("bad", "exit 3") +
            target("busy", waitFor("quiet.pid") + "; echo $$ > busy.pid; n=0; while [ $n -lt 1200 ]; do echo line; sleep 0.05; n=$((n+1)); done") +
            target("quiet", "echo $$ > quiet.pid; " + kIdle) + target("last", "touch last.txt"));

    struct Case {
        std::string args;
        Lines notices;
    };
    const std::vector<Case> cases = {
            {"run -j 2 busy quiet last", {}},
            {"run -j 2 --keep-going bad busy quiet last", {"target 'bad' failed: step 1 exited with 3"}},
    };
    for (const Case &tested : cases) {
        runLine("{ " + kNotch + tested.args + " 2> err.txt; echo $? > code.txt; } | head -n 1 > out.txt");

        EXPECT_EQ(out(), "busy  | line\n") << tested.args;
        EXPECT_EQ(read("code.txt"), "1\n") << tested.args;
        EXPECT_EQ(notices(), tested.notices) << tested.args;
        EXPECT_FALSE(exists("last.txt")) << tested.args;
        expectNothingRuns(2);
        std::filesystem::remove(dir_.path() / "quiet.pid");
        std::filesystem::remove(dir_.path() / "busy.pid");
    }
}

TEST_F(ParallelEndToEndSignalTest, KeepGoingWithoutJobsEndsWhenHeadClosesThePipeOfAList) {
    writeProject(
            target("bad", "exit 3") +
            target("busy", waitFor("quiet.pid") + "; echo $$ > busy.pid; n=0; while [ $n -lt 1200 ]; do echo line; sleep 0.05; n=$((n+1)); done") +
            target("quiet", "echo $$ > quiet.pid; " + kIdle) + dev("\"busy\", \"quiet\"") + target("last", "touch last.txt"));

    runLine("{ " + kNotch + "run --keep-going bad dev last 2> err.txt; echo $? > code.txt; } | head -n 1 > out.txt");

    EXPECT_EQ(out(), "busy  | line\n");
    EXPECT_EQ(read("code.txt"), "1\n");
    EXPECT_EQ(notices(), Lines{"target 'bad' failed: step 1 exited with 3"});
    EXPECT_FALSE(exists("last.txt"));
    expectNothingRuns(2);
}

// Without Jobs, a Step only gets the Ctrl-C that goes to the whole group.
TEST_F(ParallelEndToEndSignalTest, KeepGoingWithoutJobsEndsAtACtrlCThatTheStepCatches) {
    for (const std::string code : {"0", "1"}) {
        writeProject(
                target("bad", "exit 3") + target("catches", "trap \"exit " + code + "\" INT; touch ready.txt; " + kIdle) +
                target("last", "touch last.txt"));
        RunningNotch notch(lineFor("run --keep-going bad catches last"), dir_.path(), RunningNotch::Group::kOwn);
        waitForFile("ready.txt");

        notch.sendToGroup(SIGINT);

        EXPECT_EQ(notch.wait(), kExitInterrupted) << code;
        EXPECT_EQ(notices(), (Lines{"target 'bad' failed: step 1 exited with 3", "interrupted"})) << code;
        EXPECT_FALSE(exists("last.txt")) << code;
        std::filesystem::remove(dir_.path() / "ready.txt");
    }
}

TEST_F(ParallelEndToEndSignalTest, WithoutKeepGoingOnlyTheExitCodeOfAStepThatCatchesCtrlCCounts) {
    struct Case {
        std::string step_code;
        int exit_code;
        Lines notices;
    };
    const std::vector<Case> cases = {
            {"0", kExitOk, {}},
            {"1", kExitTargetFailed, {"target 'catches' failed: step 1 exited with 1"}},
    };
    for (const Case &tested : cases) {
        writeProject(target("catches", "trap \"exit " + tested.step_code + "\" INT; touch ready.txt; " + kIdle) + target("last", "touch last.txt"));
        RunningNotch notch(lineFor("run catches last"), dir_.path(), RunningNotch::Group::kOwn);
        waitForFile("ready.txt");

        notch.sendToGroup(SIGINT);

        EXPECT_EQ(notch.wait(), tested.exit_code);
        EXPECT_EQ(notices(), tested.notices);
        EXPECT_EQ(exists("last.txt"), tested.exit_code == kExitOk);
        std::filesystem::remove(dir_.path() / "ready.txt");
        std::filesystem::remove(dir_.path() / "last.txt");
    }
}

// The first Target of the runs below that get a SIGQUIT. A Shell only takes that with a
// trap here: without one, bash ignores it and dash ends by it.
struct QuitCase {
    std::string name;
    std::string step;   // writes to ready.txt once it can take the signal
    Lines notices;      // without --keep-going
    int exit_code;      // without --keep-going
    bool step_goes_on;  // it makes survived.txt after the signal
};

// Becomes a program that isn't a Shell, writes ready.txt itself and then waits for ever,
// so only the signal can end it. A trap that runs kill can't stand in for it: with the sh
// of macOS, a program that a trap for the signal starts doesn't end by that signal.
const std::string kEndByQuit = "mkfifo never; echo ready > text.txt; exec cat text.txt never > ready.txt";

const std::vector<QuitCase> kQuitCases = {
        {"ended by the signal", kEndByQuit, {"target 'a' failed: step 1 was killed by signal 3"}, kExitTargetFailed, false},
        {"goes on", "asked=; trap \"asked=1\" QUIT; echo ready > ready.txt; while [ -z \"$asked\" ]; do sleep 0.05; done; touch survived.txt", {}, kExitOk, true},
        {"exits with 0", "trap \"exit 0\" QUIT; echo ready > ready.txt; " + kIdle, {}, kExitOk, false},
        {"exits with 1", "trap \"exit 1\" QUIT; echo ready > ready.txt; " + kIdle, {"target 'a' failed: step 1 exited with 1"}, kExitTargetFailed, false},
};

TEST_F(ParallelEndToEndSignalTest, KeepGoingWithoutJobsEndsBySigquitHoweverTheStepEnds) {
    for (const QuitCase &tested : kQuitCases) {
        const std::string rest = "\ncommand = ['''" + tested.step + "''', \"touch second.txt\"]\n";
        writeProject("[targets.a]" + rest + target("b", "touch b.txt"));
        RunningNotch notch(lineFor("run --keep-going a b"), dir_.path(), RunningNotch::Group::kOwn);
        waitForText("ready.txt");

        notch.sendToGroup(SIGQUIT);

        EXPECT_EQ(notch.wait(), -SIGQUIT) << tested.name;
        EXPECT_EQ(notices(), Lines{}) << tested.name;
        EXPECT_EQ(exists("survived.txt"), tested.step_goes_on) << tested.name;
        EXPECT_FALSE(exists("second.txt")) << tested.name;
        EXPECT_FALSE(exists("b.txt")) << tested.name;
        std::filesystem::remove(dir_.path() / "ready.txt");
        std::filesystem::remove(dir_.path() / "survived.txt");
    }
}

TEST_F(ParallelEndToEndSignalTest, WithoutKeepGoingNotchSurvivesASigquitAndOnlyTheStepCounts) {
    for (const QuitCase &tested : kQuitCases) {
        writeProject(target("a", tested.step) + target("b", "touch b.txt"));
        RunningNotch notch(lineFor("run a b"), dir_.path(), RunningNotch::Group::kOwn);
        waitForText("ready.txt");

        notch.sendToGroup(SIGQUIT);

        EXPECT_EQ(notch.wait(), tested.exit_code) << tested.name;
        EXPECT_EQ(notices(), tested.notices) << tested.name;
        EXPECT_EQ(exists("b.txt"), tested.exit_code == kExitOk) << tested.name;
        std::filesystem::remove(dir_.path() / "ready.txt");
        std::filesystem::remove(dir_.path() / "b.txt");
    }
}

TEST_F(ParallelEndToEndSignalTest, KeepGoingWithoutJobsEndsBySigquitAlsoAfterACtrlC) {
    // The Step gets the Ctrl-C first, and only then waits for the SIGQUIT.
    writeProject(
            target("a", "trap \"touch asked.txt\" INT; trap \"exit 0\" QUIT; touch ready.txt; " + kIdle) + target("b", "touch b.txt"));
    RunningNotch notch(lineFor("run --keep-going a b"), dir_.path(), RunningNotch::Group::kOwn);
    waitForFile("ready.txt");
    notch.sendToGroup(SIGINT);
    waitForFile("asked.txt");

    notch.sendToGroup(SIGQUIT);

    EXPECT_EQ(notch.wait(), -SIGQUIT);
    EXPECT_EQ(notices(), Lines{});
    EXPECT_FALSE(exists("b.txt"));
}

TEST_F(ParallelEndToEndSignalTest, KeepGoingWithoutJobsEndsBySigterm) {
    writeProject(target("a", "echo $$ > a.pid; touch ready.txt; " + kIdle) + target("b", "touch b.txt"));
    RunningNotch notch(lineFor("run --keep-going a b"), dir_.path(), RunningNotch::Group::kOwn);
    waitForFile("ready.txt");

    notch.sendToGroup(SIGTERM);

    EXPECT_EQ(notch.wait(), -SIGTERM);
    EXPECT_EQ(notices(), Lines{});
    EXPECT_FALSE(exists("b.txt"));
    expectNothingRuns(1);
}

// Ctrl-C in runs that go on after a failure, with and without Jobs. The parameter is
// the options.
class KeepGoingEndToEndSignalTest : public ParallelEndToEndSignalTest, public ::testing::WithParamInterface<const char *> {
protected:
    // A Step that ends, and leaves a process behind that makes asked.txt when it is asked
    // to stop, and then goes on.
    inline static const std::string kLeaveStubborn =
            "{ exec 2>/dev/null; trap \"touch asked.txt\" TERM; touch left.txt; " + kIdle + "; } & echo $! > left.pid; " + waitFor("left.txt");

    // Runs names with the options, and presses Ctrl-C while what kLeaveStubborn left
    // behind is stopped. Returns the exit code.
    int interruptWhileStopping(const std::string &names, const std::string &keep_going = "--keep-going") {
        RunningNotch notch(lineFor("run " + keep_going + " " + GetParam() + " " + names), dir_.path());
        waitForFile("asked.txt");
        notch.send(SIGINT);

        const int code = notch.wait();
        expectNothingRuns(1);

        return code;
    }
};

INSTANTIATE_TEST_SUITE_P(Jobs, KeepGoingEndToEndSignalTest, ::testing::Values("", "-j 1"), nameOfOptions);

TEST_P(KeepGoingEndToEndSignalTest, CtrlCAfterAFailureEndsTheRunWithoutASummary) {
    writeProject(
            target("bad", "exit 3") + target("running", kEndOnInterrupt + "echo $$ > running.pid; touch ready.txt; " + kIdle) + target("last", "touch last.txt"));
    RunningNotch notch(lineFor("run --keep-going " + std::string(GetParam()) + " bad running last"), dir_.path(), RunningNotch::Group::kOwn);
    waitForFile("ready.txt");

    notch.sendToGroup(SIGINT);

    EXPECT_EQ(notch.wait(), kExitInterrupted);
    EXPECT_EQ(notices(), (Lines{"target 'bad' failed: step 1 exited with 3", "interrupted"}));
    EXPECT_FALSE(exists("last.txt"));
    expectNothingRuns(1);
}

TEST_P(KeepGoingEndToEndSignalTest, CtrlCWhileAListRunsEndsTheRunWithoutASummary) {
    writeProject(
            target("bad", "exit 3") + target("running", kEndOnInterrupt + kWaitForAFailure + "; echo $$ > running.pid; touch ready.txt; " + kIdle) +
            dev("\"bad\", \"running\"") + target("last", "touch last.txt"));
    RunningNotch notch(lineFor("run --keep-going " + std::string(GetParam()) + " dev last"), dir_.path());
    waitForFile("ready.txt");

    notch.send(SIGINT);

    EXPECT_EQ(notch.wait(), kExitInterrupted);
    EXPECT_EQ(notices(), (Lines{"target 'bad' failed: step 1 exited with 3", "interrupted"}));
    EXPECT_FALSE(exists("last.txt"));
    expectNothingRuns(1);
}

TEST_P(KeepGoingEndToEndSignalTest, CtrlCWhileStoppingAfterSuccessIsAnInterrupt) {
    writeProject(target("a", kLeaveStubborn) + dev("\"a\""));

    EXPECT_EQ(interruptWhileStopping("dev"), kExitInterrupted);

    EXPECT_EQ(notices(), Lines{"interrupted"});
}

TEST_P(KeepGoingEndToEndSignalTest, WithoutKeepGoingCtrlCWhileStoppingAfterSuccessIsAnInterruptToo) {
    writeProject(target("a", kLeaveStubborn) + dev("\"a\""));

    EXPECT_EQ(interruptWhileStopping("dev", ""), kExitInterrupted);

    EXPECT_EQ(notices(), Lines{"interrupted"});
}

TEST_P(KeepGoingEndToEndSignalTest, CtrlCWhileStoppingAfterAFailureInTheListStaysAFailure) {
    // Nothing is left to run: after is skipped, and again has nothing left to start.
    writeProject(
            target("a", kLeaveStubborn) + target("bad", "exit 3") + dev("\"a\", \"bad\"") + target("after", "touch after.txt", needs("\"dev\"")) +
            "[targets.again]\nparallel = [\"a\"]\n");

    EXPECT_EQ(interruptWhileStopping("dev after again"), kExitTargetFailed);

    EXPECT_EQ(notices(), Lines{"target 'bad' failed: step 1 exited with 3"});
    EXPECT_FALSE(exists("after.txt"));
}

TEST_P(KeepGoingEndToEndSignalTest, CtrlCWhileStoppingAfterAnEarlierFailureStaysAFailure) {
    writeProject(target("bad", "exit 3") + target("a", kLeaveStubborn) + dev("\"a\""));

    EXPECT_EQ(interruptWhileStopping("bad dev"), kExitTargetFailed);

    EXPECT_EQ(notices(), Lines{"target 'bad' failed: step 1 exited with 3"});
}

TEST_F(ParallelEndToEndSignalTest, KeepGoingWithoutJobsIsInterruptedByCtrlCBetweenAListAndALaterTarget) {
    const std::string leave = "{ exec 2>/dev/null; trap \"touch asked.txt\" TERM; touch left.txt; " + kIdle + "; } & echo $! > left.pid; " + waitFor("left.txt");
    writeProject(target("a", leave) + target("bad", "exit 3") + dev("\"a\", \"bad\"") + target("last", "touch last.txt"));
    RunningNotch notch(lineFor("run --keep-going dev last"), dir_.path());
    waitForFile("asked.txt");

    notch.send(SIGINT);

    EXPECT_EQ(notch.wait(), kExitInterrupted);
    EXPECT_EQ(notices(), (Lines{"target 'bad' failed: step 1 exited with 3", "interrupted"}));
    EXPECT_FALSE(exists("last.txt"));
    expectNothingRuns(1);
}

TEST_P(KeepGoingEndToEndSignalTest, OutputThatCannotBeWrittenAfterCtrlCWhileStoppingIsAFailure) {
    // The text without a newline is only written once everything has ended.
    writeProject(
            target("a", "{ trap \"printf lost; touch asked.txt\" TERM; touch left.txt; " + kIdle + "; } 2>/dev/null & echo $! > left.pid; " + waitFor("left.txt")) +
            dev("\"a\""));
    const std::string pipe = file("pipe");
    ASSERT_EQ(mkfifo(pipe.c_str(), 0600), 0);
    const int reader = open(pipe.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    ASSERT_GE(reader, 0);
    RunningNotch notch("exec " + kNotch + "run --keep-going " + GetParam() + " dev > pipe 2> err.txt < /dev/null", dir_.path());
    waitForFile("asked.txt");
    close(reader);

    notch.send(SIGINT);

    EXPECT_EQ(notch.wait(), kExitTargetFailed);
    EXPECT_EQ(notices(), Lines{});
    expectNothingRuns(1);
}
#endif

}  // namespace
}  // namespace notch
