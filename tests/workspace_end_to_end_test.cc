// End-to-end tests of Workspaces, through run, on real folders with real Steps.
// The echo lines on stderr show which Targets ran, and in which order.

#include <filesystem>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <gtest/gtest.h>

#include "git_test_support.h"
#include "notch/cli.h"
#include "notch/files.h"
#include "notch/process.h"
#include "test_support.h"

namespace notch {
namespace {

using Args = std::vector<std::string_view>;

constexpr std::string_view kMembers = "[workspace]\nmembers = [\"app\", \"libs/*\"]\n";

constexpr std::string_view kInvalidWorkspaceFile = "[workspace\nmembers = 1\n";

struct Result {
    int exit_code;
    std::string out;
    std::string err;
};

// Runs notch with args, started in folder.
Result runIn(const std::filesystem::path &folder, const Args &args) {
    const ScopedCurrentPath current(folder);
    std::ostringstream out;
    std::ostringstream err;
    const int exit_code = run(args, out, err);

    return {exit_code, out.str(), err.str()};
}

// A notch.toml for the Project name. targets starts on line 4.
std::string projectFile(std::string_view name, std::string_view targets) {
    return "[project]\nname = \"" + std::string(name) + "\"\nversion = \"1.0.0\"\n" + std::string(targets);
}

// The three lines of a Target whose Step writes <name>.txt in the Project root.
// depends_on holds the entries as TOML; the first one is at column 15.
std::string target(const std::string &name, const std::string &depends_on = "") {
    return "[targets." + name + "]\ncommand = \"echo ran > " + name + ".txt\"\ndepends_on = [" + depends_on + "]\n";
}

// The echo line of a target() in a run that uses the Workspace.
std::string echoOf(const std::string &project, const std::string &name) {
    return "> " + project + "/" + name + ": echo ran > " + name + ".txt\n";
}

// Each test gets an empty folder, work, for its Workspace.
class WorkspaceEndToEndTest : public ::testing::Test {
protected:
    // Writes the Project file of the Project name in folder, inside work, and
    // returns its path.
    std::filesystem::path writeProject(const std::string &folder, std::string_view name, std::string_view targets) const {
        return dir_.write("work/" + folder + "/notch.toml", projectFile(name, targets));
    }

    // Writes the Workspace file in work and returns its path.
    std::filesystem::path writeWorkspace(std::string_view content = kMembers) const {
        return dir_.write("work/notch-workspace.toml", content);
    }

    // Writes the Projects app, core and net. app and net need core/build, and
    // net has no test. Only app has generate.
    void writeProjects() const {
        writeProject("app", "app", target("generate") + target("build", "\"generate\", \"core/build\"") + target("test"));
        writeProject("libs/core", "core", target("build") + target("test"));
        writeProject("libs/net", "net", target("build", "\"core/build\""));
    }

    // Whether the Step of a target() called name ran in folder, inside work.
    bool ran(const std::string &folder, const std::string &name) const {
        return std::filesystem::exists(work_ / folder / (name + ".txt"));
    }

    // Expects args, run in folder, to exit with code, printing only err.
    static void expectFailure(const std::filesystem::path &folder, const Args &args, int code, const std::string &err) {
        const Result result = runIn(folder, args);

        EXPECT_EQ(result.exit_code, code) << args.back();
        EXPECT_EQ(result.out, "") << args.back();
        EXPECT_EQ(result.err, err) << args.back();
    }

    // Expects args, run in folder, to succeed, printing only err.
    static void expectRun(const std::filesystem::path &folder, const Args &args, const std::string &err) {
        expectFailure(folder, args, kExitOk, err);
    }

    TempDir dir_;
    std::filesystem::path work_ = dir_.mkdir("work");
};

// notch workspace

TEST_F(WorkspaceEndToEndTest, WorkspacePrintsTheSpecsLayout) {
    const std::filesystem::path file = writeWorkspace();
    dir_.write("work/app/notch.toml",
               "[project]\nname = \"app\"\nversion = \"1.4.0\"\n"
               "[targets.generate]\ncommand = \"true\"\n"
               "[targets.build]\ndescription = \"Build the app\"\ncommand = \"true\"\n");
    dir_.write("work/libs/core/notch.toml", "[project]\nname = \"core\"\nversion = \"0.12.1\"\n[targets.build]\ncommand = \"true\"\n");

    const Result result = runIn(work_, {"workspace"});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.err, "");
    EXPECT_EQ(result.out,
              "root: " + work_.string() + "\n" +
                      "file: " + file.string() + "\n" +
                      "\n"
                      "projects:\n"
                      "  app   1.4.0   app\n"
                      "    build     Build the app\n"
                      "    generate\n"
                      "  core  0.12.1  libs/core\n"
                      "    build\n");
}

TEST_F(WorkspaceEndToEndTest, WorkspaceWithoutMembersPrintsProjectsNone) {
    const std::filesystem::path file = writeWorkspace("[workspace]\nmembers = []\n");

    const Result result = runIn(work_, {"workspace"});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "root: " + work_.string() + "\nfile: " + file.string() + "\n\nprojects: none\n");
}

TEST_F(WorkspaceEndToEndTest, PatternsTakeOnlyVisibleFoldersWithAProjectFileAndEachFolderOnce) {
    writeWorkspace("[workspace]\nmembers = [\"libs/net\", \"libs/*\", \"lib-*\", \"none/*\", \".\"]\n");
    writeProject(".", "root", "");
    writeProject("app", "app", "");
    writeProject("lib-a", "a", "");
    writeProject("libs/net", "net", "");
    writeProject("libs/core", "core", "");
    writeProject("libs/.hidden", "hidden", "");
    dir_.mkdir("work/libs/docs");

    const Result result = runIn(work_, {"workspace"});

    EXPECT_EQ(result.exit_code, kExitOk) << result.err;
    EXPECT_NE(result.out.find("projects:\n"
                              "  net   1.0.0  libs/net\n"
                              "  core  1.0.0  libs/core\n"
                              "  a     1.0.0  lib-a\n"
                              "  root  1.0.0  .\n"),
              std::string::npos)
            << result.out;
}

// Problems in the Workspace

TEST_F(WorkspaceEndToEndTest, EveryBadMemberIsReportedAtItsEntry) {
    const std::string file = writeWorkspace("[workspace]\nmembers = [\"\", \"/abs\", \"../x\", \"a/**\", \"nope\"]\n").string();

    expectFailure(work_, {"workspace"}, kExitProject,
                  file + ":2:12: member '' must be a relative path inside the workspace root\n" +
                          file + ":2:16: member '/abs' must be a relative path inside the workspace root\n" +
                          file + ":2:24: member '../x' must be a relative path inside the workspace root\n" +
                          file + ":2:32: member 'a/**' must not contain '**'\n" +
                          file + ":2:40: member 'nope' has no notch.toml\n");
}

TEST_F(WorkspaceEndToEndTest, AMalformedWorkspaceTableIsReported) {
    const std::string file = writeWorkspace("").string();
    expectFailure(work_, {"workspace"}, kExitProject, file + ": missing required table [workspace]\n");

    writeWorkspace("[workspace]\n");
    expectFailure(work_, {"workspace"}, kExitProject, file + ":1:1: [workspace] is missing required key 'members'\n");

    writeWorkspace("[workspace]\nmembers = \"app\"\n");
    expectFailure(work_, {"workspace"}, kExitProject, file + ":2:11: members must be an array of strings\n");

    writeWorkspace("[workspace]\nmembers = []\nother = 1\n");
    expectFailure(work_, {"workspace"}, kExitProject, file + ":3:1: unknown key 'other' in [workspace]\n");
}

TEST_F(WorkspaceEndToEndTest, ProblemsInSeveralMembersAreReportedInMemberOrder) {
    writeWorkspace("[workspace]\nmembers = [\"b\", \"a\"]\n");
    const std::string b = writeProject("b", "b", target("build", "\"nope\"")).string();
    const std::string a = writeProject("a", "a", target("build", "\"gone\"")).string();
    const std::string problems = b + ":6:15: depends_on names unknown target 'nope'\n" +
                                 a + ":6:15: depends_on names unknown target 'gone'\n";

    expectFailure(work_, {"workspace"}, kExitProject, problems);
    expectFailure(work_, {"run", "--all", "build"}, kExitProject, problems);
    expectFailure(work_, {"run", "a/build"}, kExitProject, problems);
}

TEST_F(WorkspaceEndToEndTest, TwoMembersWithOneNameAreReported) {
    writeWorkspace("[workspace]\nmembers = [\"a\", \"b\"]\n");
    const std::string a = writeProject("a", "same", "").string();
    const std::string b = writeProject("b", "same", "").string();

    expectFailure(work_, {"workspace"}, kExitProject, b + ": project name 'same' is already used by " + a + "\n");
}

TEST_F(WorkspaceEndToEndTest, UnknownDependenciesInOtherProjectsAreReportedAndNothingRuns) {
    writeWorkspace();
    const std::string app = writeProject("app", "app", target("build", "\"nope/build\", \"core/nope\"")).string();
    writeProject("libs/core", "core", target("build"));

    expectFailure(work_ / "app", {"run", "build"}, kExitProject,
                  app + ":6:15: depends_on names unknown project 'nope'\n" +
                          app + ":6:29: depends_on names unknown target 'core/nope'\n");
}

TEST_F(WorkspaceEndToEndTest, ACycleAcrossProjectsIsReportedAndNothingRuns) {
    writeWorkspace();
    const std::string app = writeProject("app", "app", target("build", "\"core/build\"")).string();
    writeProject("libs/core", "core", target("build", "\"app/build\""));

    expectFailure(work_ / "app", {"run", "build"}, kExitProject,
                  app + ":6:15: dependency cycle: app/build -> core/build -> app/build\n");
}

TEST_F(WorkspaceEndToEndTest, BadQualifiedDependenciesAreReportedAtTheEntry) {
    const std::string app = writeProject("app", "app", target("build", "\"/build\", \"core/\", \"a/b/c\", \"app/build\"")).string();

    expectFailure(work_ / "app", {"run", "build"}, kExitProject,
                  app + ":6:15: invalid dependency '/build': expected <target> or <project>/<target>\n" +
                          app + ":6:25: invalid dependency 'core/': expected <target> or <project>/<target>\n" +
                          app + ":6:34: invalid dependency 'a/b/c': expected <target> or <project>/<target>\n" +
                          app + ":6:43: depends_on names this project's own target 'app/build': write 'build'\n");
}

// Finding the Workspace file

TEST_F(WorkspaceEndToEndTest, ItIsFoundFromAMemberThatIsAGitRepositoryAndFromItsSubfolder) {
    writeWorkspace();
    writeProjects();
    dir_.mkdir("work/app/.git");
    const std::filesystem::path sub = dir_.mkdir("work/app/src");

    for (const std::filesystem::path &start : {work_ / "app", sub}) {
        expectRun(start, {"run", "core/build"}, echoOf("core", "build"));
        expectRun(start, {"run", "build"}, echoOf("app", "generate") + echoOf("core", "build") + echoOf("app", "build"));
        EXPECT_EQ(runIn(start, {"workspace"}).exit_code, kExitOk);
    }
}

TEST_F(WorkspaceEndToEndTest, TheNearestOfTwoWorkspaceFilesIsUsed) {
    dir_.write("notch-workspace.toml", kInvalidWorkspaceFile);
    writeWorkspace();
    writeProjects();

    expectRun(work_ / "app", {"run", "core/build"}, echoOf("core", "build"));
}

TEST_F(WorkspaceEndToEndTest, CommandsWithoutACurrentProjectWorkInARootWithoutAProjectFile) {
    writeWorkspace();
    writeProjects();

    EXPECT_EQ(runIn(work_, {"workspace"}).exit_code, kExitOk);
    expectRun(work_, {"run", "core/build"}, echoOf("core", "build"));
    expectRun(work_, {"run", "--all", "test"}, echoOf("app", "test") + echoOf("core", "test"));
}

TEST_F(WorkspaceEndToEndTest, FileNamesTheFolderToSearchFrom) {
    writeWorkspace();
    writeProjects();

    expectRun(dir_.path(), {"--file", "work/app/notch.toml", "run", "--all", "build"},
              echoOf("app", "generate") + echoOf("core", "build") + echoOf("app", "build") + echoOf("net", "build"));
    EXPECT_EQ(runIn(dir_.path(), {"--file", "work/app/notch.toml", "workspace"}).exit_code, kExitOk);
}

// Dependencies in other Projects

TEST_F(WorkspaceEndToEndTest, EachTargetRunsInItsOwnProjectWithItsOwnEnv) {
    const std::string value = findShell().kind == ShellKind::kCmd ? "%NOTCH_WHERE%" : "$NOTCH_WHERE";
    const std::string step = "command = \"echo " + value + " > env.txt\"\n";
    writeWorkspace();
    writeProject("app", "app", "[targets.build]\n" + step + "env = { NOTCH_WHERE = \"in app\" }\ndepends_on = [\"core/build\"]\n");
    writeProject("libs/core", "core", "[targets.build]\n" + step + "env = { NOTCH_WHERE = \"in core\" }\n");

    expectRun(work_ / "app", {"run", "build"}, "> core/build: echo " + value + " > env.txt\n> app/build: echo " + value + " > env.txt\n");

    EXPECT_TRUE(readFile(work_ / "app" / "env.txt").starts_with("in app"));
    EXPECT_TRUE(readFile(work_ / "libs" / "core" / "env.txt").starts_with("in core"));
}

TEST_F(WorkspaceEndToEndTest, ATargetThatTwoProjectsDependOnRunsOnce) {
    writeWorkspace();
    writeProjects();

    expectRun(work_, {"run", "net/build", "app/build"},
              echoOf("core", "build") + echoOf("net", "build") + echoOf("app", "generate") + echoOf("app", "build"));
}

TEST_F(WorkspaceEndToEndTest, WithoutAWorkspaceOnlyRunsThatReachAnotherProjectFail) {
    writeProjects();
    const std::filesystem::path app = work_ / "app";

    expectFailure(app, {"run", "build"}, kExitProject,
                  "notch: target 'build' depends on 'core/build', but no notch-workspace.toml was found in " + app.string() + " or its parents\n");
    EXPECT_FALSE(ran("app", "generate"));

    expectRun(app, {"run", "test"}, "> test: echo ran > test.txt\n");
    EXPECT_EQ(runIn(app, {"project"}).exit_code, kExitOk);
}

TEST_F(WorkspaceEndToEndTest, TheMissingWorkspaceMessageNamesTheTargetThatHasTheDependency) {
    writeProject("app", "app", target("build", "\"core/build\"") + target("package", "\"build\""));
    const std::filesystem::path app = work_ / "app";

    expectFailure(app, {"run", "package"}, kExitProject,
                  "notch: target 'build' depends on 'core/build', but no notch-workspace.toml was found in " + app.string() + " or its parents\n");
}

TEST_F(WorkspaceEndToEndTest, TheMissingWorkspaceMessageNamesTheFirstDependencyReached) {
    writeProject("app", "app", target("build", "\"core/build\"") + target("test", "\"core/test\", \"build\""));
    const std::filesystem::path app = work_ / "app";

    expectFailure(app, {"run", "test"}, kExitProject,
                  "notch: target 'test' depends on 'core/test', but no notch-workspace.toml was found in " + app.string() + " or its parents\n");
}

TEST_F(WorkspaceEndToEndTest, ADependencysWorkspaceIsSearchedFromTheProjectRoot) {
    // The nearer Workspace file, in the folder notch starts in, is not above
    // the Project root.
    writeWorkspace();
    writeProjects();
    dir_.write("work/app/src/notch-workspace.toml", kInvalidWorkspaceFile);

    expectRun(work_ / "app" / "src", {"run", "build"},
              echoOf("app", "generate") + echoOf("core", "build") + echoOf("app", "build"));
}

TEST_F(WorkspaceEndToEndTest, AnUnknownPlainNameIsReportedBeforeADependencysWorkspaceIsRead) {
    writeWorkspace(kInvalidWorkspaceFile);
    writeProjects();

    expectFailure(work_ / "app", {"run", "build", "nope"}, kExitUsage, "notch: unknown target 'nope'\n");
}

TEST_F(WorkspaceEndToEndTest, AProjectThatIsNotAMemberCannotUseTheWorkspace) {
    const std::string workspace = writeWorkspace().string();
    writeProjects();
    // Its name is a Member's, which must not make it one.
    const std::string file = writeProject("other", "net", target("build", "\"core/build\"") + target("test")).string();
    const std::filesystem::path other = work_ / "other";
    const std::string message = "notch: " + file + " is not a member of " + workspace + "\n";

    expectFailure(other, {"run", "build"}, kExitProject, message);
    expectFailure(other, {"run", "test", "core/build"}, kExitProject, message);

    // These use no current Project.
    expectRun(other, {"run", "core/build"}, echoOf("core", "build"));
    expectRun(other, {"run", "--all", "test"}, echoOf("app", "test") + echoOf("core", "test"));
}

TEST_F(WorkspaceEndToEndTest, AnotherFileInAMembersFolderIsNotAMember) {
    const std::string workspace = writeWorkspace().string();
    writeProjects();
    const std::string file = dir_.write("work/app/other.toml", projectFile("app", target("build", "\"core/build\"") + target("test"))).string();
    const std::string message = "notch: " + file + " is not a member of " + workspace + "\n";

    expectFailure(work_, {"--file", file, "run", "build"}, kExitProject, message);
    expectFailure(work_, {"--file", file, "run", "test", "core/build"}, kExitProject, message);
}

TEST_F(WorkspaceEndToEndTest, AMemberReachedThroughASymlinkIsAMember) {
    writeWorkspace();
    writeProjects();
    std::error_code error;
    std::filesystem::create_directory_symlink(work_ / "app", work_ / "link", error);
    if (error) GTEST_SKIP() << "cannot create a symlink: " << error.message();

    expectRun(work_, {"--file", "link/notch.toml", "run", "build"},
              echoOf("app", "generate") + echoOf("core", "build") + echoOf("app", "build"));
}

// Commands that need no Workspace

TEST_F(WorkspaceEndToEndTest, ARunThatNeedsNoWorkspaceIgnoresAnInvalidOne) {
    writeWorkspace(kInvalidWorkspaceFile);
    writeProjects();

    expectRun(work_ / "app", {"run", "test"}, "> test: echo ran > test.txt\n");
    EXPECT_EQ(runIn(work_ / "app", {"project"}).exit_code, kExitOk);
    EXPECT_EQ(runIn(work_ / "app", {"run", "build"}).exit_code, kExitProject);
}

TEST_F(WorkspaceEndToEndTest, VersionIgnoresAMissingOrInvalidWorkspace) {
    const TestRepository repository;
    repository.dir().write("app/notch.toml", projectFile("app", target("build", "\"core/build\"")));
    repository.commit("feat: first", "app/file.txt");
    const std::filesystem::path app = repository.dir().path() / "app";

    const Result missing = runIn(app, {"version", "--dry-run"});
    repository.dir().write("notch-workspace.toml", kInvalidWorkspaceFile);
    const Result invalid = runIn(app, {"version", "--dry-run"});

    EXPECT_EQ(missing.exit_code, kExitOk) << missing.err;
    EXPECT_NE(missing.out.find("1.0.0 -> 1.1.0"), std::string::npos) << missing.out;
    EXPECT_EQ(invalid.exit_code, kExitOk) << invalid.err;
    EXPECT_EQ(invalid.out, missing.out);
}

// Names on the command line

TEST_F(WorkspaceEndToEndTest, AllRunsTheTargetInEveryMemberThatHasIt) {
    writeWorkspace();
    writeProjects();

    expectRun(work_ / "libs" / "net", {"run", "--all", "test"}, echoOf("app", "test") + echoOf("core", "test"));
    EXPECT_TRUE(ran("app", "test"));
    EXPECT_TRUE(ran("libs/core", "test"));
    EXPECT_FALSE(ran("libs/net", "test"));
}

TEST_F(WorkspaceEndToEndTest, AllGoesNameByNameWhereverItStands) {
    writeWorkspace();
    writeProjects();
    const std::string expected = echoOf("app", "generate") + echoOf("core", "build") + echoOf("app", "build") +
                                 echoOf("net", "build") + echoOf("app", "test") + echoOf("core", "test");

    expectRun(work_, {"run", "--all", "build", "test"}, expected);
    expectRun(work_, {"run", "build", "--all", "test"}, expected);
    expectRun(work_, {"run", "build", "test", "--all"}, expected);
}

TEST_F(WorkspaceEndToEndTest, AFailureUnderAllStopsTheLaterMembers) {
    writeWorkspace();
    writeProject("app", "app", target("build"));
    writeProject("libs/core", "core", "[targets.build]\ncommand = \"exit 2\"\n");
    writeProject("libs/net", "net", target("build"));

    expectFailure(work_, {"run", "--all", "build"}, kExitTargetFailed,
                  echoOf("app", "build") + "> core/build: exit 2\nnotch: target 'core/build' failed: step 1 exited with 2\n");
    EXPECT_FALSE(ran("libs/net", "build"));
}

TEST_F(WorkspaceEndToEndTest, PlainAndQualifiedNamesRunInTheGivenOrder) {
    // The plain name's Dependency and the way back into app both need the
    // Workspace's Projects.
    writeWorkspace();
    writeProject("app", "app", target("generate") + target("build", "\"core/build\""));
    writeProject("libs/core", "core", target("build", "\"app/generate\"") + target("test"));

    expectRun(work_ / "app", {"run", "build", "core/test"},
              echoOf("app", "generate") + echoOf("core", "build") + echoOf("app", "build") + echoOf("core", "test"));
    expectRun(work_ / "app", {"run", "core/test", "generate"}, echoOf("core", "test") + echoOf("app", "generate"));
}

TEST_F(WorkspaceEndToEndTest, ArgumentsReachOnlyTheQualifiedTargetsLastStep) {
    writeWorkspace();
    writeProject("libs/core", "core", target("build") + "[targets.test]\ncommand = [\"echo one > one.txt\", \"echo two > two.txt\"]\ndepends_on = [\"build\"]\n");
    writeProject("app", "app", "");

    expectRun(work_, {"run", "core/test", "--", "-v"},
              echoOf("core", "build") + "> core/test: echo one > one.txt\n> core/test: echo two > two.txt -v\n");
    EXPECT_EQ(readFile(work_ / "libs" / "core" / "one.txt").find("-v"), std::string::npos);
    EXPECT_NE(readFile(work_ / "libs" / "core" / "two.txt").find("-v"), std::string::npos);
}

TEST_F(WorkspaceEndToEndTest, UnknownNamesAreReportedAndNothingRuns) {
    writeWorkspace();
    writeProjects();
    const std::filesystem::path app = work_ / "app";

    expectFailure(app, {"run", "nope/build"}, kExitUsage, "notch: unknown project 'nope'\n");
    expectFailure(app, {"run", "core/nope"}, kExitUsage, "notch: unknown target 'core/nope'\n");
    expectFailure(app, {"run", "core/"}, kExitUsage, "notch: unknown target 'core/'\n");
    expectFailure(app, {"run", "--all", "nope"}, kExitUsage, "notch: no project in the workspace has target 'nope'\n");
    expectFailure(app, {"run", "test", "gone", "nope/build", "core/", "nope/test", "gone"}, kExitUsage,
                  "notch: unknown target 'gone'\nnotch: unknown project 'nope'\nnotch: unknown target 'core/'\n");
    expectFailure(app, {"run", "--all", "test", "nope", "gone", "nope"}, kExitUsage,
                  "notch: no project in the workspace has target 'nope'\nnotch: no project in the workspace has target 'gone'\n");
    EXPECT_FALSE(ran("app", "test"));
}

}  // namespace
}  // namespace notch
