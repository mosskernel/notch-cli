// Tests of loadWorkspace, against real files in temporary folders.

#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <gtest/gtest.h>

#include "notch/project.h"
#include "notch/workspace.h"
#include "test_support.h"

namespace notch {
namespace {

using Strings = std::vector<std::string>;

// Writes content as the Workspace file in temp. Returns its absolute path.
std::filesystem::path writeWorkspace(const TempDir &temp, std::string_view content) {
    return temp.write(kWorkspaceFileName, content);
}

// Writes the Project file of a Project called name in folder, inside temp. Its
// [project] table is on lines 1 to 3, and targets starts on line 5, where it can
// first give more keys of [project]. Returns its absolute path.
std::filesystem::path writeProject(const TempDir &temp, const std::filesystem::path &folder, std::string_view name, std::string_view targets = "", std::string_view version = "1.0.0") {
    const std::string table = "[project]\nname = \"" + std::string(name) + "\"\nversion = \"" + std::string(version) + "\"\n\n";
    return temp.write(folder / kProjectFileName, table + std::string(targets));
}

// As writeProject, for a private Project.
std::filesystem::path writePrivateProject(const TempDir &temp, const std::filesystem::path &folder, std::string_view name, std::string_view targets = "") {
    return writeProject(temp, folder, name, targets, kPrivateVersion);
}

// Loads the Workspace in temp and returns its diagnostics in order, each as
// "<file>:<line>:<column>: <message>", with file relative to temp and '/'
// separators. Fails the test when loading succeeds.
Strings problemsIn(const TempDir &temp) {
    try {
        loadWorkspace(temp.path() / kWorkspaceFileName);
    } catch (const WorkspaceError &error) {
        Strings problems;
        for (const Diagnostic &diagnostic : error.diagnostics()) {
            const std::string file = diagnostic.file.lexically_relative(temp.path()).generic_string();
            problems.push_back(file + ":" + std::to_string(diagnostic.line) + ":" + std::to_string(diagnostic.column) + ": " + diagnostic.message);
        }
        return problems;
    }

    ADD_FAILURE() << "loadWorkspace accepted the Workspace";
    return {};
}

// The names of the Members, in order.
Strings memberNames(const Workspace &workspace) {
    Strings names;
    for (const Project &project : workspace.projects) {
        names.push_back(project.name);
    }

    return names;
}

// Valid Workspaces

TEST(WorkspaceLoaderTest, LoadsTheMembersInTheOrderOfTheEntries) {
    const TempDir temp;
    const auto file = writeWorkspace(temp, "[workspace]\nmembers = [\"web\", \"libs/core\", \"app\"]\n");
    const auto web = writeProject(temp, "web", "web");
    const auto core = writeProject(temp, "libs/core", "core", "[targets.build]\ncommand = \"make\"\n");
    const auto app = writeProject(temp, "app", "app");

    const Workspace workspace = loadWorkspace(file);

    EXPECT_EQ(workspace.file, file);
    EXPECT_EQ(workspace.root, temp.path());
    ASSERT_EQ(memberNames(workspace), (Strings{"web", "core", "app"}));
    EXPECT_EQ(workspace.projects[0].file, web);
    EXPECT_EQ(workspace.projects[1].file, core);
    EXPECT_EQ(workspace.projects[1].root, core.parent_path());
    EXPECT_TRUE(workspace.projects[1].targets.contains("build"));
    EXPECT_EQ(workspace.projects[2].file, app);
}

TEST(WorkspaceLoaderTest, ARelativePathGivesAbsolutePaths) {
    const TempDir temp;
    const auto file = writeWorkspace(temp, "[workspace]\nmembers = [\"app\"]\n");
    const auto app = writeProject(temp, "app", "app");
    const ScopedCurrentPath current(app.parent_path());

    const Workspace workspace = loadWorkspace(std::filesystem::path("..") / kWorkspaceFileName);

    EXPECT_EQ(workspace.file, file);
    EXPECT_EQ(workspace.root, temp.path());
    ASSERT_EQ(workspace.projects.size(), 1U);
    EXPECT_EQ(workspace.projects.front().file, app);
}

TEST(WorkspaceLoaderTest, NoMembersIsValid) {
    const TempDir temp;
    const auto file = writeWorkspace(temp, "[workspace]\nmembers = []\n");

    const Workspace workspace = loadWorkspace(file);

    EXPECT_EQ(workspace.root, temp.path());
    EXPECT_TRUE(workspace.projects.empty());
}

TEST(WorkspaceLoaderTest, ADotMakesTheProjectInTheRootAMember) {
    const TempDir temp;
    const auto file = writeWorkspace(temp, "[workspace]\nmembers = [\".\", \"app\"]\n");
    const auto top = writeProject(temp, "", "top");
    writeProject(temp, "app", "app");

    const Workspace workspace = loadWorkspace(file);

    ASSERT_EQ(memberNames(workspace), (Strings{"top", "app"}));
    EXPECT_EQ(workspace.projects.front().file, top);
    EXPECT_EQ(workspace.projects.front().root, temp.path());
}

TEST(WorkspaceLoaderTest, AFolderNamedTwiceCountsOnceAtItsFirstPlace) {
    const TempDir temp;
    const auto file = writeWorkspace(temp, "[workspace]\nmembers = [\"app\", \"core\", \"./app\", \"app\"]\n");
    writeProject(temp, "app", "app");
    writeProject(temp, "core", "core");

    EXPECT_EQ(memberNames(loadWorkspace(file)), (Strings{"app", "core"}));
}

TEST(WorkspaceLoaderTest, ASymlinkToAMemberCountsOnceWithTheFirstSpelling) {
    const TempDir temp;
    const auto file = writeWorkspace(temp, "[workspace]\nmembers = [\"link\", \"core\", \"app\"]\n");
    const auto app = writeProject(temp, "app", "app");
    writeProject(temp, "core", "core");
    std::error_code error;
    std::filesystem::create_directory_symlink(app.parent_path(), temp.path() / "link", error);
    if (error) GTEST_SKIP() << "cannot create a symlink: " << error.message();

    const Workspace workspace = loadWorkspace(file);

    ASSERT_EQ(memberNames(workspace), (Strings{"app", "core"}));
    EXPECT_EQ(workspace.projects.front().file, temp.path() / "link" / kProjectFileName);
}

TEST(WorkspaceLoaderTest, DependenciesAcrossProjectsLoad) {
    const TempDir temp;
    const auto file = writeWorkspace(temp, "[workspace]\nmembers = [\"app\", \"core\", \"net\"]\n");
    writeProject(temp, "app", "app",
                 "[targets.build]\ncommand = \"make\"\ndepends_on = [\"generate\", \"net/build\", \"core/build\"]\n"
                 "[targets.generate]\ncommand = \"make\"\n");
    writeProject(temp, "core", "core", "[targets.build]\ncommand = \"make\"\n");
    writeProject(temp, "net", "net", "[targets.build]\ncommand = \"make\"\ndepends_on = [\"core/build\"]\n");

    const Workspace workspace = loadWorkspace(file);

    ASSERT_EQ(memberNames(workspace), (Strings{"app", "core", "net"}));
    const std::vector<TargetReference> &depends_on = workspace.projects.front().targets.at("build").depends_on;
    ASSERT_EQ(depends_on.size(), 3U);
    EXPECT_EQ(depends_on[0].project, "");
    EXPECT_EQ(depends_on[0].target, "generate");
    EXPECT_EQ(depends_on[1].project, "net");
    EXPECT_EQ(depends_on[1].target, "build");
    EXPECT_EQ(depends_on[2].project, "core");
    EXPECT_EQ(depends_on[2].target, "build");
}

TEST(WorkspaceLoaderTest, ParallelTargetsAcrossProjectsLoad) {
    const TempDir temp;
    const auto file = writeWorkspace(temp, "[workspace]\nmembers = [\"app\", \"api\", \"web\"]\n");
    writeProject(temp, "app", "app",
                 "[targets.dev]\n"
                 "depends_on = [\"api/build\"]\n"
                 "parallel = [\"api/dev\", \"logs\", \"web/dev\"]\n"
                 "[targets.logs]\n"
                 "command = \"make\"\n");
    writeProject(temp, "api", "api",
                 "[targets.build]\n"
                 "command = \"make\"\n"
                 "[targets.dev]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"build\"]\n");
    writeProject(temp, "web", "web",
                 "[targets.dev]\n"
                 "command = \"make\"\n"
                 "[targets.test]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"app/dev\"]\n");

    const Workspace workspace = loadWorkspace(file);

    const std::vector<TargetReference> &parallel = workspace.projects.front().targets.at("dev").parallel;
    ASSERT_EQ(parallel.size(), 3U);
    EXPECT_EQ(parallel[0].project, "api");
    EXPECT_EQ(parallel[0].target, "dev");
    EXPECT_EQ(parallel[1].project, "");
    EXPECT_EQ(parallel[1].target, "logs");
    EXPECT_EQ(parallel[2].project, "web");
    EXPECT_EQ(parallel[2].target, "dev");
}

// Stage 1: the Workspace file

TEST(WorkspaceLoaderTest, AMissingFileCannotBeRead) {
    const TempDir temp;
    const ScopedCurrentPath current(temp.path());

    try {
        loadWorkspace(kWorkspaceFileName);
        FAIL() << "loadWorkspace accepted a missing file";
    } catch (const WorkspaceError &error) {
        ASSERT_EQ(error.diagnostics().size(), 1U);
        const Diagnostic &diagnostic = error.diagnostics().front();
        const std::string reason = std::make_error_code(std::errc::no_such_file_or_directory).message();
        EXPECT_TRUE(diagnostic.file.empty());
        EXPECT_EQ(diagnostic.line, 0);
        EXPECT_EQ(diagnostic.message, "cannot read notch-workspace.toml: " + reason);
    }
}

TEST(WorkspaceLoaderTest, ASyntaxErrorGivesOneDiagnosticAtItsPosition) {
    const TempDir temp;
    const auto file = writeWorkspace(temp, "[workspace]\nmembers = \n");

    try {
        loadWorkspace(file);
        FAIL() << "loadWorkspace accepted a syntax error";
    } catch (const WorkspaceError &error) {
        ASSERT_EQ(error.diagnostics().size(), 1U);
        EXPECT_EQ(error.diagnostics().front().file, file);
        EXPECT_EQ(error.diagnostics().front().line, 2);
        EXPECT_FALSE(error.diagnostics().front().message.empty());
    }
}

TEST(WorkspaceLoaderTest, AnEmptyFileMissesTheWorkspaceTable) {
    const TempDir temp;
    writeWorkspace(temp, "");

    EXPECT_EQ(problemsIn(temp), (Strings{"notch-workspace.toml:0:0: missing required table [workspace]"}));
}

TEST(WorkspaceLoaderTest, WorkspaceMustBeATable) {
    const TempDir temp;
    writeWorkspace(temp, "workspace = 1\n");

    EXPECT_EQ(problemsIn(temp), (Strings{"notch-workspace.toml:1:13: workspace must be a table"}));
}

TEST(WorkspaceLoaderTest, MembersIsRequired) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\n");

    EXPECT_EQ(problemsIn(temp), (Strings{"notch-workspace.toml:1:1: [workspace] is missing required key 'members'"}));
}

TEST(WorkspaceLoaderTest, MembersMustBeAnArrayOfStrings) {
    for (const std::string_view value : {"\"app\"", "[1]", "[\"app\", 1]"}) {
        SCOPED_TRACE(value);
        const TempDir temp;
        writeWorkspace(temp, "[workspace]\nmembers = " + std::string(value) + "\n");
        writeProject(temp, "app", "app");

        EXPECT_EQ(problemsIn(temp), (Strings{"notch-workspace.toml:2:11: members must be an array of strings"}));
    }
}

TEST(WorkspaceLoaderTest, UnknownKeysAreReportedInFileOrder) {
    const TempDir temp;
    writeWorkspace(temp,
                   "[workspace]\n"
                   "name = \"work\"\n"
                   "members = []\n"
                   "exclude = []\n"
                   "\n"
                   "[targets]\n");

    EXPECT_EQ(problemsIn(temp), (Strings{
                                        "notch-workspace.toml:2:1: unknown key 'name' in [workspace]",
                                        "notch-workspace.toml:4:1: unknown key 'exclude' in [workspace]",
                                        "notch-workspace.toml:6:2: unknown key 'targets' in the top level",
                                }));
}

TEST(WorkspaceLoaderTest, EveryBadEntryIsReportedAtTheEntry) {
    const TempDir temp;
    writeWorkspace(temp,
                   "[workspace]\n"
                   "members = [\n"
                   "    \"nope\",\n"
                   "    \"app\", \"empty\",\n"
                   "]\n"
                   "other = 1\n");
    writeProject(temp, "app", "app");
    temp.mkdir("empty");

    EXPECT_EQ(problemsIn(temp), (Strings{
                                        "notch-workspace.toml:3:5: member 'nope' has no notch.toml",
                                        "notch-workspace.toml:4:12: member 'empty' has no notch.toml",
                                        "notch-workspace.toml:6:1: unknown key 'other' in [workspace]",
                                }));
}

TEST(WorkspaceLoaderTest, AProblemInTheWorkspaceFileHidesTheMembersProblems) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"app\"]\nother = 1\n");
    temp.write("app/notch.toml", "");

    EXPECT_EQ(problemsIn(temp), (Strings{"notch-workspace.toml:3:1: unknown key 'other' in [workspace]"}));
}

// Stage 2: the Members' Project files

TEST(WorkspaceLoaderTest, EveryMembersProblemsAreReportedInMemberOrder) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"web\", \"core\", \"app\"]\n");
    writeProject(temp, "web", "web", "[targets.build]\ncommand = 1\ncolor = 2\n");
    writeProject(temp, "core", "core");
    writeProject(temp, "app", "App");

    const Strings problems = problemsIn(temp);

    ASSERT_EQ(problems.size(), 3U);
    EXPECT_EQ(problems[0], "web/notch.toml:6:11: command must be a string or an array of strings");
    EXPECT_EQ(problems[1], "web/notch.toml:7:1: unknown key 'color' in [targets.build]");
    EXPECT_TRUE(problems[2].starts_with("app/notch.toml:2:8: invalid project name 'App'")) << problems[2];
}

TEST(WorkspaceLoaderTest, AnInvalidMemberHidesDuplicateNames) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"a\", \"b\", \"c\"]\n");
    writeProject(temp, "a", "same");
    writeProject(temp, "b", "same");
    writeProject(temp, "c", "c", "[other]\n");

    EXPECT_EQ(problemsIn(temp), (Strings{"c/notch.toml:5:2: unknown key 'other' in the top level"}));
}

// Stage 3: names

TEST(WorkspaceLoaderTest, EveryLaterMemberWithAUsedNameNamesTheFirst) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"z\", \"other\", \"b\", \"a\"]\n");
    const auto first = writeProject(temp, "z", "same");
    writeProject(temp, "other", "other");
    writeProject(temp, "b", "same");
    writeProject(temp, "a", "same");

    const std::string message = "project name 'same' is already used by " + first.string();
    EXPECT_EQ(problemsIn(temp), (Strings{"b/notch.toml:0:0: " + message, "a/notch.toml:0:0: " + message}));
}

TEST(WorkspaceLoaderTest, ADuplicateNameHidesUnknownDependencies) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"a\", \"b\"]\n");
    const auto first = writeProject(temp, "a", "same", "[targets.build]\ncommand = \"make\"\ndepends_on = [\"nope/build\"]\n");
    writeProject(temp, "b", "same");

    EXPECT_EQ(problemsIn(temp), (Strings{"b/notch.toml:0:0: project name 'same' is already used by " + first.string()}));
}

// Stage 4: names of other Projects and their Targets

TEST(WorkspaceLoaderTest, UnknownDependenciesAreReportedByMemberThenPosition) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"web\", \"app\"]\n");
    writeProject(temp, "web", "web",
                 "[targets.test]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"build\", \"app/nope\", \"nope/build\"]\n"
                 "[targets.build]\n"
                 "command = \"make\"\n"
                 "depends_on = [\n"
                 "    \"app/build\",\n"
                 "    \"nope/build\",\n"
                 "]\n");
    writeProject(temp, "app", "app", "[targets.build]\ncommand = \"make\"\ndepends_on = [\"web/deploy\"]\n");

    EXPECT_EQ(problemsIn(temp), (Strings{
                                        "web/notch.toml:7:24: depends_on names unknown target 'app/nope'",
                                        "web/notch.toml:7:36: depends_on names unknown project 'nope'",
                                        "web/notch.toml:12:5: depends_on names unknown project 'nope'",
                                        "app/notch.toml:7:15: depends_on names unknown target 'web/deploy'",
                                }));
}

TEST(WorkspaceLoaderTest, ADependencyNamesAProjectAndNotItsFolder) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"app\", \"folder\"]\n");
    writeProject(temp, "app", "app", "[targets.build]\ncommand = \"make\"\ndepends_on = [\"core/build\", \"folder/build\"]\n");
    writeProject(temp, "folder", "core", "[targets.build]\ncommand = \"make\"\n");

    EXPECT_EQ(problemsIn(temp), (Strings{"app/notch.toml:7:29: depends_on names unknown project 'folder'"}));
}

TEST(WorkspaceLoaderTest, AnUnknownDependencyHidesCycles) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"app\", \"core\"]\n");
    writeProject(temp, "app", "app", "[targets.build]\ncommand = \"make\"\ndepends_on = [\"core/build\"]\n");
    writeProject(temp, "core", "core", "[targets.build]\ncommand = \"make\"\ndepends_on = [\"app/build\", \"app/nope\"]\n");

    EXPECT_EQ(problemsIn(temp), (Strings{"core/notch.toml:7:28: depends_on names unknown target 'app/nope'"}));
}

TEST(WorkspaceLoaderTest, UnknownBundledAndUsedProjectsAreReportedAtTheirKeys) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"web\", \"types\", \"api\"]\n");
    writeProject(temp, "web", "web", "[project.uses]\napi = \"1\"\n  auth = \"3\"\n");
    writeProject(temp, "types", "types");
    writeProject(temp, "api", "api", "[project.bundles]\ntypes = \"1.0.0\"\ntypo = \"1.0.0\"\n");

    EXPECT_EQ(problemsIn(temp), (Strings{
                                        "web/notch.toml:7:3: uses names unknown project 'auth'",
                                        "api/notch.toml:7:1: bundles names unknown project 'typo'",
                                }));
}

TEST(WorkspaceLoaderTest, UnknownNamesOfEveryKindAreReportedTogetherByMemberThenPosition) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"web\", \"app\"]\n");
    writeProject(temp, "web", "web",
                 "[project.uses]\n"
                 "zeta = \"1\"\n"
                 "beta = \"1\"\n"
                 "[targets.build]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"nope/build\"]\n"
                 "[project.bundles]\n"
                 "alpha = \"1.0.0\"\n");
    writeProject(temp, "app", "app", "[project.bundles]\ngamma = \"1.0.0\"\n");

    EXPECT_EQ(problemsIn(temp), (Strings{
                                        "web/notch.toml:6:1: uses names unknown project 'zeta'",
                                        "web/notch.toml:7:1: uses names unknown project 'beta'",
                                        "web/notch.toml:10:15: depends_on names unknown project 'nope'",
                                        "web/notch.toml:12:1: bundles names unknown project 'alpha'",
                                        "app/notch.toml:6:1: bundles names unknown project 'gamma'",
                                }));
}

TEST(WorkspaceLoaderTest, ARelationshipNamesAProjectAndNotItsFolder) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"api\", \"folder\"]\n");
    writeProject(temp, "api", "api", "[project.bundles]\ntypes = \"1.0.0\"\n[project.uses]\nfolder = \"1\"\n");
    writeProject(temp, "folder", "types");

    EXPECT_EQ(problemsIn(temp), (Strings{"api/notch.toml:8:1: uses names unknown project 'folder'"}));
}

TEST(WorkspaceLoaderTest, ABundledPrivateProjectIsReportedAtItsKey) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"api\", \"contracts\"]\n");
    writeProject(temp, "api", "api", "[project.bundles]\n  contracts = \"1.0.0\"\n");
    writePrivateProject(temp, "contracts", "contracts");

    EXPECT_EQ(problemsIn(temp), (Strings{"api/notch.toml:6:3: bundles names project 'contracts', which is private and has no version"}));
}

TEST(WorkspaceLoaderTest, AUsedPrivateProjectIsReportedAtItsKey) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"api\", \"contracts\"]\n");
    writeProject(temp, "api", "api", "[project.uses]\n  contracts = \"1\"\n");
    writePrivateProject(temp, "contracts", "contracts");

    EXPECT_EQ(problemsIn(temp), (Strings{"api/notch.toml:6:3: uses names project 'contracts', which is private and has no version"}));
}

TEST(WorkspaceLoaderTest, APrivateProjectCannotUseAnotherPrivateOne) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"e2e\", \"contracts\"]\n");
    writePrivateProject(temp, "e2e", "e2e", "[project.uses]\ncontracts = \"1\"\n");
    writePrivateProject(temp, "contracts", "contracts");

    EXPECT_EQ(problemsIn(temp), (Strings{"e2e/notch.toml:6:1: uses names project 'contracts', which is private and has no version"}));
}

TEST(WorkspaceLoaderTest, PrivateAndUnknownNamesAreReportedTogetherByMemberThenPosition) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"web\", \"contracts\", \"api\", \"tools\"]\n");
    writeProject(temp, "web", "web",
                 "[project.uses]\n"
                 "zeta = \"1\"\n"
                 "contracts = \"1\"\n"
                 "[targets.build]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"nope/build\"]\n"
                 "[project.bundles]\n"
                 "tools = \"1.0.0\"\n"
                 "alpha = \"1.0.0\"\n");
    writePrivateProject(temp, "contracts", "contracts");
    writeProject(temp, "api", "api", "[project.bundles]\ncontracts = \"1.0.0\"\n");
    writePrivateProject(temp, "tools", "tools");

    EXPECT_EQ(problemsIn(temp), (Strings{
                                        "web/notch.toml:6:1: uses names unknown project 'zeta'",
                                        "web/notch.toml:7:1: uses names project 'contracts', which is private and has no version",
                                        "web/notch.toml:10:15: depends_on names unknown project 'nope'",
                                        "web/notch.toml:12:1: bundles names project 'tools', which is private and has no version",
                                        "web/notch.toml:13:1: bundles names unknown project 'alpha'",
                                        "api/notch.toml:6:1: bundles names project 'contracts', which is private and has no version",
                                }));
}

TEST(WorkspaceLoaderTest, APrivateProjectMayUseAVersionedOne) {
    const TempDir temp;
    const auto file = writeWorkspace(temp, "[workspace]\nmembers = [\"e2e\", \"api\"]\n");
    writePrivateProject(temp, "e2e", "e2e", "[project.uses]\napi = \"1\"\n");
    writeProject(temp, "api", "api");

    const Workspace workspace = loadWorkspace(file);

    ASSERT_EQ(memberNames(workspace), (Strings{"e2e", "api"}));
    EXPECT_TRUE(workspace.projects.front().isPrivate());
    ASSERT_EQ(workspace.projects.front().uses.size(), 1U);
    EXPECT_EQ(workspace.projects.front().uses.front().project, "api");
}

TEST(WorkspaceLoaderTest, TargetsMayDependOnAndIncludeTheInputsOfAPrivateProject) {
    const TempDir temp;
    const auto file = writeWorkspace(temp, "[workspace]\nmembers = [\"api\", \"contracts\"]\n");
    writeProject(temp, "api", "api",
                 "inputs = [\"@contracts\"]\n"
                 "[targets.build]\n"
                 "command = \"make\"\n"
                 "inputs = [\"@contracts\"]\n"
                 "depends_on = [\"contracts/build\"]\n");
    writePrivateProject(temp, "contracts", "contracts",
                        "inputs = [\"src/**\"]\n"
                        "[targets.build]\n"
                        "command = \"make\"\n");

    EXPECT_EQ(memberNames(loadWorkspace(file)), (Strings{"api", "contracts"}));
}

TEST(WorkspaceLoaderTest, UnknownParallelTargetsAreReportedByMemberThenPosition) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"web\", \"app\", \"core\"]\n");
    writeProject(temp, "app", "app",
                 "[targets.dev]\n"
                 "parallel = [\"core/build\", \"core/nope\"]\n");
    writeProject(temp, "web", "web",
                 "[targets.serve]\n"
                 "parallel = [\"nope/dev\", \"core/build\", \"core/dev\"]\n"
                 "depends_on = [\"gone/build\"]\n"
                 "[targets.all]\n"
                 "parallel = [\"app/typo\"]\n");
    writeProject(temp, "core", "core",
                 "[targets.build]\n"
                 "command = \"make\"\n");

    EXPECT_EQ(problemsIn(temp), (Strings{
                                        "web/notch.toml:6:13: parallel names unknown project 'nope'",
                                        "web/notch.toml:6:39: parallel names unknown target 'core/dev'",
                                        "web/notch.toml:7:15: depends_on names unknown project 'gone'",
                                        "web/notch.toml:9:13: parallel names unknown target 'app/typo'",
                                        "app/notch.toml:6:27: parallel names unknown target 'core/nope'",
                                }));
}

TEST(WorkspaceLoaderTest, AnUnknownParallelTargetHidesListsThatCannotRun) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"app\", \"core\"]\n");
    writeProject(temp, "app", "app",
                 "[targets.dev]\n"
                 "depends_on = [\"core/build\"]\n"
                 "parallel = [\"core/build\", \"core/nope\"]\n");
    writeProject(temp, "core", "core",
                 "[targets.build]\n"
                 "command = \"make\"\n");

    EXPECT_EQ(problemsIn(temp), (Strings{"app/notch.toml:7:27: parallel names unknown target 'core/nope'"}));
}

TEST(WorkspaceLoaderTest, InputsThatNameAnUnknownProjectAreReportedByMemberThenPosition) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"web\", \"libs/core\"]\n");
    writeProject(temp, "web", "web",
                 "inputs = [\"src\", \"@nope\", \"@core\"]\n"
                 "[targets.test]\n"
                 "command = \"make\"\n"
                 "inputs = [\n"
                 "    \"@web\",\n"
                 "    \"@gone\",\n"
                 "]\n"
                 "[targets.build]\n"
                 "command = \"make\"\n"
                 "inputs = [\"@nope\"]\n");
    writeProject(temp, "libs/core", "core", "inputs = [\"@typo\"]\n");

    EXPECT_EQ(problemsIn(temp), (Strings{
                                        "web/notch.toml:5:18: inputs names unknown project 'nope'",
                                        "web/notch.toml:10:5: inputs names unknown project 'gone'",
                                        "web/notch.toml:14:11: inputs names unknown project 'nope'",
                                        "libs/core/notch.toml:5:11: inputs names unknown project 'typo'",
                                }));
}

TEST(WorkspaceLoaderTest, InputsThatNameAProjectWithoutInputsAreReportedByMemberThenPosition) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"web\", \"core\", \"app\"]\n");
    writeProject(temp, "web", "web",
                 "inputs = [\"src\", \"@core\"]\n"
                 "[targets.build]\n"
                 "command = \"make\"\n"
                 "inputs = [\"@web\", \"@core\"]\n");
    writeProject(temp, "core", "core", "[targets.build]\ncommand = \"make\"\ninputs = [\"src\"]\n");
    writeProject(temp, "app", "app", "[targets.build]\ncommand = \"make\"\ninputs = [\"@core\"]\n");

    EXPECT_EQ(problemsIn(temp), (Strings{
                                        "web/notch.toml:5:18: inputs names project 'core', which has no inputs",
                                        "web/notch.toml:8:19: inputs names project 'core', which has no inputs",
                                        "app/notch.toml:7:11: inputs names project 'core', which has no inputs",
                                }));
}

TEST(WorkspaceLoaderTest, ProblemsWithInputsAreSortedWithOtherUnknownNames) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"web\", \"core\"]\n");
    writeProject(temp, "web", "web",
                 "inputs = [\"@core\"]\n"
                 "[project.uses]\n"
                 "zeta = \"1\"\n"
                 "[targets.build]\n"
                 "command = \"make\"\n"
                 "inputs = [\"@nope\"]\n"
                 "depends_on = [\"gone/build\"]\n");
    writeProject(temp, "core", "core");

    EXPECT_EQ(problemsIn(temp), (Strings{
                                        "web/notch.toml:5:11: inputs names project 'core', which has no inputs",
                                        "web/notch.toml:7:1: uses names unknown project 'zeta'",
                                        "web/notch.toml:10:11: inputs names unknown project 'nope'",
                                        "web/notch.toml:11:15: depends_on names unknown project 'gone'",
                                }));
}

TEST(WorkspaceLoaderTest, OutputsAndPathsThatHoldAnAtSignNameNoProject) {
    const TempDir temp;
    const auto file = writeWorkspace(temp, "[workspace]\nmembers = [\"app\"]\n");
    writeProject(temp, "app", "app",
                 "inputs = [\"./@nope\", \"!./@gone\", \"src/@typo\"]\n"
                 "[targets.build]\n"
                 "command = \"make\"\n"
                 "inputs = [\"./@nope\"]\n"
                 "outputs = [\"@nope\"]\n");

    EXPECT_EQ(memberNames(loadWorkspace(file)), (Strings{"app"}));
}

// Stage 5: cycles across Projects, and lists that cannot run

TEST(WorkspaceLoaderTest, ACycleIsReportedOnceAtTheEntryThatLeadsToItsSecondTarget) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"core\", \"app\"]\n");
    writeProject(temp, "app", "app",
                 "[targets.build]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"lint\", \"core/build\"]\n"
                 "[targets.lint]\n"
                 "command = \"make\"\n");
    writeProject(temp, "core", "core", "[targets.build]\ncommand = \"make\"\ndepends_on = [\"app/build\"]\n");

    EXPECT_EQ(problemsIn(temp), (Strings{"app/notch.toml:7:23: dependency cycle: app/build -> core/build -> app/build"}));
}

TEST(WorkspaceLoaderTest, ACycleCanPassThroughDependenciesInOneProject) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"app\", \"core\"]\n");
    writeProject(temp, "app", "app",
                 "[targets.build]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"core/generate\", \"generate\"]\n"
                 "[targets.generate]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"core/build\"]\n");
    writeProject(temp, "core", "core",
                 "[targets.build]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"app/build\"]\n"
                 "[targets.generate]\n"
                 "command = \"make\"\n");

    EXPECT_EQ(problemsIn(temp), (Strings{"app/notch.toml:7:32: dependency cycle: app/build -> app/generate -> core/build -> app/build"}));
}

TEST(WorkspaceLoaderTest, ACycleStartsWithItsFirstNameAsText) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"a\", \"a-b\"]\n");
    writeProject(temp, "a", "a", "[targets.x]\ncommand = \"make\"\ndepends_on = [\"a-b/x\"]\n");
    writeProject(temp, "a-b", "a-b", "[targets.x]\ncommand = \"make\"\ndepends_on = [\"a/x\"]\n");

    EXPECT_EQ(problemsIn(temp), (Strings{"a-b/notch.toml:7:15: dependency cycle: a-b/x -> a/x -> a-b/x"}));
}

TEST(WorkspaceLoaderTest, CyclesAreReportedInTheMemberOrderOfTheirFirstTargetThenByPosition) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"zulu\", \"net\", \"core\", \"app\"]\n");
    writeProject(temp, "app", "app",
                 "[targets.test]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"core/test\"]\n"
                 "[targets.build]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"core/build\"]\n");
    writeProject(temp, "core", "core",
                 "[targets.test]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"app/test\"]\n"
                 "[targets.build]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"app/build\"]\n");
    writeProject(temp, "net", "net", "[targets.build]\ncommand = \"make\"\ndepends_on = [\"zulu/build\"]\n");
    writeProject(temp, "zulu", "zulu", "[targets.build]\ncommand = \"make\"\ndepends_on = [\"net/build\"]\n");

    EXPECT_EQ(problemsIn(temp), (Strings{
                                        "net/notch.toml:7:15: dependency cycle: net/build -> zulu/build -> net/build",
                                        "app/notch.toml:7:15: dependency cycle: app/test -> core/test -> app/test",
                                        "app/notch.toml:10:15: dependency cycle: app/build -> core/build -> app/build",
                                }));
}

TEST(WorkspaceLoaderTest, AParallelTargetOfAnotherProjectCannotBeListed) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"app\", \"core\"]\n");
    writeProject(temp, "app", "app",
                 "[targets.dev]\n"
                 "parallel = [\"logs\", \"core/dev\"]\n"
                 "[targets.logs]\n"
                 "command = \"make\"\n");
    writeProject(temp, "core", "core",
                 "[targets.dev]\n"
                 "parallel = [\"build\"]\n"
                 "[targets.build]\n"
                 "command = \"make\"\n");

    EXPECT_EQ(problemsIn(temp), (Strings{"app/notch.toml:6:21: parallel lists 'core/dev', which has a 'parallel' list itself"}));
}

TEST(WorkspaceLoaderTest, AnEntryInAnotherProjectThatTheParallelTargetDependsOnIsReported) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"app\", \"core\"]\n");
    writeProject(temp, "app", "app",
                 "[targets.dev]\n"
                 "depends_on = [\"core/test\"]\n"
                 "parallel = [\"core/run\", \"core/build\", \"core/test\"]\n");
    writeProject(temp, "core", "core",
                 "[targets.run]\n"
                 "command = \"make\"\n"
                 "[targets.build]\n"
                 "command = \"make\"\n"
                 "[targets.test]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"build\"]\n");

    EXPECT_EQ(problemsIn(temp), (Strings{
                                        "app/notch.toml:7:25: parallel lists 'core/build', but 'dev' depends on it",
                                        "app/notch.toml:7:39: parallel lists 'core/test', but 'dev' depends on it",
                                }));
}

TEST(WorkspaceLoaderTest, AnEntryThatAnotherEntryDependsOnThroughAThirdProjectIsReported) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"app\", \"api\", \"core\"]\n");
    writeProject(temp, "app", "app",
                 "[targets.dev]\n"
                 "parallel = [\"core/build\", \"api/dev\"]\n");
    writeProject(temp, "api", "api",
                 "[targets.dev]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"core/all\"]\n");
    writeProject(temp, "core", "core",
                 "[targets.all]\n"
                 "parallel = [\"build\"]\n"
                 "[targets.build]\n"
                 "command = \"make\"\n");

    EXPECT_EQ(problemsIn(temp), (Strings{"app/notch.toml:6:13: parallel lists 'core/build', but 'api/dev' depends on it"}));
}

TEST(WorkspaceLoaderTest, AnOwnEntryThatIsBlockedOnlyByWayOfAnotherProjectIsReported) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"app\", \"core\"]\n");
    writeProject(temp, "app", "app",
                 "[targets.dev]\n"
                 "depends_on = [\"core/generate\"]\n"
                 "parallel = [\"logs\", \"server\"]\n"
                 "[targets.all]\n"
                 "parallel = [\"server\", \"client\"]\n"
                 "[targets.client]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"core/generate\"]\n"
                 "[targets.logs]\n"
                 "command = \"make\"\n"
                 "[targets.server]\n"
                 "command = \"make\"\n");
    writeProject(temp, "core", "core",
                 "[targets.generate]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"app/server\"]\n");

    EXPECT_EQ(problemsIn(temp), (Strings{
                                        "app/notch.toml:7:21: parallel lists 'server', but 'dev' depends on it",
                                        "app/notch.toml:9:13: parallel lists 'server', but 'client' depends on it",
                                }));
}

TEST(WorkspaceLoaderTest, AnEntryThatIsDependedOnAcrossProjectsMayBeAService) {
    const TempDir temp;
    const auto file = writeWorkspace(temp, "[workspace]\nmembers = [\"app\", \"core\"]\n");
    writeProject(temp, "app", "app",
                 "[targets.dev]\n"
                 "depends_on = [\"core/mail\"]\n"
                 "parallel = [\"core/mail\", \"bundler\", \"core/server\"]\n"
                 "[targets.bundler]\n"
                 "command = \"make\"\n"
                 "ready = \"true\"\n");
    writeProject(temp, "core", "core",
                 "[targets.mail]\n"
                 "command = \"make\"\n"
                 "ready = \"true\"\n"
                 "[targets.server]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"app/bundler\"]\n");

    const Workspace workspace = loadWorkspace(file);

    EXPECT_EQ(memberNames(workspace), (Strings{"app", "core"}));
}

TEST(WorkspaceLoaderTest, AnEntryThatAServiceInAnotherProjectDependsOnIsReported) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"app\", \"core\"]\n");
    writeProject(temp, "app", "app",
                 "[targets.dev]\n"
                 "parallel = [\"build\", \"core/mail\"]\n"
                 "[targets.build]\n"
                 "command = \"make\"\n");
    writeProject(temp, "core", "core",
                 "[targets.mail]\n"
                 "command = \"make\"\n"
                 "ready = \"true\"\n"
                 "depends_on = [\"app/build\"]\n");

    EXPECT_EQ(problemsIn(temp), (Strings{"app/notch.toml:6:13: parallel lists 'build', but 'core/mail' depends on it"}));
}

TEST(WorkspaceLoaderTest, ACycleThroughAServiceIsReported) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"app\", \"core\"]\n");
    writeProject(temp, "app", "app",
                 "[targets.seed]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"core/mail\"]\n");
    writeProject(temp, "core", "core",
                 "[targets.mail]\n"
                 "command = \"make\"\n"
                 "ready = \"true\"\n"
                 "depends_on = [\"app/seed\"]\n");

    EXPECT_EQ(problemsIn(temp), (Strings{"app/notch.toml:7:15: dependency cycle: app/seed -> core/mail -> app/seed"}));
}

TEST(WorkspaceLoaderTest, AnEntryThatIsAParallelTargetAndMustFinishFirstGetsOneProblem) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"app\", \"core\"]\n");
    writeProject(temp, "app", "app",
                 "[targets.dev]\n"
                 "depends_on = [\"core/dev\"]\n"
                 "parallel = [\"core/dev\"]\n");
    writeProject(temp, "core", "core",
                 "[targets.dev]\n"
                 "parallel = [\"build\"]\n"
                 "[targets.build]\n"
                 "command = \"make\"\n");

    EXPECT_EQ(problemsIn(temp), (Strings{"app/notch.toml:7:13: parallel lists 'core/dev', which has a 'parallel' list itself"}));
}

TEST(WorkspaceLoaderTest, ACycleThroughParallelIsReportedAtTheEntryThatLeadsToItsSecondTarget) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"core\", \"app\"]\n");
    writeProject(temp, "core", "core",
                 "[targets.build]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"app/dev\"]\n");
    writeProject(temp, "app", "app",
                 "[targets.dev]\n"
                 "parallel = [\"logs\", \"core/build\"]\n"
                 "[targets.logs]\n"
                 "command = \"make\"\n");

    EXPECT_EQ(problemsIn(temp), (Strings{"app/notch.toml:6:21: dependency cycle: app/dev -> core/build -> app/dev"}));
}

TEST(WorkspaceLoaderTest, ACycleThatBothListsLeadToIsReportedAtTheDependency) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"app\", \"core\"]\n");
    writeProject(temp, "app", "app",
                 "[targets.dev]\n"
                 "parallel = [\"core/build\"]\n"
                 "depends_on = [\"core/build\"]\n");
    writeProject(temp, "core", "core",
                 "[targets.build]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"app/dev\"]\n");

    EXPECT_EQ(problemsIn(temp), (Strings{
                                        "app/notch.toml:6:13: parallel lists 'core/build', but 'dev' depends on it",
                                        "app/notch.toml:7:15: dependency cycle: app/dev -> core/build -> app/dev",
                                }));
}

TEST(WorkspaceLoaderTest, ACycleFollowsDependenciesBeforeParallel) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"app\", \"core\"]\n");
    writeProject(temp, "app", "app",
                 "[targets.dev]\n"
                 "parallel = [\"core/a\"]\n"
                 "depends_on = [\"core/b\"]\n");
    writeProject(temp, "core", "core",
                 "[targets.a]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"app/dev\"]\n"
                 "[targets.b]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"app/dev\"]\n");

    EXPECT_EQ(problemsIn(temp), (Strings{"app/notch.toml:7:15: dependency cycle: app/dev -> core/b -> app/dev"}));
}

TEST(WorkspaceLoaderTest, ListsThatCannotRunAndCyclesAreReportedByMemberThenPosition) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"web\", \"app\"]\n");
    writeProject(temp, "app", "app",
                 "[targets.dev]\n"
                 "parallel = [\"web/all\"]\n"
                 "[project.bundles]\n"
                 "web = \"1.0.0\"\n"
                 "[targets.build]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"web/build\"]\n"
                 "[targets.check]\n"
                 "depends_on = [\"web/lint\"]\n"
                 "parallel = [\"web/lint\"]\n");
    writeProject(temp, "web", "web",
                 "[project.bundles]\n"
                 "app = \"1.0.0\"\n"
                 "[targets.all]\n"
                 "parallel = [\"lint\"]\n"
                 "[targets.lint]\n"
                 "command = \"make\"\n"
                 "[targets.build]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"app/build\"]\n"
                 "[targets.zip]\n"
                 "parallel = [\"app/dev\"]\n");

    EXPECT_EQ(problemsIn(temp), (Strings{
                                        "web/notch.toml:15:13: parallel lists 'app/dev', which has a 'parallel' list itself",
                                        "app/notch.toml:6:13: parallel lists 'web/all', which has a 'parallel' list itself",
                                        "app/notch.toml:8:1: bundle cycle: app -> web -> app",
                                        "app/notch.toml:11:15: dependency cycle: app/build -> web/build -> app/build",
                                        "app/notch.toml:14:13: parallel lists 'web/lint', but 'check' depends on it",
                                }));
}

TEST(WorkspaceLoaderTest, TwoProjectsThatBundleEachOtherAreReportedOnceInTheFirstByName) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"types\", \"core\", \"api\"]\n");
    writeProject(temp, "types", "types", "[project.bundles]\napi = \"1.0.0\"\n");
    writeProject(temp, "core", "core");
    writeProject(temp, "api", "api", "[project.bundles]\ncore = \"1.0.0\"\ntypes = \"1.0.0\"\n");

    EXPECT_EQ(problemsIn(temp), (Strings{"api/notch.toml:7:1: bundle cycle: api -> types -> api"}));
}

TEST(WorkspaceLoaderTest, ABundleCycleOfThreeProjectsNamesThemInOrder) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"types\", \"sdk\", \"api\"]\n");
    writeProject(temp, "types", "types", "[project.bundles]\nsdk = \"1.0.0\"\n");
    writeProject(temp, "sdk", "sdk", "[project.bundles]\napi = \"1.0.0\"\n");
    writeProject(temp, "api", "api", "[project.bundles]\ntypes = \"1.0.0\"\n");

    EXPECT_EQ(problemsIn(temp), (Strings{"api/notch.toml:6:1: bundle cycle: api -> types -> sdk -> api"}));
}

TEST(WorkspaceLoaderTest, SeparateBundleCyclesAreReportedInTheMemberOrderOfTheirFirstProject) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"zulu\", \"net\", \"core\", \"app\"]\n");
    writeProject(temp, "zulu", "zulu", "[project.bundles]\nnet = \"1.0.0\"\n");
    writeProject(temp, "net", "net", "[project.bundles]\nzulu = \"1.0.0\"\n");
    writeProject(temp, "core", "core", "[project.bundles]\napp = \"1.0.0\"\n");
    writeProject(temp, "app", "app", "[project.bundles]\ncore = \"1.0.0\"\n");

    EXPECT_EQ(problemsIn(temp), (Strings{
                                        "net/notch.toml:6:1: bundle cycle: net -> zulu -> net",
                                        "app/notch.toml:6:1: bundle cycle: app -> core -> app",
                                }));
}

TEST(WorkspaceLoaderTest, BundleCyclesAndDependencyCyclesOfAMemberAreReportedByPosition) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"app\", \"core\"]\n");
    writeProject(temp, "app", "app",
                 "[targets.build]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"core/build\"]\n"
                 "[project.bundles]\n"
                 "core = \"1.0.0\"\n"
                 "[targets.test]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"core/test\"]\n");
    writeProject(temp, "core", "core",
                 "[project.bundles]\n"
                 "app = \"1.0.0\"\n"
                 "[targets.build]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"app/build\"]\n"
                 "[targets.test]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"app/test\"]\n");

    EXPECT_EQ(problemsIn(temp), (Strings{
                                        "app/notch.toml:7:15: dependency cycle: app/build -> core/build -> app/build",
                                        "app/notch.toml:9:1: bundle cycle: app -> core -> app",
                                        "app/notch.toml:12:15: dependency cycle: app/test -> core/test -> app/test",
                                }));
}

TEST(WorkspaceLoaderTest, AChainOfBundlesIsNoCycle) {
    const TempDir temp;
    const auto file = writeWorkspace(temp, "[workspace]\nmembers = [\"api\", \"types\", \"sdk\"]\n");
    writeProject(temp, "api", "api", "[project.bundles]\ntypes = \"1.0.0\"\n");
    writeProject(temp, "types", "types");
    writeProject(temp, "sdk", "sdk", "[project.bundles]\napi = \"1.0.0\"\ntypes = \"1.0.0\"\n");

    EXPECT_EQ(memberNames(loadWorkspace(file)), (Strings{"api", "types", "sdk"}));
}

TEST(WorkspaceLoaderTest, ProjectsMayUseEachOther) {
    const TempDir temp;
    const auto file = writeWorkspace(temp, "[workspace]\nmembers = [\"web\", \"api\"]\n");
    writeProject(temp, "web", "web", "[project.uses]\napi = \"1\"\n");
    writeProject(temp, "api", "api", "[project.uses]\nweb = \"1\"\n");

    EXPECT_EQ(memberNames(loadWorkspace(file)), (Strings{"web", "api"}));
}

TEST(WorkspaceLoaderTest, AProjectMayBundleOneThatUsesIt) {
    const TempDir temp;
    const auto file = writeWorkspace(temp, "[workspace]\nmembers = [\"api\", \"types\"]\n");
    writeProject(temp, "api", "api", "[project.bundles]\ntypes = \"1.0.0\"\n");
    writeProject(temp, "types", "types", "[project.uses]\napi = \"1\"\n");

    EXPECT_EQ(memberNames(loadWorkspace(file)), (Strings{"api", "types"}));
}

TEST(WorkspaceLoaderTest, AnUnknownBundledProjectHidesBundleCycles) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"api\", \"types\"]\n");
    writeProject(temp, "api", "api", "[project.bundles]\ntypes = \"1.0.0\"\n");
    writeProject(temp, "types", "types", "[project.bundles]\napi = \"1.0.0\"\nnope = \"1.0.0\"\n");

    EXPECT_EQ(problemsIn(temp), (Strings{"types/notch.toml:7:1: bundles names unknown project 'nope'"}));
}

TEST(WorkspaceLoaderTest, TwoProjectsWhoseInputsNameEachOtherAreReportedOnceInTheFirstByName) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"types\", \"core\", \"api\"]\n");
    writeProject(temp, "types", "types", "inputs = [\"@api\"]\n");
    writeProject(temp, "core", "core", "inputs = [\"src\"]\n");
    writeProject(temp, "api", "api", "inputs = [\"src\", \"@core\", \"@types\"]\n");

    EXPECT_EQ(problemsIn(temp), (Strings{"api/notch.toml:5:27: inputs cycle: api -> types -> api"}));
}

TEST(WorkspaceLoaderTest, AnInputsCycleOfThreeProjectsNamesThemInOrder) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"types\", \"sdk\", \"api\"]\n");
    writeProject(temp, "types", "types", "inputs = [\"@sdk\"]\n");
    writeProject(temp, "sdk", "sdk", "inputs = [\"@api\"]\n");
    writeProject(temp, "api", "api", "inputs = [\"@types\"]\n");

    EXPECT_EQ(problemsIn(temp), (Strings{"api/notch.toml:5:11: inputs cycle: api -> types -> sdk -> api"}));
}

TEST(WorkspaceLoaderTest, InputsCyclesFollowTheEntriesInFileOrder) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"api\", \"core\", \"types\"]\n");
    writeProject(temp, "api", "api", "inputs = [\"@types\", \"@core\"]\n");
    writeProject(temp, "core", "core", "inputs = [\"@api\"]\n");
    writeProject(temp, "types", "types", "inputs = [\"@api\"]\n");

    EXPECT_EQ(problemsIn(temp), (Strings{"api/notch.toml:5:11: inputs cycle: api -> types -> api"}));
}

TEST(WorkspaceLoaderTest, InputsCyclesAreSortedWithOtherCyclesByMemberThenPosition) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"net\", \"zulu\", \"app\", \"core\"]\n");
    writeProject(temp, "net", "net", "inputs = [\"@zulu\"]\n");
    writeProject(temp, "zulu", "zulu", "inputs = [\"@net\"]\n");
    writeProject(temp, "app", "app",
                 "inputs = [\"@core\"]\n"
                 "[targets.build]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"core/build\"]\n"
                 "[project.bundles]\n"
                 "core = \"1.0.0\"\n");
    writeProject(temp, "core", "core",
                 "inputs = [\"@app\"]\n"
                 "[project.bundles]\n"
                 "app = \"1.0.0\"\n"
                 "[targets.build]\n"
                 "command = \"make\"\n"
                 "depends_on = [\"app/build\"]\n");

    EXPECT_EQ(problemsIn(temp), (Strings{
                                        "net/notch.toml:5:11: inputs cycle: net -> zulu -> net",
                                        "app/notch.toml:5:11: inputs cycle: app -> core -> app",
                                        "app/notch.toml:8:15: dependency cycle: app/build -> core/build -> app/build",
                                        "app/notch.toml:10:1: bundle cycle: app -> core -> app",
                                }));
}

TEST(WorkspaceLoaderTest, ProjectsThatIncludeTheSameInputsFormNoCycle) {
    const TempDir temp;
    const auto file = writeWorkspace(temp, "[workspace]\nmembers = [\"app\", \"left\", \"right\", \"base\"]\n");
    writeProject(temp, "app", "app", "inputs = [\"@left\", \"@right\"]\n");
    writeProject(temp, "left", "left", "inputs = [\"@base\"]\n");
    writeProject(temp, "right", "right", "inputs = [\"@base\"]\n");
    writeProject(temp, "base", "base", "inputs = [\"src\"]\n");

    EXPECT_EQ(memberNames(loadWorkspace(file)), (Strings{"app", "left", "right", "base"}));
}

TEST(WorkspaceLoaderTest, InputsOfTargetsFormNoCycle) {
    const TempDir temp;
    const auto file = writeWorkspace(temp, "[workspace]\nmembers = [\"app\", \"core\"]\n");
    writeProject(temp, "app", "app", "inputs = [\"src\"]\n[targets.build]\ncommand = \"make\"\ninputs = [\"@core\"]\n");
    writeProject(temp, "core", "core", "inputs = [\"@app\"]\n[targets.build]\ncommand = \"make\"\ninputs = [\"@app\"]\n");

    EXPECT_EQ(memberNames(loadWorkspace(file)), (Strings{"app", "core"}));
}

TEST(WorkspaceLoaderTest, AProblemWithTheNamesInInputsHidesInputsCycles) {
    const TempDir temp;
    writeWorkspace(temp, "[workspace]\nmembers = [\"api\", \"types\"]\n");
    writeProject(temp, "api", "api", "inputs = [\"@types\"]\n");
    writeProject(temp, "types", "types", "inputs = [\"@api\", \"@nope\"]\n");

    EXPECT_EQ(problemsIn(temp), (Strings{"types/notch.toml:5:19: inputs names unknown project 'nope'"}));
}

}  // namespace
}  // namespace notch
