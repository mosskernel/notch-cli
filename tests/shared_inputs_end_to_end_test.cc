// End-to-end tests of Shared Inputs, through the notch binary on real folders. The Steps
// use sh syntax, so nothing runs here when the Shell is cmd.exe.

#include <cstddef>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "end_to_end_test_support.h"
#include "notch/cli.h"
#include "test_support.h"

namespace notch {
namespace {

// The line of a table with inputs. entries is the list as TOML. In front of the Targets in
// projectFile, it gives the Project Shared Inputs, whose first entry is at 4:11.
std::string inputs(const std::string &entries) {
    return "inputs = [" + entries + "]\n";
}

std::string outputs(const std::string &entries) {
    return "outputs = [" + entries + "]\n";
}

// The table of a Target that does nothing, with these inputs. After Shared Inputs, the
// first entry of the first one is at 7:11.
std::string reader(const std::string &name, const std::string &entries) {
    return target(name, "true", inputs(entries));
}

// The options for a run without Jobs, with one and with several.
const std::vector<std::string> kEveryJobs = {"", "-j 1 ", "-j 4 "};

const std::string kUnmatchedGone = "warning: input 'gone/**' of project 'app' matches no file, so targets that use it always run";

// Takes all permissions from a folder for as long as it lives.
class ScopedClosedFolder {
public:
    explicit ScopedClosedFolder(std::filesystem::path path)
        : path_(std::move(path)) {
        std::filesystem::permissions(path_, std::filesystem::perms::none);
    }

    ScopedClosedFolder(const ScopedClosedFolder &) = delete;
    ScopedClosedFolder &operator=(const ScopedClosedFolder &) = delete;

    ~ScopedClosedFolder() {
        std::error_code error;
        std::filesystem::permissions(path_, std::filesystem::perms::owner_all, error);
    }

    // Whether that keeps the tests out. It doesn't as root, and on Windows.
    bool works() const {
        std::error_code error;
        const std::filesystem::directory_iterator entry(path_, error);
        return static_cast<bool>(error);
    }

private:
    std::filesystem::path path_;
};

// Projects are in folders of their own, so that no pattern finds the output of notch.
class SharedInputsEndToEndTest : public EndToEndTest {
protected:
    // Writes the Project file of the Project in folder, which has the name of that folder.
    // more is what follows its version.
    void writeProjectIn(const std::filesystem::path &folder, const std::string &more) const {
        dir_.write(folder / "notch.toml", projectFile(folder.filename().string(), more));
    }

    void writeWorkspace(const std::string &members) const { dir_.write("notch-workspace.toml", "[workspace]\nmembers = [" + members + "]\n"); }

    // Writes the Projects of the example in spec 0016, with Steps that do nothing.
    void writeExample() const {
        writeWorkspace("\"apps/*\", \"libs/*\"");
        writeProjectIn("libs/contracts", inputs(R"("**", "!node_modules", "../../package-lock.json", "../../tsconfig.base.json")") +
                                                 reader("test", R"("@contracts")"));
        writeProjectIn("apps/server", inputs(R"("**", "!node_modules", "@contracts", "!../../libs/**/*.spec.ts")") +
                                              target("build", "mkdir -p ../../dist/apps/server", inputs(R"("@server", "!**/*.spec.ts")") + outputs(R"("../../dist/apps/server")")) +
                                              reader("test", R"("@server")") +
                                              reader("lint", R"("@server", "!../../libs", "../../eslint.config.mjs")") +
                                              target("serve", "true", needs("\"build\"")));
        for (const std::string name : {"package-lock.json", "tsconfig.base.json", "eslint.config.mjs", "libs/contracts/src/a.ts", "libs/contracts/src/a.spec.ts",
                                       "libs/contracts/node_modules/x.ts", "apps/server/src/a.ts", "apps/server/src/a.spec.ts", "apps/server/node_modules/x.ts"}) {
            dir_.write(name, "1");
        }
    }

    // Runs notch with args in folder, expects it to succeed, and returns the Targets that
    // ran, in order: all of the run but those that were up to date.
    Lines ranBy(const std::string &args, const std::filesystem::path &folder = "app") const {
        EXPECT_EQ(runBinary(args, folder), kExitOk) << args << '\n'
                                                    << err();

        const Lines lines = linesAfter(err(), "> ");
        EXPECT_FALSE(lines.empty()) << args;

        Lines ran;
        for (const std::string &line : lines) {
            if (!line.ends_with(": up to date")) {
                ran.push_back(line.substr(0, line.find(':')));
            }
        }

        return ran;
    }

    // The path of a Project file as notch writes it.
    std::string projectFileIn(const std::filesystem::path &folder) const {
        return ((dir_.path() / folder).make_preferred() / "notch.toml").string();
    }
};

const Lines kNone = {};

// Shared Inputs in one Project, without a Workspace file and below a broken one

class OneProjectSharedInputsEndToEndTest : public SharedInputsEndToEndTest, public ::testing::WithParamInterface<bool> {
protected:
    void SetUp() override {
        SharedInputsEndToEndTest::SetUp();
        if (GetParam()) {
            dir_.write("notch-workspace.toml", "this is no TOML [");
        }
    }
};

INSTANTIATE_TEST_SUITE_P(Workspace, OneProjectSharedInputsEndToEndTest, ::testing::Bool(),
                         [](const ::testing::TestParamInfo<bool> &workspace) { return workspace.param ? "Broken" : "None"; });

TEST_P(OneProjectSharedInputsEndToEndTest, ATargetIsUpToDateUntilAFileIsChangedAddedOrRemoved) {
    dir_.write("app/src/a", "1");
    writeProjectIn("app", inputs(R"("src/**")") + reader("build", R"("@app")"));
    EXPECT_EQ(ranBy("run build"), Lines{"build"});
    EXPECT_EQ(ranBy("run build"), kNone);

    dir_.write("app/src/a", "2");
    EXPECT_EQ(ranBy("run build"), Lines{"build"});
    EXPECT_EQ(ranBy("run build"), kNone);

    dir_.write("app/src/sub/b", "1");
    EXPECT_EQ(ranBy("run build"), Lines{"build"});
    EXPECT_EQ(ranBy("run build"), kNone);

    std::filesystem::remove(dir_.path() / "app/src/sub/b");
    EXPECT_EQ(ranBy("run build"), Lines{"build"});
    EXPECT_EQ(ranBy("run build"), kNone);
}

TEST_P(OneProjectSharedInputsEndToEndTest, ATargetCanExcludeSomeOfTheFiles) {
    dir_.write("app/a.ts", "1");
    dir_.write("app/a.spec.ts", "1");
    writeProjectIn("app", inputs(R"("**")") + reader("build", R"("@app", "!**/*.spec.ts")"));
    EXPECT_EQ(ranBy("run build"), Lines{"build"});

    dir_.write("app/a.spec.ts", "2");
    EXPECT_EQ(ranBy("run build"), kNone);

    dir_.write("app/a.ts", "2");
    EXPECT_EQ(ranBy("run build"), Lines{"build"});
}

TEST_P(OneProjectSharedInputsEndToEndTest, AFileThatOneTargetAddsMakesOnlyThatOneRun) {
    dir_.write("app/src/a", "1");
    dir_.write("app/extra.txt", "1");
    writeProjectIn("app", inputs(R"("src/**")") + reader("build", R"("@app", "extra.txt")") + reader("test", R"("@app")"));
    EXPECT_EQ(ranBy("run build test"), (Lines{"build", "test"}));

    dir_.write("app/extra.txt", "2");

    EXPECT_EQ(ranBy("run build test"), Lines{"build"});
}

TEST_P(OneProjectSharedInputsEndToEndTest, ATargetCanAddBackAFileThatTheSharedInputsExclude) {
    dir_.write("app/a", "1");
    dir_.write("app/made/kept", "1");
    dir_.write("app/made/other", "1");
    writeProjectIn("app", inputs(R"("**", "!made")") + reader("build", R"("@app", "made/kept")") + reader("test", R"("@app")"));
    EXPECT_EQ(ranBy("run build test"), (Lines{"build", "test"}));

    dir_.write("app/made/kept", "2");
    EXPECT_EQ(ranBy("run build test"), Lines{"build"});

    dir_.write("app/made/other", "2");
    EXPECT_EQ(ranBy("run build test"), kNone);
}

TEST_P(OneProjectSharedInputsEndToEndTest, ATargetWithoutInputsRunsEveryTime) {
    dir_.write("app/src/a", "1");
    writeProjectIn("app", inputs(R"("src/**")") + target("serve", "true") + reader("build", R"("@app")"));
    EXPECT_EQ(ranBy("run serve build"), (Lines{"serve", "build"}));

    EXPECT_EQ(ranBy("run serve build"), Lines{"serve"});
    EXPECT_EQ(ranBy("run serve build"), Lines{"serve"});
}

TEST_P(OneProjectSharedInputsEndToEndTest, OnlyTheOwnOutputsOfATargetAreNoInputs) {
    dir_.write("app/a", "1");
    writeProjectIn("app", inputs(R"("**")") + target("build", "mkdir -p dist; echo 1 > dist/made", inputs(R"("@app")") + outputs(R"("dist")")) +
                                  reader("test", R"("@app")"));
    EXPECT_EQ(ranBy("run build test"), (Lines{"build", "test"}));
    EXPECT_EQ(ranBy("run build test"), kNone);

    dir_.write("app/dist/made", "changed by hand");

    EXPECT_EQ(ranBy("run build test"), Lines{"test"});
}

TEST_P(OneProjectSharedInputsEndToEndTest, MovingEntriesToTheProjectLeavesTheTargetUpToDate) {
    dir_.write("app/src/a", "1");
    dir_.write("app/src/a.spec", "1");
    dir_.write("app/extra.txt", "1");
    writeProjectIn("app", reader("build", R"("src/**", "!**/*.spec", "extra.txt")"));
    EXPECT_EQ(ranBy("run build"), Lines{"build"});

    writeProjectIn("app", inputs(R"("src/**", "!**/*.spec")") + reader("build", R"("@app", "extra.txt")"));
    EXPECT_EQ(ranBy("run build"), kNone);

    // The files are really looked at.
    writeProjectIn("app", inputs(R"("src/**")") + reader("build", R"("@app", "extra.txt")"));
    EXPECT_EQ(ranBy("run build"), Lines{"build"});
}

// Other Projects

TEST_F(SharedInputsEndToEndTest, TheProjectsOfTheExampleRunWhatTheSpecSays) {
    writeExample();
    const std::string all = "run build test lint serve";
    EXPECT_EQ(ranBy(all, "apps/server"), (Lines{"server/build", "server/test", "server/lint", "server/serve"}));
    EXPECT_EQ(ranBy(all, "apps/server"), Lines{"server/serve"});

    dir_.write("apps/server/src/a.spec.ts", "2");
    EXPECT_EQ(ranBy(all, "apps/server"), (Lines{"server/test", "server/lint", "server/serve"}));

    dir_.write("libs/contracts/src/a.ts", "2");
    EXPECT_EQ(ranBy(all, "apps/server"), (Lines{"server/build", "server/test", "server/serve"}));

    dir_.write("libs/contracts/src/a.spec.ts", "2");
    EXPECT_EQ(ranBy(all, "apps/server"), Lines{"server/serve"});

    // What both lists exclude, and what only one of them names.
    dir_.write("libs/contracts/node_modules/x.ts", "2");
    dir_.write("apps/server/node_modules/x.ts", "2");
    EXPECT_EQ(ranBy(all, "apps/server"), Lines{"server/serve"});

    dir_.write("package-lock.json", "2");
    EXPECT_EQ(ranBy(all, "apps/server"), (Lines{"server/build", "server/test", "server/lint", "server/serve"}));
}

TEST_F(SharedInputsEndToEndTest, AChangedFileOfAnIncludedProjectCountsDirectlyAndThroughAThirdProject) {
    writeWorkspace("\"contracts\", \"client\", \"server\"");
    dir_.write("contracts/src/a", "1");
    writeProjectIn("contracts", inputs(R"("src/**")"));
    writeProjectIn("client", inputs(R"("@contracts")"));
    writeProjectIn("server", inputs(R"("@contracts")") + reader("build", R"("@server")") + reader("test", R"("@client")") + reader("lint", R"("@contracts")"));
    const Lines all = {"server/build", "server/test", "server/lint"};
    EXPECT_EQ(ranBy("run build test lint", "server"), all);
    EXPECT_EQ(ranBy("run build test lint", "server"), kNone);

    dir_.write("contracts/src/a", "2");

    EXPECT_EQ(ranBy("run build test lint", "server"), all);
}

TEST_F(SharedInputsEndToEndTest, EntriesFindTheFilesOfTheProjectThatListsThem) {
    writeWorkspace("\"contracts\", \"server\"");
    dir_.write("contracts/src/a", "1");
    dir_.write("server/src/a", "1");
    writeProjectIn("contracts", inputs(R"("src/a")"));
    writeProjectIn("server", reader("build", R"("@contracts")"));
    EXPECT_EQ(ranBy("run build", "server"), Lines{"server/build"});

    dir_.write("server/src/a", "2");
    EXPECT_EQ(ranBy("run build", "server"), kNone);

    dir_.write("contracts/src/a", "2");
    EXPECT_EQ(ranBy("run build", "server"), Lines{"server/build"});
}

TEST_F(SharedInputsEndToEndTest, AnExclusionInAListLeavesTheIncludedProjectItselfAlone) {
    writeExample();
    const std::string all = "run server/test contracts/test";
    EXPECT_EQ(ranBy(all, "."), (Lines{"server/test", "contracts/test"}));

    dir_.write("libs/contracts/src/a.spec.ts", "2");

    EXPECT_EQ(ranBy(all, "."), Lines{"contracts/test"});
}

TEST_F(SharedInputsEndToEndTest, AnExclusionIsRelativeToTheProjectOfTheTarget) {
    writeWorkspace("\"contracts\", \"server\"");
    dir_.write("contracts/a.spec.ts", "1");
    dir_.write("server/a.spec.ts", "1");
    dir_.write("server/a.ts", "1");
    writeProjectIn("contracts", inputs(R"("**")"));
    writeProjectIn("server", inputs(R"("**", "@contracts")") + reader("build", R"("@server", "!**/*.spec.ts")"));
    EXPECT_EQ(ranBy("run build", "server"), Lines{"server/build"});

    dir_.write("server/a.spec.ts", "2");
    EXPECT_EQ(ranBy("run build", "server"), kNone);

    dir_.write("contracts/a.spec.ts", "2");
    EXPECT_EQ(ranBy("run build", "server"), Lines{"server/build"});
}

TEST_F(SharedInputsEndToEndTest, AProjectThatTwoOthersIncludeCountsOnceAndAsEachOfThemHasIt) {
    writeWorkspace("\"core\", \"left\", \"right\", \"app\"");
    dir_.write("core/a", "1");
    dir_.write("core/b", "1");
    writeProjectIn("core", inputs(R"("a", "b")"));
    writeProjectIn("left", inputs(R"("@core", "!../core/b")"));
    writeProjectIn("right", inputs(R"("@core")"));
    writeProjectIn("app", reader("build", R"("@left", "@right")") + reader("test", R"("@left")"));
    EXPECT_EQ(ranBy("run build test"), (Lines{"app/build", "app/test"}));

    // Only right brings in core/b.
    dir_.write("core/b", "2");
    EXPECT_EQ(ranBy("run build test"), Lines{"app/build"});

    // One of the ways gives the same files as both.
    writeProjectIn("app", reader("build", R"("@right")"));
    EXPECT_EQ(ranBy("run build"), kNone);
}

TEST_F(SharedInputsEndToEndTest, NoTargetOfAnIncludedProjectRuns) {
    writeExample();

    for (const std::string &jobs : kEveryJobs) {
        EXPECT_EQ(runBinary("run --force " + jobs + "test", "apps/server"), kExitOk) << err();
        EXPECT_EQ(echoedNames(), Lines{"server/test"}) << jobs;
    }
}

TEST_F(SharedInputsEndToEndTest, ReachingAnotherProjectNeedsAWorkspaceFileWithTheCurrentProject) {
    dir_.write("contracts/a", "1");
    writeProjectIn("contracts", inputs(R"("a")"));
    writeProjectIn("server", inputs(R"("@contracts")") + target("before", "echo > ran") + target("build", "echo > ran", inputs(R"("@server")")));
    const std::filesystem::path root = dir_.path() / "server";

    EXPECT_EQ(runBinary("run before build", "server"), kExitProject);
    EXPECT_EQ(err(), "notch: target 'build' takes the inputs of project 'contracts', but no notch-workspace.toml was found in " + root.string() + " or its parents\n");
    EXPECT_FALSE(exists("server/ran"));

    writeWorkspace("\"contracts\"");
    EXPECT_EQ(runBinary("run before build", "server"), kExitProject);
    EXPECT_EQ(err(), "notch: " + projectFileIn("server") + " is not a member of " + (dir_.path() / "notch-workspace.toml").string() + "\n");
    EXPECT_FALSE(exists("server/ran"));

    writeWorkspace("\"contracts\", \"server\"");
    EXPECT_EQ(ranBy("run before build", "server"), (Lines{"server/before", "server/build"}));
}

TEST_F(SharedInputsEndToEndTest, ATargetThatReachesNoOtherProjectNeedsNoWorkspaceFile) {
    dir_.write("app/a", "1");
    writeProjectIn("app", inputs(R"("a")") + reader("build", R"("@app")") + reader("test", R"("@contracts")"));

    EXPECT_EQ(ranBy("run build"), Lines{"build"});
    EXPECT_EQ(ranBy("run build"), kNone);
    EXPECT_EQ(runBinary("run test", "app"), kExitProject);
}

// Paths

TEST_F(SharedInputsEndToEndTest, ADotMakesAnEntryWithAnAtSignAPath) {
    dir_.write("app/@file", "1");
    dir_.write("app/other", "1");
    writeProjectIn("app", inputs(R"("./@file", "other")") + reader("build", R"("@app")") + reader("test", R"("@app", "!./@file")") + reader("lint", R"("./@file")"));
    EXPECT_EQ(ranBy("run build test lint"), (Lines{"build", "test", "lint"}));

    dir_.write("app/@file", "2");

    EXPECT_EQ(ranBy("run build test lint"), (Lines{"build", "lint"}));
}

TEST_F(SharedInputsEndToEndTest, AnEntryAboveTheWorkspaceRootIsAProblemOnceWhenTheRunReachesIt) {
    dir_.write("ws/notch-workspace.toml", "[workspace]\nmembers = [\"app\", \"core\"]\n");
    dir_.write("ws/app/a", "1");
    writeProjectIn("ws/core", inputs(R"("../../above")"));
    writeProjectIn("ws/app", inputs(R"("a", "@core")") + target("build", "echo > ran", inputs(R"("@app")")) + target("test", "echo > ran", inputs(R"("@app", "@core")")) +
                                     reader("lint", R"("a")"));

    EXPECT_EQ(runBinary("run build test", "ws/app"), kExitProject);
    EXPECT_EQ(err(), projectFileIn("ws/core") + ":4:11: '../../above' is outside the workspace root " + (dir_.path() / "ws").string() + "\n");
    EXPECT_FALSE(exists("ws/app/ran"));

    EXPECT_EQ(ranBy("run lint", "ws/app"), Lines{"lint"});
}

TEST_F(SharedInputsEndToEndTest, AClosedFolderThatIsExcludedGivesNoWarning) {
    dir_.write("app/a", "1");
    const ScopedClosedFolder closed(dir_.mkdir("app/secret"));
    if (!closed.works()) GTEST_SKIP() << "cannot close a folder";

    writeProjectIn("app", inputs(R"("**", "!secret")") + reader("build", R"("@app")"));
    EXPECT_EQ(ranBy("run --force build"), Lines{"build"});
    EXPECT_EQ(notices(), kNone);
    EXPECT_EQ(ranBy("run build"), kNone);

    writeProjectIn("app", inputs(R"("**")") + reader("build", R"("@app", "!secret")") + reader("test", R"("@app")"));
    EXPECT_EQ(ranBy("run --force build"), Lines{"build"});
    EXPECT_EQ(notices(), kNone);
    EXPECT_EQ(ranBy("run build"), kNone);

    // A Target that doesn't exclude it does notice.
    EXPECT_EQ(ranBy("run test"), Lines{"test"});
    EXPECT_EQ(notices(), Lines{"warning: cannot read input 'secret' of target 'test': Permission denied"});
}

// Warnings

TEST_F(SharedInputsEndToEndTest, AnEntryWithoutAMatchGivesOneWarningInARunAndItsTargetsAlwaysRun) {
    dir_.write("app/a", "1");
    writeProjectIn("app", inputs(R"("a", "gone/**")") + reader("build", R"("@app")") + reader("test", R"("@app")"));

    for (const std::string &jobs : kEveryJobs) {
        for (int run = 0; run < 2; ++run) {
            EXPECT_EQ(ranBy("run " + jobs + "build test"), (Lines{"build", "test"})) << jobs;
            EXPECT_EQ(notices(), Lines{kUnmatchedGone}) << jobs;
        }
    }
}

TEST_F(SharedInputsEndToEndTest, ExcludingAllThatAnEntryFindsGivesNoWarning) {
    dir_.write("app/a", "1");
    dir_.write("app/e2e/b.spec.ts", "1");
    writeProjectIn("app", inputs(R"("a", "e2e/**/*.spec.ts")") + reader("build", R"("@app", "!**/*.spec.ts")"));

    EXPECT_EQ(ranBy("run build"), Lines{"build"});
    EXPECT_EQ(notices(), kNone);
    EXPECT_EQ(ranBy("run build"), kNone);
}

TEST_F(SharedInputsEndToEndTest, AnEntryWithoutAMatchInAFolderThatATargetExcludesIsNoProblemForThatTarget) {
    dir_.write("app/a", "1");
    writeProjectIn("app", inputs(R"("a", "gone/**")") + reader("build", R"("@app", "!gone")") + reader("test", R"("@app")"));

    for (const bool folder_exists : {false, true}) {
        SCOPED_TRACE(folder_exists);
        if (folder_exists) {
            dir_.mkdir("app/gone");
        }

        EXPECT_EQ(ranBy("run --force build"), Lines{"build"});
        EXPECT_EQ(notices(), kNone);
        EXPECT_EQ(ranBy("run build"), kNone);

        EXPECT_EQ(ranBy("run build test"), Lines{"test"});
        EXPECT_EQ(notices(), Lines{kUnmatchedGone});
    }
}

TEST_F(SharedInputsEndToEndTest, ExcludingAFileDoesNotHideThatAnEntryMatchesNothing) {
    dir_.write("app/src/a", "1");
    dir_.write("app/readme.md", "1");
    writeProjectIn("app", inputs(R"("src", "**/*.spec.ts")") + reader("build", R"("@app", "!readme.md")"));

    for (int run = 0; run < 2; ++run) {
        EXPECT_EQ(ranBy("run build"), Lines{"build"});
        EXPECT_EQ(notices(), Lines{"warning: input '**/*.spec.ts' of project 'app' matches no file, so targets that use it always run"});
    }
}

TEST_F(SharedInputsEndToEndTest, ExcludingEverythingOfTheProjectGivesTheWarningForTheEntryOfTheTarget) {
    dir_.write("app/src/a", "1");
    dir_.write("app/b", "1");
    writeProjectIn("app", inputs(R"("src/**")") + reader("build", R"("@app", "!src", "b")"));

    for (int run = 0; run < 2; ++run) {
        EXPECT_EQ(ranBy("run build"), Lines{"build"});
        EXPECT_EQ(notices(), Lines{"warning: input '@app' of target 'build' matches no file, so it always runs"});
    }
}

// Problems

TEST_F(SharedInputsEndToEndTest, ProblemsInTheProjectFileHaveTheirPositionAndExit3) {
    struct Case {
        std::string more;     // what follows the version of Project app
        std::string problem;  // with its position
    };
    const std::string ran = "echo > ran";
    const std::string plain = target("build", ran);
    const std::vector<Case> cases = {
            {inputs(R"("a", "@")") + plain, "4:16: invalid input '@': expected @<project>, or './@...' for a path"},
            {inputs(R"("a")") + target("build", ran, inputs(R"("@Core/x")")), "7:11: invalid input '@Core/x': expected @<project>, or './@...' for a path"},
            {inputs(R"("a", "!@core")") + plain, "4:16: invalid input '!@core': '!' cannot exclude a project, write '!./@...' for a path"},
            {inputs(R"("a", "@app")") + plain, "4:16: project 'app' cannot include its own inputs"},
            {target("build", ran, inputs(R"("@app")")), "6:11: inputs names project 'app', which has no inputs"},
            {inputs("") + plain, "4:10: inputs must not be empty"},
            {inputs(R"("!a")") + plain, "4:10: inputs needs an entry without '!'"},
            {"inputs = 1\n" + plain, "4:10: inputs must be an array of strings"},
            {inputs(R"("a", "a")") + plain, "4:16: inputs lists 'a' more than once"},
            {inputs(R"("/a")") + plain, "4:11: invalid input '/a': expected a relative path or pattern, with '..' only at the start"},
            {inputs(R"("a**")") + plain, "4:11: invalid input 'a**': '**' must be a whole folder name"},
    };

    for (const Case &tested : cases) {
        writeProjectIn("app", tested.more);

        EXPECT_EQ(runBinary("run build", "app"), kExitProject) << tested.problem;
        EXPECT_EQ(err(), projectFileIn("app") + ":" + tested.problem + "\n");
        EXPECT_FALSE(exists("app/ran")) << tested.problem;
    }
}

TEST_F(SharedInputsEndToEndTest, ProblemsBetweenProjectsHaveTheirPositionAndExit3) {
    struct Case {
        std::string app;  // the Shared Inputs of each Project, or empty for none
        std::string core;
        std::string other;
        std::string problem;  // with the folder and position
    };
    const std::vector<Case> cases = {
            {R"("a", "@gone")", R"("a")", R"("a")", "app 4:16: inputs names unknown project 'gone'"},
            {R"("@core")", "", R"("a")", "app 4:11: inputs names project 'core', which has no inputs"},
            {R"("a", "@core")", R"("a", "@app")", R"("a")", "app 4:16: inputs cycle: app -> core -> app"},
            {R"("@core")", R"("@other")", R"("@app")", "app 4:11: inputs cycle: app -> core -> other -> app"},
            {R"("a")", R"("@other")", R"("@core")", "core 4:11: inputs cycle: core -> other -> core"},
    };
    writeWorkspace("\"app\", \"core\", \"other\"");
    const auto shared = [](const std::string &entries) { return entries.empty() ? "" : inputs(entries); };

    for (const Case &tested : cases) {
        writeProjectIn("app", shared(tested.app) + target("build", "echo > ran"));
        writeProjectIn("core", shared(tested.core));
        writeProjectIn("other", shared(tested.other));

        EXPECT_EQ(runBinary("run app/build"), kExitProject) << tested.problem;

        const std::size_t space = tested.problem.find(' ');
        EXPECT_EQ(err(), projectFileIn(tested.problem.substr(0, space)) + ":" + tested.problem.substr(space + 1) + "\n");
        EXPECT_FALSE(exists("app/ran")) << tested.problem;
    }
}

TEST_F(SharedInputsEndToEndTest, ATargetThatNamesAProjectThatCannotBeUsedIsAProblem) {
    writeWorkspace("\"app\", \"core\"");
    writeProjectIn("core", "");
    writeProjectIn("app", target("build", "echo > ran", inputs(R"("@core", "@gone")")));

    EXPECT_EQ(runBinary("run build", "app"), kExitProject);

    EXPECT_EQ(err(), projectFileIn("app") + ":6:11: inputs names project 'core', which has no inputs\n" +
                             projectFileIn("app") + ":6:20: inputs names unknown project 'gone'\n");
    EXPECT_FALSE(exists("app/ran"));
}

TEST_F(SharedInputsEndToEndTest, SharedInputsMayOnlyNameOtherProjects) {
    writeWorkspace("\"app\", \"core\"");
    dir_.write("core/a", "1");
    writeProjectIn("core", inputs(R"("a")"));
    writeProjectIn("app", inputs(R"("@core")") + reader("build", R"("@app")"));

    EXPECT_EQ(ranBy("run build"), Lines{"app/build"});
    EXPECT_EQ(ranBy("run build"), kNone);
}

}  // namespace
}  // namespace notch
