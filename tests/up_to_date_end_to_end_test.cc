// End-to-end tests of up-to-date Targets, through the notch binary on real folders. On
// Unix they also send it a Ctrl-C. The Steps use sh syntax, so nothing runs here when the
// Shell is cmd.exe.

#ifndef _WIN32
#include <signal.h>
#endif

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "git_test_support.h"
#include "notch/cli.h"
#include "notch/process.h"
#include "test_support.h"

#ifndef _WIN32
#include "running_notch_test_support.h"
#endif

namespace notch {
namespace {

using Lines = std::vector<std::string>;

// The whole content of file, or empty when it can't be read.
std::string readFile(const std::filesystem::path &file) {
    std::ifstream stream(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

// A Project file for the Project name with the given [targets.*] tables.
std::string projectFile(std::string_view name, std::string_view targets) {
    return "[project]\nname = \"" + std::string(name) + "\"\nversion = \"1.0.0\"\n" + std::string(targets);
}

// The table of a Target with one Step. more holds further lines of the table.
std::string target(const std::string &name, const std::string &step, const std::string &more = "") {
    return "[targets.\"" + name + "\"]\ncommand = '''" + step + "'''\n" + more;
}

// Lines of a table. entries is the list as TOML.
std::string inputs(const std::string &entries) {
    return "inputs = [" + entries + "]\n";
}

std::string outputs(const std::string &entries) {
    return "outputs = [" + entries + "]\n";
}

std::string needs(const std::string &entries) {
    return "depends_on = [" + entries + "]\n";
}

// The table of the Parallel Target name. entries is the list as TOML.
std::string parallel(const std::string &name, const std::string &entries) {
    return "[targets." + name + "]\nparallel = [" + entries + "]\n";
}

// The options for a run without Jobs, with one and with several.
const std::vector<std::string> kEveryJobs = {"", "-j 1 ", "-j 4 "};

// Takes all permissions from a file or folder for as long as it lives.
class ScopedClosed {
public:
    explicit ScopedClosed(std::filesystem::path path)
        : path_(std::move(path)) {
        std::filesystem::permissions(path_, std::filesystem::perms::none);
    }

    ScopedClosed(const ScopedClosed &) = delete;
    ScopedClosed &operator=(const ScopedClosed &) = delete;

    ~ScopedClosed() {
        std::error_code error;
        std::filesystem::permissions(path_, std::filesystem::perms::owner_all, error);
    }

    // Whether that keeps the tests out. It doesn't as root, and on Windows.
    bool works() const {
        std::error_code error;
        if (std::filesystem::is_directory(path_)) {
            const std::filesystem::directory_iterator entry(path_, error);
            return static_cast<bool>(error);
        }

        return !std::ifstream(path_).is_open();
    }

private:
    std::filesystem::path path_;
};

// Each test gets a folder. notch runs there with its stdout and stderr redirected to
// files elsewhere, so that no pattern finds those.
class UpToDateEndToEndTest : public ::testing::Test {
protected:
    void SetUp() override {
        if (findShell().kind == ShellKind::kCmd) GTEST_SKIP() << "these Steps use sh syntax";
    }

    void writeProject(std::string_view targets) const { dir_.write("notch.toml", projectFile("demo", targets)); }

    // Runs notch with args in folder, inside the test's folder or absolute, and returns its
    // exit code. before is sh that goes in front, such as a variable for notch.
    int runBinary(const std::string &args, const std::filesystem::path &folder = {}, const std::string &before = "") const {
        const std::string line = before + "\"" + std::string(NOTCH_BINARY) + "\" " + args + " > \"" + log("out") + "\" 2> \"" + log("err") + "\"";
        const StepResult result = runStep(findShell(), line, dir_.path() / folder, {});
        EXPECT_EQ(result.end, StepResult::End::kExited);

        return result.code;
    }

    // Runs notch as runBinary does, expects it to succeed, and returns its stderr.
    std::string logOf(const std::string &args, const std::filesystem::path &folder = {}, const std::string &before = "") const {
        const int code = runBinary(args, folder, before);
        EXPECT_EQ(code, kExitOk) << args << '\n'
                                 << err();

        return err();
    }

    // Whether the only Target of the run was up to date.
    bool isUpToDate(const std::string &args, const std::filesystem::path &folder = {}, const std::string &before = "") const {
        return logOf(args, folder, before) == "> " + args.substr(args.rfind(' ') + 1) + ": up to date\n";
    }

    // The path of the file for the stream name, as sh takes it.
    std::string log(const std::string &name) const { return (logs_.path() / name).generic_string(); }

    std::string out() const { return readFile(logs_.path() / "out"); }

    // notch writes some of its stderr in text mode, which ends lines with \r\n on Windows.
    std::string err() const {
        std::string text = readFile(logs_.path() / "err");
        std::erase(text, '\r');
        return text;
    }

    std::filesystem::path path(const std::string &name) const { return dir_.path() / name; }

    std::string read(const std::string &name) const { return readFile(path(name)); }

    bool exists(const std::string &name) const { return std::filesystem::exists(path(name)); }

    void remove(const std::string &name) const { std::filesystem::remove_all(path(name)); }

    TempDir dir_;
    TempDir logs_;
};

// Up to date

TEST_F(UpToDateEndToEndTest, ASecondRunSaysSoRunsNoStepAndExits0) {
    dir_.write("in", "1");
    writeProject(target("build", "echo ran >> ran.txt; echo hello", inputs("\"in\"")));

    EXPECT_EQ(logOf("run build"), "> build: echo ran >> ran.txt; echo hello\n");
    EXPECT_EQ(out(), "hello\n");
    EXPECT_EQ(logOf("run build"), "> build: up to date\n");
    EXPECT_EQ(out(), "");
    EXPECT_EQ(read("ran.txt"), "ran\n");
}

TEST_F(UpToDateEndToEndTest, AnInputThatIsChangedAddedRenamedOrRemovedMakesTheTargetRun) {
    dir_.write("src/a", "1");
    writeProject(target("build", "true", inputs("\"src/**\"")));
    EXPECT_FALSE(isUpToDate("run build"));
    EXPECT_TRUE(isUpToDate("run build"));

    dir_.write("src/a", "2");
    EXPECT_FALSE(isUpToDate("run build"));
    EXPECT_TRUE(isUpToDate("run build"));

    dir_.write("src/sub/b", "1");
    EXPECT_FALSE(isUpToDate("run build"));
    EXPECT_TRUE(isUpToDate("run build"));

    std::filesystem::rename(path("src/sub/b"), path("src/sub/c"));
    EXPECT_FALSE(isUpToDate("run build"));
    EXPECT_TRUE(isUpToDate("run build"));

    remove("src/sub/c");
    EXPECT_FALSE(isUpToDate("run build"));
    EXPECT_TRUE(isUpToDate("run build"));
}

TEST_F(UpToDateEndToEndTest, NewTimesNewPermissionsAndACopyOfTheProjectChangeNothing) {
    dir_.write("app/notch.toml", projectFile("app", target("build", "mkdir -p dist", inputs("\"src\"") + outputs("\"dist\""))));
    const std::filesystem::path input = dir_.write("app/src/a", "1");
    EXPECT_FALSE(isUpToDate("run build", "app"));

    std::filesystem::last_write_time(input, std::filesystem::last_write_time(input) + std::chrono::hours(1));
    EXPECT_TRUE(isUpToDate("run build", "app"));

    std::filesystem::permissions(input, std::filesystem::perms::owner_all);
    EXPECT_TRUE(isUpToDate("run build", "app"));
    std::filesystem::permissions(input, std::filesystem::perms::owner_read);
    EXPECT_TRUE(isUpToDate("run build", "app"));
    std::filesystem::permissions(input, std::filesystem::perms::owner_all);

    dir_.mkdir("elsewhere");
    std::filesystem::copy(path("app"), path("elsewhere/copy"), std::filesystem::copy_options::recursive);
    std::filesystem::rename(path("app"), path("gone"));
    EXPECT_TRUE(isUpToDate("run build", "elsewhere/copy"));
}

TEST_F(UpToDateEndToEndTest, AChangedStepCwdOrEnvMakesTheTargetRunAndADescriptionDoesNot) {
    dir_.write("in", "1");
    dir_.mkdir("sub");
    const std::string in = inputs("\"in\"");
    const std::vector<std::string> versions = {
            target("build", "true", in),
            target("build", "true && true", in),
            "[targets.build]\ncommand = [\"true\", \"true\"]\n" + in,
            target("build", "true", in + "cwd = \"sub\"\n"),
            target("build", "true", in + "env = { MODE = \"1\" }\n"),
            target("build", "true", in + "env = { MODE = \"2\" }\n"),
    };
    for (const std::string &version : versions) {
        writeProject(version);

        EXPECT_FALSE(isUpToDate("run build")) << version;
        EXPECT_TRUE(isUpToDate("run build")) << version;
    }

    writeProject(versions.back() + "description = \"Builds it\"\n");
    EXPECT_TRUE(isUpToDate("run build"));
}

TEST_F(UpToDateEndToEndTest, AListedVariableMakesTheTargetRunWhenItChanges) {
    dir_.write("in", "1");
    writeProject(target("build", "true", inputs("\"in\"") + "inputs_env = [\"NOTCH_LISTED\"]\n"));
    std::vector<std::string> states = {"unset NOTCH_LISTED; ", "NOTCH_LISTED=1 ", "NOTCH_LISTED=2 "};
#ifndef _WIN32
    // Not every sh on Windows passes on an empty variable.
    states.push_back("unset NOTCH_LISTED; ");
    states.push_back("NOTCH_LISTED= ");
#endif
    states.push_back("unset NOTCH_LISTED; ");

    for (const std::string &state : states) {
        EXPECT_FALSE(isUpToDate("run build", {}, state)) << state;
        EXPECT_TRUE(isUpToDate("run build", {}, state)) << state;
    }

    EXPECT_TRUE(isUpToDate("run build", {}, "unset NOTCH_LISTED; NOTCH_OTHER=1 "));
}

TEST_F(UpToDateEndToEndTest, AMissingOutputMakesTheTargetRunAndAnEmptyFolderDoesNot) {
    dir_.write("in", "1");
    writeProject(target("build", "mkdir -p dist; echo > made", inputs("\"in\"") + outputs("\"dist\", \"made\"")));
    EXPECT_FALSE(isUpToDate("run build"));
    ASSERT_TRUE(std::filesystem::is_empty(path("dist")));
    EXPECT_TRUE(isUpToDate("run build"));

    for (const std::string output : {"dist", "made"}) {
        remove(output);

        EXPECT_FALSE(isUpToDate("run build")) << output;
        EXPECT_TRUE(isUpToDate("run build")) << output;
    }
}

TEST_F(UpToDateEndToEndTest, WithoutInputsATargetRunsEveryTimeAndNothingIsStored) {
    writeProject(target("build", "mkdir -p dist", outputs("\"dist\"")));

    EXPECT_FALSE(isUpToDate("run build"));
    EXPECT_FALSE(isUpToDate("run build"));
    EXPECT_FALSE(exists(".notch"));
}

TEST_F(UpToDateEndToEndTest, AfterAFailureTheTargetRunsAlsoWithTheInputsOfAnEarlierSuccess) {
    // No Step can start without the folder.
    writeProject(
            "[targets.build]\ncommand = [\"grep -q good ../in\", \"true\"]\ncwd = \"sub\"\n" + inputs("\"in\""));

    for (const bool step_fails : {true, false}) {
        SCOPED_TRACE(step_fails);
        dir_.write("in", "good");
        dir_.mkdir("sub");
        logOf("run build");
        ASSERT_TRUE(isUpToDate("run build"));

        dir_.write("in", step_fails ? "bad" : "also good");
        if (!step_fails) {
            remove("sub");
        }
        EXPECT_EQ(runBinary("run build"), kExitTargetFailed);
        EXPECT_NE(err().find(step_fails ? "step 1 exited with 1" : "cannot run step 1"), std::string::npos) << err();

        dir_.write("in", "good");
        dir_.mkdir("sub");
        EXPECT_FALSE(isUpToDate("run build"));
        EXPECT_TRUE(isUpToDate("run build"));
    }
}

TEST_F(UpToDateEndToEndTest, AnInputThatAStepChangesMakesTheNextRunRunIt) {
    dir_.write("in", "1");
    writeProject(target("build", "echo 2 > in", inputs("\"in\"")));

    EXPECT_FALSE(isUpToDate("run build"));
    EXPECT_FALSE(isUpToDate("run build"));
    EXPECT_TRUE(isUpToDate("run build"));
}

TEST_F(UpToDateEndToEndTest, OnlyTheLastSuccessCountsWithItsArguments) {
    dir_.write("in", "1");
    writeProject(target("test", "echo", inputs("\"in\"")));

    EXPECT_EQ(logOf("run test -- x"), "> test: echo x\n");
    EXPECT_EQ(logOf("run test -- x"), "> test: up to date\n");
    EXPECT_EQ(logOf("run test"), "> test: echo\n");
    EXPECT_EQ(logOf("run test"), "> test: up to date\n");
    EXPECT_EQ(logOf("run test -- x"), "> test: echo x\n");
}

// Dependencies

TEST_F(UpToDateEndToEndTest, AChangedInputOfADependencyMakesEverythingAfterItRunAlsoInAnotherProject) {
    dir_.write("notch-workspace.toml", "[workspace]\nmembers = [\"app\", \"core\"]\n");
    dir_.write("core/in", "1");
    dir_.write("core/notch.toml", projectFile("core", target("build", "true", inputs("\"in\""))));
    dir_.write("app/in", "1");
    dir_.write("app/notch.toml", projectFile("app", target("build", "true", inputs("\"in\"") + needs("\"core/build\"")) +
                                                            target("test", "true", inputs("\"in\"") + needs("\"build\"")) +
                                                            target("lint", "true", inputs("\"in\""))));
    logOf("run test lint", "app");
    EXPECT_EQ(logOf("run test lint", "app"), "> core/build: up to date\n> app/build: up to date\n> app/test: up to date\n> app/lint: up to date\n");

    dir_.write("core/in", "2");

    EXPECT_EQ(logOf("run test lint", "app"), "> core/build: true\n> app/build: true\n> app/test: true\n> app/lint: up to date\n");
    EXPECT_EQ(logOf("run test lint", "app"), "> core/build: up to date\n> app/build: up to date\n> app/test: up to date\n> app/lint: up to date\n");
}

TEST_F(UpToDateEndToEndTest, WhatDependsOnATargetThatOnlyMissedItsOutputIsUpToDate) {
    dir_.write("in", "1");
    writeProject(target("build", "mkdir -p dist", inputs("\"in\"") + outputs("\"dist\"")) + target("test", "true", inputs("\"in\"") + needs("\"build\"")));
    logOf("run test");
    remove("dist");

    EXPECT_EQ(logOf("run test"), "> build: mkdir -p dist\n> test: up to date\n");
}

TEST_F(UpToDateEndToEndTest, ADependencyWithoutInputsMakesEverythingAfterItRunEveryTime) {
    dir_.write("in", "1");
    writeProject(
            target("services", "true") + target("build", "true", inputs("\"in\"") + needs("\"services\"")) +
            target("test", "true", inputs("\"in\"") + needs("\"build\"")));

    for (int run = 0; run < 3; ++run) {
        EXPECT_EQ(logOf("run test"), "> services: true\n> build: true\n> test: true\n");
    }
}

TEST_F(UpToDateEndToEndTest, ADependencyOnAParallelTargetCountsTheTargetsItLists) {
    dir_.write("in", "1");
    dir_.write("in_b", "1");
    writeProject(
            target("a", "true", inputs("\"in\"")) + target("b", "true", inputs("\"in_b\"")) + parallel("both", "\"a\", \"b\"") +
            target("after", "true", inputs("\"in\"") + needs("\"both\"")));
    logOf("run after");
    EXPECT_EQ(logOf("run after"), "> a: up to date\n> b: up to date\n> after: up to date\n");

    dir_.write("in_b", "2");

    EXPECT_EQ(logOf("run after"), "> a: up to date\n> b: true\n> after: true\n");
}

TEST_F(UpToDateEndToEndTest, AnInputThatADependencyMakesIsComparedAfterThatRan) {
    dir_.write("in", "1");
    writeProject(
            target("generate", "cp in made", inputs("\"in\"") + outputs("\"made\"")) +
            target("build", "true", inputs("\"made\"") + needs("\"generate\"")));

    EXPECT_EQ(logOf("run build"), "> generate: cp in made\n> build: true\n");
    EXPECT_EQ(logOf("run build"), "> generate: up to date\n> build: up to date\n");

    // Only the Input of build itself differs now, and only until generate has run.
    dir_.write("made", "changed by hand");
    EXPECT_EQ(logOf("run build"), "> generate: up to date\n> build: true\n");
    remove("made");
    EXPECT_EQ(logOf("run build"), "> generate: cp in made\n> build: true\n");
}

TEST_F(UpToDateEndToEndTest, ATargetIsUpToDateInEveryWayToRunItAfterOneOfThem) {
    dir_.write("in", "1");
    const std::string in = inputs("\"in\"");
    writeProject(
            target("a", "true", in) + target("other", "true", in) + target("after", "true", needs("\"a\"")) +
            parallel("both", "\"a\", \"other\""));

    for (const std::string first : {"run a", "run after", "run both", "run -j 4 a"}) {
        for (const std::string second : {"run a", "run after", "run both", "run -j 4 a", "run -j 4 after", "run -j 4 both"}) {
            remove(".notch");
            EXPECT_NE(logOf(first).find("> a: true\n"), std::string::npos) << first;
            EXPECT_NE(logOf(second).find("> a: up to date\n"), std::string::npos) << first << ", " << second;
        }
    }
}

// Patterns

TEST_F(UpToDateEndToEndTest, PatternsDecideWhichFilesCount) {
    struct Case {
        std::string entry;
        Lines inputs;
        Lines others;
    };
    const std::vector<Case> cases = {
            {"src/*", {"src/a"}, {"src/b/c"}},
            {"src/**", {"src/a", "src/b/c"}, {"x.ts"}},
            {"src", {"src/a", "src/b/c"}, {"x.ts"}},
            {"src/", {"src/a", "src/b/c"}, {"x.ts"}},
            {"src/**/c", {"src/c", "src/b/c"}, {"src/a"}},
            {"*.ts", {"x.ts"}, {"src/a.ts"}},
    };
    for (const std::string file : {"src/a", "src/a.ts", "src/c", "src/b/c", "x.ts"}) {
        dir_.write(file, "0");
    }

    int content = 0;
    for (const Case &tested : cases) {
        SCOPED_TRACE(tested.entry);
        remove(".notch");
        writeProject(target("build", "true", inputs("\"" + tested.entry + "\"")));
        EXPECT_EQ(logOf("run build"), "> build: true\n");

        for (const std::string &file : tested.others) {
            dir_.write(file, std::to_string(++content));
            EXPECT_TRUE(isUpToDate("run build")) << file;
        }
        for (const std::string &file : tested.inputs) {
            dir_.write(file, std::to_string(++content));
            EXPECT_FALSE(isUpToDate("run build")) << file;
        }
    }
}

TEST_F(UpToDateEndToEndTest, HiddenAndIgnoredFilesCountAndThoseOfGitAndNotchNever) {
    dir_.write(".gitignore", "ignored\n");
    dir_.write(".git/HEAD", "1");
    dir_.write("sub/.git", "1");

    int content = 0;
    for (const std::string entry : {"*", "**"}) {
        SCOPED_TRACE(entry);
        dir_.write(".env", "1");
        dir_.write("ignored", "1");
        writeProject(target("build", "true", inputs("\"" + entry + "\"")));
        EXPECT_FALSE(isUpToDate("run build"));

        // This changes .notch itself too.
        EXPECT_TRUE(isUpToDate("run build"));
        for (const std::string file : {".git/HEAD", "sub/.git", ".notch/other"}) {
            dir_.write(file, std::to_string(++content));
            EXPECT_TRUE(isUpToDate("run build")) << file;
        }
        for (const std::string file : {".env", "ignored"}) {
            dir_.write(file, std::to_string(++content) + " more");
            EXPECT_FALSE(isUpToDate("run build")) << file;
        }
    }
}

TEST_F(UpToDateEndToEndTest, ExcludingWinsBothBeforeAndAfterTheEntryThatIncludes) {
    dir_.write("src/a", "1");

    int content = 0;
    for (const std::string entries : {"\"src\", \"!src/**/*.md\"", "\"!src/**/*.md\", \"src\""}) {
        dir_.write("src/doc/b.md", std::to_string(++content));
        writeProject(target("build", "true", inputs(entries)));
        remove(".notch");
        EXPECT_FALSE(isUpToDate("run build"));

        dir_.write("src/doc/b.md", std::to_string(++content));
        EXPECT_TRUE(isUpToDate("run build")) << entries;
    }
}

TEST_F(UpToDateEndToEndTest, AnExcludedFolderIsNotRead) {
    dir_.write("src/a", "1");
    const ScopedClosed closed(dir_.mkdir("src/secret"));
    if (!closed.works()) GTEST_SKIP() << "cannot close a folder";

    for (const std::string exclusion : {"!src/secret", "!src/secret/**"}) {
        remove(".notch");
        writeProject(target("build", "true", inputs("\"src/**\", \"" + exclusion + "\"")));
        EXPECT_EQ(logOf("run build"), "> build: true\n");
        EXPECT_EQ(logOf("run build"), "> build: up to date\n");
    }

    writeProject(target("build", "true", inputs("\"src/**\"")));
    const std::string warning = "notch: warning: cannot read input 'src/secret' of target 'build': ";
    EXPECT_TRUE(logOf("run build").starts_with(warning)) << err();
}

TEST_F(UpToDateEndToEndTest, AChangedFileInTheOwnOutputsIsNoInput) {
    dir_.write("src/a", "1");
    writeProject(target("build", "mkdir -p src/made; echo 1 > src/made/b", inputs("\"src/**\"") + outputs("\"src/made\"")));
    EXPECT_FALSE(isUpToDate("run build"));

    dir_.write("src/made/b", "changed by hand");
    dir_.write("src/made/c", "added");

    EXPECT_TRUE(isUpToDate("run build"));
}

TEST_F(UpToDateEndToEndTest, SymlinksCountWithTheirFileAndALoopOfThemEnds) {
    dir_.write("real", "1");
    dir_.mkdir("src");
    std::error_code error;
    std::filesystem::create_symlink(std::filesystem::path("..") / "real", path("src/link"), error);
    if (!error) {
        std::filesystem::create_directory_symlink("..", path("src/parent"), error);
    }
    if (error) GTEST_SKIP() << "cannot create a symlink";

    writeProject(target("build", "true", inputs("\"src/**\"")));
    EXPECT_FALSE(isUpToDate("run build"));
    EXPECT_TRUE(isUpToDate("run build"));

    dir_.write("real", "2");
    EXPECT_FALSE(isUpToDate("run build"));
    EXPECT_TRUE(isUpToDate("run build"));
}

TEST_F(UpToDateEndToEndTest, AnEntryWithoutAMatchGivesAWarningAndTheTargetAlwaysRuns) {
    dir_.write("in", "1");
    const std::string warning = "notch: warning: input 'srv/**' of target 'build' matches no file, so it always runs\n";
    writeProject(
            target("build", "true", inputs("\"in\", \"srv/**\", \"!gone\"")) + target("test", "true", inputs("\"in\"") + needs("\"build\"")));

    EXPECT_EQ(logOf("run test"), warning + "> build: true\n> test: true\n");
    EXPECT_EQ(logOf("run test"), warning + "> build: true\n> test: true\n");

    writeProject(target("build", "true", inputs("\"in\", \"!gone\"")));
    EXPECT_EQ(logOf("run build"), "> build: true\n");
    EXPECT_EQ(logOf("run build"), "> build: up to date\n");
}

TEST_F(UpToDateEndToEndTest, AnInputThatCannotBeReadGivesAWarningAndTheTargetRuns) {
    dir_.write("src/a", "1");
    writeProject(target("build", "true", inputs("\"src\"")));
    EXPECT_FALSE(isUpToDate("run build"));

    const ScopedClosed closed(path("src/a"));
    if (!closed.works()) GTEST_SKIP() << "cannot close a file";

    const std::string expected = "notch: warning: cannot read input 'src/a' of target 'build': Permission denied\n> build: true\n";
    EXPECT_EQ(logOf("run build"), expected);
    EXPECT_EQ(logOf("run build"), expected);
}

// Outside the Project

TEST_F(UpToDateEndToEndTest, AFileInAnotherFolderOfTheWorkspaceCounts) {
    // The Workspace file is only searched for, so it may be broken.
    dir_.write("notch-workspace.toml", "this is no TOML [");
    dir_.write("libs/contracts/src/deep/a", "1");
    dir_.write("libs/contracts/other", "1");
    dir_.write("services/api/notch.toml", projectFile("api", target("build", "true", inputs("\"../../libs/contracts/src/**\""))));
    EXPECT_FALSE(isUpToDate("run build", "services/api"));
    EXPECT_TRUE(isUpToDate("run build", "services/api"));

    dir_.write("libs/contracts/other", "2");
    EXPECT_TRUE(isUpToDate("run build", "services/api"));

    dir_.write("libs/contracts/src/deep/a", "2");
    EXPECT_FALSE(isUpToDate("run build", "services/api"));
    EXPECT_TRUE(isUpToDate("run build", "services/api"));
}

TEST_F(UpToDateEndToEndTest, EntriesMayLeadUpToTheWorkspaceRootAndNoFurther) {
    dir_.write("ws/notch-workspace.toml", "[workspace]\nmembers = [\"app\"]\n");
    dir_.write("ws/lock", "1");
    dir_.write("ws/app/notch.toml", projectFile("app", target("build", "echo > ../made", inputs("\"../lock\"") + outputs("\"../made\""))));
    EXPECT_FALSE(isUpToDate("run build", "ws/app"));
    EXPECT_TRUE(isUpToDate("run build", "ws/app"));

    dir_.write("ws/app/notch.toml", projectFile("app", target("build", "echo > ran", inputs("\"../lock\", \"../../a\"") + outputs("\"../../b\""))));
    const std::string file = (path("ws/app").make_preferred() / "notch.toml").string();
    const std::string rest = "' is outside the workspace root " + path("ws").string() + "\n";
    for (const std::string args : {"run build", "run --force build"}) {
        EXPECT_EQ(runBinary(args, "ws/app"), kExitProject);
        EXPECT_EQ(err(), file + ":6:22: '../../a" + rest + file + ":7:12: '../../b" + rest);
        EXPECT_FALSE(exists("ws/app/ran"));
    }
}

TEST_F(UpToDateEndToEndTest, WithoutAWorkspaceFileOnlyATargetThatLeavesTheProjectIsRefused) {
    dir_.write("app/in", "1");
    dir_.write("lock", "1");
    dir_.write("app/notch.toml", projectFile("app", target("build", "echo > ran", inputs("\"in\", \"../lock\"")) + target("lint", "true", inputs("\"in\"")) +
                                                            target("test", "echo > ran", needs("\"build\""))));

    const std::filesystem::path root = path("app");
    const std::string expected = (root / "notch.toml").string() + ":6:17: '../lock' is outside the project, but there is no notch-workspace.toml in " +
                                 root.string() + " or its parents\n";
    for (const std::string args : {"run build", "run test", "run --force lint build"}) {
        EXPECT_EQ(runBinary(args, "app"), kExitProject) << args;
        EXPECT_EQ(err(), expected) << args;
        EXPECT_FALSE(exists("app/ran")) << args;
    }

    EXPECT_FALSE(isUpToDate("run lint", "app"));
    EXPECT_TRUE(isUpToDate("run lint", "app"));
    EXPECT_EQ(logOf("project", "app"), "");
}

// Shared Outputs

TEST_F(UpToDateEndToEndTest, ATargetWithAnOverlappingOutputMakesTheOtherRunAgain) {
    struct Case {
        std::string build;
        std::string prod;
        std::string prod_step;
        bool prod_has_inputs;
        bool overlaps;
    };
    const std::vector<Case> cases = {
            {"dist", "dist", "true", true, true},
            {"dist", "dist/prod", "true", true, true},
            {"dist/web", "dist", "true", true, true},
            {"dist", "dist", "true", false, true},
            {"dist", "dist", "exit 1", true, true},
            {"dist", "dist2", "true", true, false},
    };
    dir_.write("in", "1");
    for (const Case &tested : cases) {
        SCOPED_TRACE(tested.build + ", " + tested.prod + ", " + tested.prod_step);
        remove(".notch");
        dir_.mkdir(tested.build);
        dir_.mkdir(tested.prod);
        writeProject(
                target("build", "true", inputs("\"in\"") + outputs("\"" + tested.build + "\"")) +
                target("build:prod", tested.prod_step, (tested.prod_has_inputs ? inputs("\"in\"") : "") + outputs("\"" + tested.prod + "\"")));
        EXPECT_FALSE(isUpToDate("run build"));
        EXPECT_TRUE(isUpToDate("run build"));

        EXPECT_EQ(runBinary("run build:prod"), tested.prod_step == "true" ? kExitOk : kExitTargetFailed);

        EXPECT_EQ(isUpToDate("run build"), !tested.overlaps);
    }
}

TEST_F(UpToDateEndToEndTest, OfTwoTargetsThatWroteTheSameOutputAtOnceAtMostOneIsUpToDate) {
    dir_.write("app/in", "1");
    dir_.mkdir("app/dist");
    const auto meet = [](const std::string &own, const std::string &other) {
        return "echo > here." + own + "; n=0; while [ ! -f here." + other + " ] && [ $n -lt 400 ]; do sleep 0.05; n=$((n+1)); done; [ -f here." + other + " ]";
    };
    const std::string more = inputs("\"in\"") + outputs("\"dist\"");
    dir_.write("app/notch.toml", projectFile("app", target("a", meet("a", "b"), more) + target("b", meet("b", "a"), more)));

    logOf("run -j 2 a b", "app");

    // Running one of them would change the answer for the other.
    std::filesystem::copy(path("app"), path("copy"), std::filesystem::copy_options::recursive);
    const int up_to_date = (isUpToDate("run a", "app") ? 1 : 0) + (isUpToDate("run b", "copy") ? 1 : 0);
    EXPECT_LE(up_to_date, 1);
}

TEST_F(UpToDateEndToEndTest, WhatRanOnAnOverwrittenOutputRunsAgain) {
    dir_.write("src", "1");
    dir_.mkdir("dist");
    writeProject(
            target("build", "echo dev > dist/a", inputs("\"src\"") + outputs("\"dist/a\"")) +
            target("build:prod", "echo prod > dist/a", inputs("\"src\"") + outputs("\"dist/a\"")) +
            target("test", "cat dist/a", inputs("\"src\"") + needs("\"build\"")));

    logOf("run build build:prod test");
    EXPECT_EQ(out(), "prod\n");

    logOf("run test");
    EXPECT_EQ(out(), "dev\n");
    EXPECT_EQ(logOf("run test"), "> build: up to date\n> test: up to date\n");
}

// Storage

TEST_F(UpToDateEndToEndTest, GitShowsNothingNew) {
    const TestRepository repository;
    const std::filesystem::path root = repository.dir().path();
    repository.dir().write("in", "1");
    repository.dir().write("notch.toml", projectFile("demo", target("build", "true", inputs("\"in\""))));
    repository.git({"add", "."});
    repository.commit("feat: start");

    EXPECT_FALSE(isUpToDate("run build", root));

    EXPECT_TRUE(std::filesystem::exists(root / ".notch"));
    EXPECT_EQ(repository.git({"status", "--porcelain"}), "");
    EXPECT_TRUE(isUpToDate("run build", root));
}

TEST_F(UpToDateEndToEndTest, ADamagedOrDeletedFingerprintMakesTheTargetRunWithoutAMessage) {
    dir_.write("in", "1");
    writeProject(target("build", "true", inputs("\"in\"")));
    logOf("run build");

    std::filesystem::path stored;
    for (const std::filesystem::directory_entry &entry : std::filesystem::directory_iterator(path(".notch"))) {
        if (entry.path().filename() != ".gitignore") {
            stored = entry.path();
        }
    }
    ASSERT_FALSE(stored.empty());
    const std::string good = readFile(stored);

    for (const std::string &bad : {std::string(), good.substr(0, good.size() / 2), std::string("\0\xff\x80 random \n\x01", 13)}) {
        std::ofstream(stored, std::ios::binary) << bad;

        EXPECT_EQ(logOf("run build"), "> build: true\n");
        EXPECT_EQ(logOf("run build"), "> build: up to date\n");
    }

    remove(".notch");
    EXPECT_EQ(logOf("run build"), "> build: true\n");
    EXPECT_EQ(logOf("run build"), "> build: up to date\n");
}

TEST_F(UpToDateEndToEndTest, WhenNothingCanBeStoredTheRunWarnsAndExits0) {
    dir_.write("in", "1");
    dir_.write(".notch", "a file, so no folder can be made");
    writeProject(target("build", "true", inputs("\"in\"")));
    const std::string start = "> build: true\nnotch: warning: cannot update " + path(".notch").string();

    for (int run = 0; run < 2; ++run) {
        const std::string text = logOf("run build");

        EXPECT_TRUE(text.starts_with(start)) << text;
        EXPECT_EQ(std::count(text.begin(), text.end(), '\n'), 2) << text;
    }
}

TEST_F(UpToDateEndToEndTest, AFailureCountsAlsoWhenTheStoredFingerprintCannotBeRemoved) {
#ifdef _WIN32
    GTEST_SKIP() << "permissions of a folder don't stop removing on Windows";
#else
    dir_.write("in", "ok");
    writeProject(target("build", "grep -q ok in", inputs("\"in\"")));
    logOf("run build");
    std::filesystem::permissions(path(".notch"), std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec);
    const bool is_writable = std::ofstream(path(".notch/probe")).is_open();
    const std::string warning = "notch: warning: cannot update " + path(".notch").string();

    dir_.write("in", "bad");
    const int code = runBinary("run build");
    const std::string failure = err();
    dir_.write("in", "ok");
    const std::string again = logOf("run build");
    std::filesystem::permissions(path(".notch"), std::filesystem::perms::owner_all);
    if (is_writable) GTEST_SKIP() << "root can write everywhere";

    EXPECT_EQ(code, kExitTargetFailed);
    EXPECT_NE(failure.find(warning), std::string::npos) << failure;
    EXPECT_NE(again.find("> build: grep -q ok in\n"), std::string::npos) << again;
#endif
}

TEST_F(UpToDateEndToEndTest, NamesThatAreNoFileNamesOnWindowsWork) {
    dir_.write("in", "1");
    writeProject(target("test:unit", "true", inputs("\"in\"")) + target("con", "true", inputs("\"in\"")));

    EXPECT_EQ(logOf("run test:unit con"), "> test:unit: true\n> con: true\n");
    EXPECT_EQ(logOf("run test:unit con"), "> test:unit: up to date\n> con: up to date\n");
}

// --force and other options

TEST_F(UpToDateEndToEndTest, ForceRunsTheNamedTargetsAndTheirDependenciesAndStoresThem) {
    dir_.write("in", "1");
    writeProject(target("build", "true", inputs("\"in\"")) + target("test", "echo", inputs("\"in\"") + needs("\"build\"")));
    logOf("run test");

    for (const std::string args : {"run --force test", "run test --force", "run -j 4 --force test"}) {
        EXPECT_EQ(logOf(args), "> build: true\n> test: echo\n") << args;
        EXPECT_EQ(logOf("run test"), "> build: up to date\n> test: up to date\n") << args;
    }

    EXPECT_EQ(logOf("run test -- --force"), "> build: up to date\n> test: echo --force\n");
}

TEST_F(UpToDateEndToEndTest, ForceGivenTwiceIsAUsageError) {
    dir_.write("in", "1");
    writeProject(target("build", "echo > ran", inputs("\"in\"")));

    EXPECT_EQ(runBinary("run --force --force build"), kExitUsage);
    EXPECT_TRUE(err().starts_with("notch: --force given more than once\n")) << err();
    EXPECT_FALSE(exists("ran"));

    EXPECT_EQ(runBinary("--help"), kExitOk);
    EXPECT_NE(out().find("[--force]"), std::string::npos) << out();
    EXPECT_NE(out().find("--force also runs targets that are up to date"), std::string::npos) << out();
}

TEST_F(UpToDateEndToEndTest, WithEveryNumberOfJobsUpToDateTargetsHaveALineInRunOrderAndTheOthersRunInOrder) {
    dir_.write("in", "1");
    dir_.write("in_b", "1");
    const std::string in = inputs("\"in\"");
    writeProject(
            target("a", "true", in) + target("b", "sleep 0.1; echo > made", inputs("\"in_b\"") + needs("\"a\"")) +
            target("c", "[ -f made ]", in + needs("\"b\"")) + target("d", "true", in));
    logOf("run c d");

    int content = 1;
    for (const std::string &jobs : kEveryJobs) {
        SCOPED_TRACE(jobs);
        EXPECT_EQ(logOf("run " + jobs + "c d"), "> a: up to date\n> b: up to date\n> c: up to date\n> d: up to date\n");

        remove("made");
        dir_.write("in_b", std::to_string(++content));
        EXPECT_EQ(logOf("run " + jobs + "c"), "> a: up to date\n> b: sleep 0.1; echo > made\n> c: [ -f made ]\n");
    }
}

TEST_F(UpToDateEndToEndTest, InAParallelListOnlyTheTargetsThatAreNotUpToDateStart) {
    dir_.write("in", "1");
    dir_.write("in_b", "1");
    writeProject(
            target("a", "echo a >> ran", inputs("\"in\"")) + target("b", "echo b >> ran", inputs("\"in_b\"")) +
            target("c", "echo c >> ran", inputs("\"in\"")) + parallel("dev", "\"a\", \"b\", \"c\""));
    logOf("run dev");

    int content = 1;
    for (const std::string &jobs : kEveryJobs) {
        SCOPED_TRACE(jobs);
        remove("ran");
        dir_.write("in_b", std::to_string(++content));

        EXPECT_EQ(logOf("run " + jobs + "dev"), "> a: up to date\n> c: up to date\n> b: echo b >> ran\n");
        EXPECT_EQ(read("ran"), "b\n");
        EXPECT_EQ(logOf("run " + jobs + "dev"), "> a: up to date\n> b: up to date\n> c: up to date\n");
    }
}

TEST_F(UpToDateEndToEndTest, KeepGoingCountsAnUpToDateTargetAsSucceeded) {
    dir_.write("in", "1");
    writeProject(target("a", "true", inputs("\"in\"")) + target("b", "echo > made", needs("\"a\"")) + target("bad", "exit 3"));
    logOf("run a");

    for (const std::string &jobs : kEveryJobs) {
        SCOPED_TRACE(jobs);
        remove("made");

        EXPECT_EQ(runBinary("run --keep-going " + jobs + "b bad"), kExitTargetFailed);
        EXPECT_TRUE(err().starts_with("> a: up to date\n")) << err();
        EXPECT_TRUE(err().ends_with("notch: failed: 'bad'\n")) << err();
        EXPECT_EQ(err().find("skipped"), std::string::npos) << err();
        EXPECT_TRUE(exists("made"));
    }
}

TEST_F(UpToDateEndToEndTest, ARunThatUsesTheWorkspaceQualifiesTheNamesInEveryLine) {
    dir_.write("notch-workspace.toml", "[workspace]\nmembers = [\"app\", \"core\"]\n");
    dir_.write("core/in", "1");
    dir_.write("core/notch.toml", projectFile("core", target("build", "true", inputs("\"in\""))));
    dir_.write("app/notch.toml", projectFile("app", target("build", "true", inputs("\"gone\""))));
    const std::string warning = "notch: warning: input 'gone' of target 'app/build' matches no file, so it always runs\n";
    logOf("run --all build");

    EXPECT_EQ(logOf("run --all build"), warning + "> app/build: true\n> core/build: up to date\n");

    const ScopedClosed closed(path("core/in"));
    if (!closed.works()) return;

    EXPECT_EQ(logOf("run core/build"), "notch: warning: cannot read input 'in' of target 'core/build': Permission denied\n> core/build: true\n");
}

// Project file

TEST_F(UpToDateEndToEndTest, ProblemsInTheProjectFileHaveTheirPositionAndExit3) {
    writeProject(target("build", "echo > ran", inputs("\"src**\"") + "inputs_env = [\"1X\"]\n" + outputs("\".\"")));

    EXPECT_EQ(runBinary("run build"), kExitProject);

    const std::string file = path("notch.toml").string();
    EXPECT_EQ(err(), file + ":6:11: invalid input 'src**': '**' must be a whole folder name\n" +
                             file + ":7:15: invalid environment variable name '1X'\n" +
                             file + ":8:12: invalid output '.': it holds the whole project\n");
    EXPECT_FALSE(exists("ran"));
}

#ifndef _WIN32
// Services, on Unix, where a Step that goes on can be stopped without a console

// The table of a Service that creates <name>.up and goes on until it is stopped.
std::string service(const std::string &name, const std::string &more = "") {
    return target(name, "echo > " + name + ".up; n=0; while [ $n -lt 1200 ]; do sleep 0.05; n=$((n+1)); done",
                  "ready = \"test -f " + name + ".up\"\n" + more);
}

TEST_F(UpToDateEndToEndTest, WhatDependsOnAServiceRunsEveryTime) {
    dir_.write("in", "1");
    const std::string in = inputs("\"in\"");
    writeProject(
            service("mail") + target("lint", "true", in) + target("seed", "true", in + needs("\"mail\"")) +
            target("test", "true", in + needs("\"seed\"")));
    logOf("run lint test");

    for (const std::string &jobs : kEveryJobs) {
        SCOPED_TRACE(jobs);
        const std::string log = logOf("run " + jobs + "lint test");

        EXPECT_TRUE(log.starts_with("> lint: up to date\n> mail: ")) << log;
        EXPECT_TRUE(log.ends_with("\n> seed: true\n> test: true\n")) << log;
    }
}

TEST_F(UpToDateEndToEndTest, ATargetWhoseOutputsARunningServiceMayWriteRunsAgain) {
    dir_.write("in", "1");
    dir_.mkdir("dist/web");
    dir_.mkdir("other");
    for (const bool overlaps : {true, false}) {
        writeProject(
                service("watch", outputs(overlaps ? "\"dist\"" : "\"other\"")) + target("seed", "true", needs("\"watch\"")) +
                target("build", "true", inputs("\"in\"") + outputs("\"dist/web\"")));

        // In the first run, build ends while the Service runs, and in the second one before that.
        for (const std::string targets : {"seed build", "build seed"}) {
            for (const std::string &jobs : kEveryJobs) {
                SCOPED_TRACE((overlaps ? "overlapping, " : "separate, ") + jobs + targets);
                remove(".notch");
                logOf("run " + jobs + targets);

                EXPECT_EQ(isUpToDate("run build"), !overlaps);
            }
        }
    }
}

// Ctrl-C, on Unix

TEST_F(UpToDateEndToEndTest, AfterCtrlCTheTargetRunsAlsoWithTheInputsOfAnEarlierSuccess) {
    struct Case {
        std::string args;
        std::string on_interrupt;  // what the Step does then
        int exit_code;
    };
    const std::string dies = "trap - INT; kill -INT $$";
    const std::vector<Case> cases = {
            {"run a", dies, kExitInterrupted},
            {"run -j 2 a", dies, kExitInterrupted},
            {"run dev", dies, kExitInterrupted},
            // Without -j, only the exit code of the Step counts for the run.
            {"run a", "exit 0", kExitOk},
            {"run --keep-going a", "exit 0", kExitInterrupted},
            {"run -j 2 a", "exit 0", kExitInterrupted},
            {"run dev", "exit 0", kExitInterrupted},
    };
    for (const Case &tested : cases) {
        // Those of the success before the Ctrl-C, and those of the run that got it.
        for (const std::string later : {"1", "2"}) {
            SCOPED_TRACE(tested.args + ", " + tested.on_interrupt + ", " + later);
            remove(".notch");
            remove("ready");
            dir_.write("in", "1");
            writeProject(
                    // Starts no program while it waits: bash 3.2, the sh of macOS, loses a SIGINT
                    // that comes just as a program it waited for ended.
                    target("a",
                           "if [ -f slow ]; then trap \"" + tested.on_interrupt + "\" INT; echo > ready; while :; do :; done; fi",
                           inputs("\"in\"")) +
                    parallel("dev", "\"a\""));
            logOf(tested.args);
            ASSERT_EQ(logOf(tested.args), "> a: up to date\n");

            dir_.write("in", "2");
            dir_.write("slow", "");
            {
                const std::string line = "exec \"" + std::string(NOTCH_BINARY) + "\" " + tested.args + " > \"" + log("out") + "\" 2> \"" + log("err") + "\" < /dev/null";
                RunningNotch notch(line, dir_.path(), RunningNotch::Group::kOwn);
                ASSERT_TRUE(eventually([&] { return exists("ready"); })) << err();

                notch.sendToGroup(SIGINT);

                EXPECT_EQ(notch.wait(), tested.exit_code) << err();
            }
            remove("slow");
            dir_.write("in", later);

            EXPECT_EQ(logOf(tested.args).find("up to date"), std::string::npos) << err();
            EXPECT_EQ(logOf(tested.args), "> a: up to date\n");
        }
    }
}
#endif

}  // namespace
}  // namespace notch
