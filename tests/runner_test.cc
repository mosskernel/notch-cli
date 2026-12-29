#include "notch/runner.h"

#ifndef _WIN32
#include <sys/resource.h>
#endif

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <sstream>
#include <streambuf>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "notch/cli.h"
#include "notch/process.h"
#include "notch/project.h"
#include "notch/qualified_name.h"
#include "test_support.h"

namespace notch {
namespace {

using Names = std::vector<std::string>;

// The whole content of file, or empty when it can't be read.
std::string readFile(const std::filesystem::path &file) {
    std::ifstream stream(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

// Accepts capacity characters, and fails to write any after those.
class LimitedBuffer : public std::streambuf {
public:
    explicit LimitedBuffer(std::size_t capacity)
        : capacity_(capacity) {}

    const std::string &written() const { return written_; }

protected:
    int_type overflow(int_type character) override {
        if (written_.size() == capacity_) return traits_type::eof();

        written_.push_back(traits_type::to_char_type(character));
        return character;
    }

private:
    std::size_t capacity_;
    std::string written_;
};

// Runs Targets of a Project rooted in a TempDir through the real Shell and
// process layer, and checks what they leave behind.
class RunnerTest : public ::testing::Test {
protected:
    void SetUp() override {
        if (findShell().kind == ShellKind::kCmd) GTEST_SKIP() << "these Steps use sh syntax";

        project_.file = root_.path() / "notch.toml";
        project_.root = root_.path();
        project_.name = "demo";
        project_.version = "1.0.0";
    }

    // Adds a Target with the given Steps, Dependencies, cwd and env.
    void addTarget(const std::string &name, const Names &steps, const Names &depends_on = {},
                   const std::filesystem::path &cwd = {},
                   const std::map<std::string, std::string> &env = {}) {
        std::vector<TargetReference> dependencies;
        for (const std::string &dependency : depends_on) {
            dependencies.push_back(TargetReference{"", dependency});
        }

        project_.targets[name] = Target{name, "", steps, cwd, env, dependencies};
    }

    // Adds a Parallel Target that lists the given Targets.
    void addParallel(const std::string &name, const Names &listed, const Names &depends_on = {}) {
        addTarget(name, {}, depends_on);
        for (const std::string &target : listed) {
            project_.targets[name].parallel.push_back(TargetReference{"", target});
        }
    }

    // Runs targets with the Target arguments args, keeping the log in log_.
    // Returns the exit code.
    int runNamed(const Names &targets, const Names &args = {}) {
        std::vector<QualifiedName> named;
        for (const std::string &target : targets) {
            named.push_back(QualifiedName{project_.name, target});
        }

        return runTargets({&project_, 1}, named, args, options_, NameStyle::kPlain, findShell(), out_, log_);
    }

    // The content of file inside the Project root.
    std::string read(const std::filesystem::path &file) const { return readFile(root_.path() / file); }

    TempDir root_;
    Project project_;
    RunOptions options_;
    std::ostringstream out_;
    std::ostringstream log_;
};

TEST_F(RunnerTest, EverySucceedingStepReturnsOkAndLogsOnlyTheEchoLines) {
    addTarget("t", {"echo 1 >> order.txt", "echo 2 >> order.txt"});

    const int code = runNamed({"t"});

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(read("order.txt"), "1\n2\n");
    EXPECT_EQ(log_.str(), "> t: echo 1 >> order.txt\n> t: echo 2 >> order.txt\n");
}

TEST_F(RunnerTest, TargetsRunInRunOrder) {
    addTarget("a", {"echo a >> order.txt"});
    addTarget("b", {"echo b >> order.txt"}, {"a"});
    addTarget("c", {"echo c >> order.txt"}, {"a"});
    addTarget("d", {"echo d >> order.txt"}, {"b", "c"});

    const int code = runNamed({"d"});

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(read("order.txt"), "a\nb\nc\nd\n");
}

TEST_F(RunnerTest, ANonZeroExitStopsTheRunAndLogsTheStepAndCode) {
    addTarget("t", {"exit 3", "echo never >> order.txt"});

    const int code = runNamed({"t"});

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_FALSE(std::filesystem::exists(root_.path() / "order.txt"));
    EXPECT_EQ(log_.str(), "> t: exit 3\nnotch: target 't' failed: step 1 exited with 3\n");
}

TEST_F(RunnerTest, StepsAreNumberedFromOne) {
    addTarget("t", {"true", "true", "exit 4"});

    const int code = runNamed({"t"});

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(log_.str(), "> t: true\n> t: true\n> t: exit 4\nnotch: target 't' failed: step 3 exited with 4\n");
}

TEST_F(RunnerTest, AStepThatExits130ByItselfIsAnOrdinaryFailure) {
    addTarget("t", {"exit 130"});

    const int code = runNamed({"t"});

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(log_.str(), "> t: exit 130\nnotch: target 't' failed: step 1 exited with 130\n");
}

TEST_F(RunnerTest, AStepKilledByASignalFailsNamingTheSignal) {
#ifdef _WIN32
    GTEST_SKIP() << "signals are Unix only";
#else
    addTarget("t", {"kill -TERM $$", "echo never >> order.txt"});

    const int code = runNamed({"t"});

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_FALSE(std::filesystem::exists(root_.path() / "order.txt"));
    EXPECT_EQ(log_.str(), "> t: kill -TERM $$\nnotch: target 't' failed: step 1 was killed by signal 15\n");
#endif
}

TEST_F(RunnerTest, AStepKilledBySigintStopsTheRun) {
    addTarget("a", {"kill -INT $$", "echo never >> order.txt"});
    addTarget("b", {"echo b >> order.txt"});

    const int code = runNamed({"a", "b"});

    EXPECT_FALSE(std::filesystem::exists(root_.path() / "order.txt"));
#ifdef _WIN32
    // sh.exe's SIGINT is not an interrupt to Windows (spec 0002, Decisions).
    EXPECT_EQ(code, kExitTargetFailed);
    const std::string expected = "> a: kill -INT $$\nnotch: target 'a' failed: step 1 ";
    EXPECT_EQ(log_.str().substr(0, expected.size()), expected);
    EXPECT_EQ(log_.str().find("notch: interrupted"), std::string::npos);
#else
    EXPECT_EQ(code, kExitInterrupted);
    EXPECT_EQ(log_.str(), "> a: kill -INT $$\nnotch: interrupted\n");
#endif
}

TEST_F(RunnerTest, AFailingDependencyStopsTheDependantAndEveryLaterTarget) {
    addTarget("a", {"echo a >> order.txt", "exit 1"});
    addTarget("b", {"echo b >> order.txt"}, {"a"});
    addTarget("c", {"echo c >> order.txt"});

    const int code = runNamed({"b", "c"});

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(read("order.txt"), "a\n");
    EXPECT_EQ(log_.str(), "> a: echo a >> order.txt\n> a: exit 1\nnotch: target 'a' failed: step 2 exited with 1\n");
}

TEST_F(RunnerTest, AMissingCwdFailsAfterEarlierTargetsHaveRun) {
    addTarget("a", {"echo a >> order.txt"});
    addTarget("b", {"echo b >> order.txt"}, {"a"}, "missing");

    const int code = runNamed({"b"});

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(read("order.txt"), "a\n");
    const std::string log = log_.str();
    const std::string expected =
            "> a: echo a >> order.txt\n> b: echo b >> order.txt\n"
            "notch: target 'b' failed: cannot run step 1: ";
    EXPECT_EQ(log.substr(0, expected.size()), expected);
    EXPECT_NE(log.find("missing"), std::string::npos);
    EXPECT_EQ(log.back(), '\n');
}

TEST_F(RunnerTest, ACwdCreatedByAnEarlierTargetsStepWorks) {
    addTarget("a", {"mkdir sub"});
    addTarget("b", {"echo ran > here.txt"}, {"a"}, "sub");

    const int code = runNamed({"b"});

    EXPECT_EQ(code, kExitOk);
    EXPECT_TRUE(std::filesystem::exists(root_.path() / "sub" / "here.txt"));
    EXPECT_FALSE(std::filesystem::exists(root_.path() / "here.txt"));
}

TEST_F(RunnerTest, AStepWithoutCwdRunsInTheProjectRoot) {
    addTarget("t", {"echo ran > here.txt"});

    const int code = runNamed({"t"});

    EXPECT_EQ(code, kExitOk);
    EXPECT_TRUE(std::filesystem::exists(root_.path() / "here.txt"));
}

TEST_F(RunnerTest, TheTargetsEnvReachesItsSteps) {
    addTarget("t", {"printf %s \"$NOTCH_T\" > env.txt"}, {}, {}, {{"NOTCH_T", "x"}});

    const int code = runNamed({"t"});

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(read("env.txt"), "x");
}

TEST_F(RunnerTest, OneArgumentReachesTheStepAndItsEcho) {
    addTarget("t", {"echo > out.txt"});

    const int code = runNamed({"t"}, {"--a=1"});

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(read("out.txt"), "--a=1\n");
    EXPECT_EQ(log_.str(), "> t: echo > out.txt --a=1\n");
}

TEST_F(RunnerTest, SeveralArgumentsReachTheStepInOrder) {
    addTarget("t", {"echo > out.txt"});

    const int code = runNamed({"t"}, {"x", "--a=1", "b"});

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(read("out.txt"), "x --a=1 b\n");
    EXPECT_EQ(log_.str(), "> t: echo > out.txt x --a=1 b\n");
}

TEST_F(RunnerTest, OnlyTheNamedTargetsLastStepGetsTheArguments) {
    addTarget("a", {"echo a > a.txt"});
    addTarget("t", {"echo first > first.txt", "echo last > last.txt"}, {"a"});

    const int code = runNamed({"t"}, {"x", "--a=1"});

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(read("a.txt"), "a\n");
    EXPECT_EQ(read("first.txt"), "first\n");
    EXPECT_EQ(read("last.txt"), "last x --a=1\n");
    EXPECT_EQ(log_.str(),
              "> a: echo a > a.txt\n"
              "> t: echo first > first.txt\n"
              "> t: echo last > last.txt x --a=1\n");
}

TEST_F(RunnerTest, ALastStepThatFailsWithArgumentsLogsItsNumberAndCode) {
    addTarget("t", {"true", "sh -c 'exit 3'"});

    const int code = runNamed({"t"}, {"x"});

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(log_.str(), "> t: true\n> t: sh -c 'exit 3' x\nnotch: target 't' failed: step 2 exited with 3\n");
}

TEST_F(RunnerTest, EveryDependencyEndsBeforeTheFirstListedTargetStarts) {
    addTarget("own", {"echo own >> order.txt"});
    addTarget("shared", {"echo shared >> order.txt"});
    addTarget("for_b", {"echo for_b >> order.txt"});
    addTarget("a", {"cp order.txt a.txt"}, {"shared"});
    addTarget("b", {"cp order.txt b.txt"}, {"for_b", "shared"});
    addParallel("dev", {"a", "b"}, {"own"});

    const int code = runNamed({"dev"});

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(read("a.txt"), "own\nshared\nfor_b\n");
    EXPECT_EQ(read("b.txt"), "own\nshared\nfor_b\n");
}

TEST_F(RunnerTest, AFailingDependencyOfAListedTargetKeepsTheListFromStarting) {
    addTarget("build", {"exit 2"});
    addTarget("a", {"touch a.txt"});
    addTarget("b", {"touch b.txt"}, {"build"});
    addParallel("dev", {"a", "b"});

    const int code = runNamed({"dev"});

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(log_.str(), "> build: exit 2\nnotch: target 'build' failed: step 1 exited with 2\n");
    EXPECT_FALSE(std::filesystem::exists(root_.path() / "a.txt"));
}

TEST_F(RunnerTest, ATargetThatDependsOnAParallelTargetRunsAfterItsWholeList) {
    addTarget("a", {"sleep 0.2; echo ran >> order.txt"});
    addTarget("b", {"echo ran >> order.txt"});
    addParallel("both", {"a", "b"});
    addTarget("after", {"echo after >> order.txt"}, {"both"});

    const int code = runNamed({"after"});

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(read("order.txt"), "ran\nran\nafter\n");
}

TEST_F(RunnerTest, AFailingParallelTargetStopsTheRun) {
    addTarget("a", {"exit 3"});
    addParallel("dev", {"a"});
    addTarget("after", {"touch after.txt"});

    const int code = runNamed({"dev", "after"});

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(log_.str(), "> a: exit 3\nnotch: target 'a' failed: step 1 exited with 3\n");
    EXPECT_FALSE(std::filesystem::exists(root_.path() / "after.txt"));
}

TEST_F(RunnerTest, AListedTargetThatAlreadyRanIsNotStartedAgainButCountsForThePadding) {
    addTarget("backend", {"echo ran >> backend.txt"});
    addTarget("web", {"cp backend.txt seen.txt; echo hello"});
    addParallel("dev", {"backend", "web"});

    const int code = runNamed({"backend", "dev"});

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(read("backend.txt"), "ran\n");
    EXPECT_EQ(read("seen.txt"), "ran\n");
    EXPECT_EQ(out_.str(), "web     | hello\n");
}

TEST_F(RunnerTest, AParallelTargetWhoseWholeListAlreadyRanDoesNothing) {
    addTarget("a", {"echo a >> order.txt"});
    addParallel("dev", {"a"});
    addTarget("after", {"echo after >> order.txt"});

    const int code = runNamed({"a", "dev", "after"});

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(read("order.txt"), "a\nafter\n");
}

TEST_F(RunnerTest, KeepGoingSkipsWhatDependsOnAFailedTargetAndRunsTheRest) {
    options_.keep_going = true;
    addTarget("a", {"exit 2", "touch never.txt"});
    addTarget("b", {"touch never.txt"}, {"a"});
    addTarget("c", {"touch never.txt"}, {"b"});
    addTarget("d", {"echo d >> order.txt"});

    const int code = runNamed({"c", "d"});

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(read("order.txt"), "d\n");
    EXPECT_FALSE(std::filesystem::exists(root_.path() / "never.txt"));
    EXPECT_EQ(log_.str(),
              "> a: exit 2\n"
              "notch: target 'a' failed: step 1 exited with 2\n"
              "> d: echo d >> order.txt\n"
              "notch: failed: 'a'\n"
              "notch: skipped: 'b', 'c'\n");
}

TEST_F(RunnerTest, KeepGoingNamesEveryFailedTargetAndNoSkippedOnes) {
    options_.keep_going = true;
    addTarget("a", {"exit 2"});
    addTarget("b", {"exit 3"});

    const int code = runNamed({"b", "a"});

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(log_.str(),
              "> b: exit 3\n"
              "notch: target 'b' failed: step 1 exited with 3\n"
              "> a: exit 2\n"
              "notch: target 'a' failed: step 1 exited with 2\n"
              "notch: failed: 'b', 'a'\n");
}

TEST_F(RunnerTest, KeepGoingWithoutAFailureWritesNoSummary) {
    options_.keep_going = true;
    addTarget("a", {"true"});
    addTarget("b", {"true"}, {"a"});

    const int code = runNamed({"b"});

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(log_.str(), "> a: true\n> b: true\n");
}

TEST_F(RunnerTest, KeepGoingCountsAMissingCwdAsAFailedTarget) {
    options_.keep_going = true;
    addTarget("a", {"true"}, {}, "missing");
    addTarget("b", {"touch b.txt"});

    const int code = runNamed({"a", "b"});

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_TRUE(std::filesystem::exists(root_.path() / "b.txt"));
    const std::string log = log_.str();
    const std::string expected_end = "> b: touch b.txt\nnotch: failed: 'a'\n";
    EXPECT_NE(log.find("notch: target 'a' failed: cannot run step 1: "), std::string::npos);
    EXPECT_TRUE(log.ends_with(expected_end)) << log;
}

TEST_F(RunnerTest, KeepGoingSkipsAWholeParallelTargetAndNamesOnlyThat) {
    options_.keep_going = true;
    addTarget("build", {"exit 2"});
    addTarget("a", {"touch never.txt"});
    addTarget("b", {"touch never.txt"}, {"build"});
    addParallel("dev", {"a", "b"});
    addTarget("after_dev", {"touch never.txt"}, {"dev"});
    addTarget("after_a", {"touch never.txt"}, {"a"});

    const int code = runNamed({"dev", "after_dev", "after_a"});

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_FALSE(std::filesystem::exists(root_.path() / "never.txt"));
    EXPECT_EQ(log_.str(),
              "> build: exit 2\n"
              "notch: target 'build' failed: step 1 exited with 2\n"
              "notch: failed: 'build'\n"
              "notch: skipped: 'dev', 'after_dev', 'after_a'\n");
}

TEST_F(RunnerTest, KeepGoingSkipsAParallelTargetWithNothingLeftToRun) {
    options_.keep_going = true;
    addTarget("build", {"exit 2"});
    addTarget("a", {"touch a.txt"});
    addParallel("dev", {"a"}, {"build"});

    const int code = runNamed({"a", "dev"});

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_TRUE(std::filesystem::exists(root_.path() / "a.txt"));
    EXPECT_EQ(log_.str(),
              "> a: touch a.txt\n"
              "> build: exit 2\n"
              "notch: target 'build' failed: step 1 exited with 2\n"
              "notch: failed: 'build'\n"
              "notch: skipped: 'dev'\n");
}

TEST_F(RunnerTest, KeepGoingLeavesAParallelTargetOutOfTheSummaryWhenAListedOneFailedEarlier) {
    options_.keep_going = true;
    addTarget("a", {"exit 2"});
    addTarget("b", {"touch b.txt"});
    addParallel("dev", {"a", "b"});
    addTarget("after", {"touch after.txt"}, {"dev"});

    const int code = runNamed({"a", "after"});

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_TRUE(std::filesystem::exists(root_.path() / "b.txt"));
    EXPECT_FALSE(std::filesystem::exists(root_.path() / "after.txt"));
    EXPECT_EQ(log_.str(),
              "> a: exit 2\n"
              "notch: target 'a' failed: step 1 exited with 2\n"
              "> b: touch b.txt\n"
              "notch: failed: 'a'\n"
              "notch: skipped: 'after'\n");
}

TEST_F(RunnerTest, KeepGoingEndsWithoutASummaryWhenAnInterruptEndsAStep) {
#ifdef _WIN32
    GTEST_SKIP() << "sh.exe's SIGINT is not an interrupt to Windows";
#else
    options_.keep_going = true;
    addTarget("a", {"exit 2"});
    addTarget("b", {"kill -INT $$"});
    addTarget("c", {"touch c.txt"});

    const int code = runNamed({"a", "b", "c"});

    EXPECT_EQ(code, kExitInterrupted);
    EXPECT_FALSE(std::filesystem::exists(root_.path() / "c.txt"));
    EXPECT_EQ(log_.str(),
              "> a: exit 2\n"
              "notch: target 'a' failed: step 1 exited with 2\n"
              "> b: kill -INT $$\n"
              "notch: interrupted\n");
#endif
}

TEST_F(RunnerTest, KeepGoingStartsNoTargetAfterTheLogFailed) {
    options_.keep_going = true;
    addTarget("a", {"exit 2"});
    addTarget("b", {"touch b.txt"});
    const std::string echo = "> a: exit 2\n";
    LimitedBuffer buffer(echo.size());
    std::ostream log(&buffer);
    const std::vector<QualifiedName> named = {{project_.name, "a"}, {project_.name, "b"}};

    const int code = runTargets({&project_, 1}, named, {}, options_, NameStyle::kPlain, findShell(), out_, log);

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(buffer.written(), echo);
    EXPECT_FALSE(std::filesystem::exists(root_.path() / "b.txt"));
}

TEST_F(RunnerTest, KeepGoingStartsNoTargetWhenOutCannotBeWritten) {
    options_.keep_going = true;
    addTarget("a", {"touch a.txt"});
    out_.setstate(std::ios::badbit);

    const int code = runNamed({"a"});

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(log_.str(), "");
    EXPECT_FALSE(std::filesystem::exists(root_.path() / "a.txt"));
}

TEST_F(RunnerTest, JobsPrefixTheOutputOfASingleTarget) {
    options_.jobs = 1;
    addTarget("a", {"echo hello"});

    const int code = runNamed({"a"});

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(out_.str(), "a | hello\n");
    EXPECT_EQ(log_.str(), "> a: echo hello\n");
}

TEST_F(RunnerTest, JobsWithoutTargetsSucceed) {
    options_.jobs = 2;

    const int code = runNamed({});

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(log_.str(), "");
}

#ifndef _WIN32
TEST_F(RunnerTest, KeepGoingEndsWithoutASummaryWhenNoProcessGroupCanBeSetUp) {
    options_.keep_going = true;
    addTarget("a", {"touch a.txt"});
    addTarget("b", {"touch b.txt"});
    addParallel("dev", {"a", "b"});
    addTarget("last", {"touch last.txt"});

    for (const std::optional<std::size_t> jobs : {std::optional<std::size_t>(), std::optional<std::size_t>(2)}) {
        options_.jobs = jobs;
        log_.str("");
        rlimit old_limit{};
        ASSERT_EQ(getrlimit(RLIMIT_NOFILE, &old_limit), 0);

        // Without descriptors there can be no pipe.
        rlimit no_descriptors = old_limit;
        no_descriptors.rlim_cur = 0;
        ASSERT_EQ(setrlimit(RLIMIT_NOFILE, &no_descriptors), 0);
        const int code = runNamed({"dev", "last"});
        ASSERT_EQ(setrlimit(RLIMIT_NOFILE, &old_limit), 0);

        EXPECT_EQ(code, kExitTargetFailed);
        EXPECT_TRUE(log_.str().starts_with("> a: touch a.txt\nnotch: target 'a' failed: cannot run step 1: ")) << log_.str();
        EXPECT_TRUE(log_.str().ends_with("\nnotch: stopping 'b'\n")) << log_.str();
        EXPECT_FALSE(std::filesystem::exists(root_.path() / "last.txt"));
    }
}
#endif

// Runs Targets of two Projects, app and core, each rooted in a TempDir of its
// own, naming them as a run that uses the Workspace does.
class RunnerAcrossProjectsTest : public ::testing::Test {
protected:
    void SetUp() override {
        if (findShell().kind == ShellKind::kCmd) GTEST_SKIP() << "these Steps use sh syntax";

        projects_ = {projectIn(app_root_, "app"), projectIn(core_root_, "core")};
    }

    // Adds target to app.
    void addToApp(const Target &target) { projects_.at(0).targets[target.name] = target; }

    // Adds target to core.
    void addToCore(const Target &target) { projects_.at(1).targets[target.name] = target; }

    // Runs targets with the Target arguments args, keeping the log in log_.
    // Returns the exit code.
    int runNamed(const std::vector<QualifiedName> &targets, const Names &args = {}) {
        return runTargets(projects_, targets, args, options_, NameStyle::kQualified, findShell(), out_, log_);
    }

    TempDir app_root_;
    TempDir core_root_;
    std::vector<Project> projects_;
    RunOptions options_;
    std::ostringstream out_;
    std::ostringstream log_;

private:
    // A Project called name, without Targets, rooted in folder.
    static Project projectIn(const TempDir &folder, const std::string &name) {
        Project project;
        project.file = folder.path() / "notch.toml";
        project.root = folder.path();
        project.name = name;
        project.version = "1.0.0";

        return project;
    }
};

TEST_F(RunnerAcrossProjectsTest, EachTargetRunsInItsOwnProjectsFolder) {
    core_root_.mkdir("sub");
    addToApp({"build", "", {"echo app > here.txt"}, {}, {}, {{"core", "build"}}});
    addToCore({"build", "", {"echo core > here.txt"}, "sub", {}, {}});

    const int code = runNamed({{"app", "build"}});

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(readFile(app_root_.path() / "here.txt"), "app\n");
    EXPECT_EQ(readFile(core_root_.path() / "sub" / "here.txt"), "core\n");
}

TEST_F(RunnerAcrossProjectsTest, EachTargetGetsOnlyItsOwnEnv) {
    addToApp({"build", "", {"echo \"$NOTCH_A-$NOTCH_B\" > env.txt"}, {}, {{"NOTCH_A", "app"}}, {{"core", "build"}}});
    addToCore({"build", "", {"echo \"$NOTCH_A-$NOTCH_B\" > env.txt"}, {}, {{"NOTCH_B", "core"}}, {}});

    const int code = runNamed({{"app", "build"}});

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(readFile(app_root_.path() / "env.txt"), "app-\n");
    EXPECT_EQ(readFile(core_root_.path() / "env.txt"), "-core\n");
}

TEST_F(RunnerAcrossProjectsTest, EveryEchoHasTheQualifiedName) {
    addToApp({"generate", "", {"true"}, {}, {}, {}});
    addToApp({"build", "", {"true"}, {}, {}, {{"", "generate"}, {"core", "build"}}});
    addToCore({"build", "", {"true"}, {}, {}, {}});

    const int code = runNamed({{"app", "build"}});

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(log_.str(), "> app/generate: true\n> core/build: true\n> app/build: true\n");
}

TEST_F(RunnerAcrossProjectsTest, AFailureInOneProjectNamesItAndStopsTheOthers) {
    addToApp({"build", "", {"echo never > here.txt"}, {}, {}, {{"core", "build"}}});
    addToCore({"build", "", {"exit 2"}, {}, {}, {}});

    const int code = runNamed({{"app", "build"}});

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_FALSE(std::filesystem::exists(app_root_.path() / "here.txt"));
    EXPECT_EQ(log_.str(), "> core/build: exit 2\nnotch: target 'core/build' failed: step 1 exited with 2\n");
}

TEST_F(RunnerAcrossProjectsTest, AStepThatCannotRunIsLoggedWithTheQualifiedName) {
    addToCore({"build", "", {"true"}, "missing", {}, {}});

    const int code = runNamed({{"core", "build"}});

    EXPECT_EQ(code, kExitTargetFailed);
    const std::string expected = "> core/build: true\nnotch: target 'core/build' failed: cannot run step 1: ";
    EXPECT_EQ(log_.str().substr(0, expected.size()), expected);
}

TEST_F(RunnerAcrossProjectsTest, AStepKilledByASignalIsLoggedWithTheQualifiedName) {
#ifdef _WIN32
    GTEST_SKIP() << "signals are Unix only";
#else
    addToCore({"build", "", {"kill -TERM $$"}, {}, {}, {}});

    const int code = runNamed({{"core", "build"}});

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_EQ(log_.str(), "> core/build: kill -TERM $$\nnotch: target 'core/build' failed: step 1 was killed by signal 15\n");
#endif
}

TEST_F(RunnerAcrossProjectsTest, ArgumentsDoNotReachATargetWithTheSameNameInAnotherProject) {
    addToApp({"test", "", {"echo app > out.txt"}, {}, {}, {}});
    addToCore({"test", "", {"echo first > first.txt", "echo core > out.txt"}, {}, {}, {{"app", "test"}}});

    const int code = runNamed({{"core", "test"}}, {"-v"});

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(readFile(app_root_.path() / "out.txt"), "app\n");
    EXPECT_EQ(readFile(core_root_.path() / "first.txt"), "first\n");
    EXPECT_EQ(readFile(core_root_.path() / "out.txt"), "core -v\n");
}

TEST_F(RunnerAcrossProjectsTest, ListedTargetsRunInTheirOwnFoldersWithQualifiedNames) {
    addToApp({"serve", "", {"echo app > here.txt; echo hello"}, {}, {}, {}});
    addToCore({"serve", "", {"echo core > here.txt; echo note >&2"}, {}, {}, {}});
    addToApp({"dev", "", {}, {}, {}, {}, {{"", "serve"}, {"core", "serve"}}});

    const int code = runNamed({{"app", "dev"}});

    EXPECT_EQ(code, kExitOk);
    EXPECT_EQ(readFile(app_root_.path() / "here.txt"), "app\n");
    EXPECT_EQ(readFile(core_root_.path() / "here.txt"), "core\n");
    EXPECT_EQ(out_.str(), "app/serve  | hello\n");
    EXPECT_EQ(log_.str(),
              "> app/serve: echo app > here.txt; echo hello\n"
              "> core/serve: echo core > here.txt; echo note >&2\n"
              "core/serve | note\n");
}

TEST_F(RunnerAcrossProjectsTest, KeepGoingSkipsADependantInAnotherProjectButNotItsNamesake) {
    options_.keep_going = true;
    addToCore({"build", "", {"exit 2"}, {}, {}, {}});
    addToCore({"test", "", {"touch never.txt"}, {}, {}, {{"", "build"}}});
    addToApp({"build", "", {"touch built.txt"}, {}, {}, {}});
    addToApp({"test", "", {"touch never.txt"}, {}, {}, {{"", "build"}, {"core", "test"}}});

    const int code = runNamed({{"core", "test"}, {"app", "test"}});

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_TRUE(std::filesystem::exists(app_root_.path() / "built.txt"));
    EXPECT_FALSE(std::filesystem::exists(app_root_.path() / "never.txt"));
    EXPECT_FALSE(std::filesystem::exists(core_root_.path() / "never.txt"));
    EXPECT_EQ(log_.str(),
              "> core/build: exit 2\n"
              "notch: target 'core/build' failed: step 1 exited with 2\n"
              "> app/build: touch built.txt\n"
              "notch: failed: 'core/build'\n"
              "notch: skipped: 'core/test', 'app/test'\n");
}

}  // namespace
}  // namespace notch
