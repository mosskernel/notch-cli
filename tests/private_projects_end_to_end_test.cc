// End-to-end tests of private Projects (spec 0017), through run, on real folders and
// repositories.

#include <filesystem>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

#include "notch/cli.h"
#include "notch/files.h"
#include "notch/process.h"
#include "workspace_test_support.h"

namespace notch {
namespace {

// The start of a Project file for name without a tag, so with the default Tag pattern
// unless version is "private". It ends in the [project] table, on line 3.
std::string projectTable(const std::string &name, const std::string &version) {
    return "[project]\nname = \"" + name + "\"\nversion = \"" + version + "\"\n";
}

// The table of the Target build, whose Step adds name to log.txt in the Workspace root,
// for a Project whose root is a folder in that. more holds further lines of the table.
std::string loggingBuild(const std::string &name, const std::string &more = "") {
    return "[targets.build]\ncommand = \"echo " + name + " >> ../log.txt\"\n" + more;
}

class PrivateProjectsEndToEndTest : public WorkspaceFolderTest {
protected:
    // Commits the Project file of api 1.4.0 in folder, which asks for no Bump, and puts
    // its Version tag on that commit.
    void addApi(const std::filesystem::path &folder) const {
        commitProjectFile(folder, projectTable("api", "1.4.0"));
        git(folder, {"tag", "v1.4.0"});
    }

    // Commits the Project file of the private Project name in folder. relationships
    // follows its version.
    void addPrivate(const std::filesystem::path &folder, const std::string &name, std::string_view relationships = "") const {
        commitProjectFile(folder, projectTable(name, "private") + std::string(relationships));
    }

    // What the Steps of loggingBuild wrote since the last call.
    std::string takeLog() const {
        const std::filesystem::path log = root() / "log.txt";
        if (!std::filesystem::exists(log)) return "";

        const std::string text = readFile(log);
        std::filesystem::remove(log);
        return text;
    }
};

// Project file and Workspace

TEST_F(PrivateProjectsEndToEndTest, ProblemsInAPrivateProjectFileAreAllReported) {
    const std::string file = work_.write("notch.toml", projectTable("contracts", "private") + "tag = \"v{version}\"\nbundles = {}\n").string();

    const Result result = notch({"project"});

    EXPECT_EQ(result.exit_code, kExitProject);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err,
              file + ":4:1: tag cannot be used in a private project, which has no version tags\n" +
                      file + ":5:1: bundles cannot be used in a private project, which has no version to raise\n");
}

TEST_F(PrivateProjectsEndToEndTest, RelationshipsWithAPrivateProjectStopEveryCommandThatReadsTheWorkspace) {
    writeWorkspace(R"("api", "web", "contracts")");
    const std::string api = work_.write("api/notch.toml", projectTable("api", "1.4.0") + "bundles.contracts = \"1.0.0\"\n").string();
    const std::string web = work_.write("web/notch.toml", projectTable("web", "2.0.0") + "uses.contracts = \"1\"\n").string();
    work_.write("contracts/notch.toml", projectTable("contracts", "private"));

    for (const Args &args : {Args{"workspace"}, Args{"version", "--all"}, Args{"run", "--all", "build"}}) {
        SCOPED_TRACE(args.front());

        const Result result = notch(args);

        EXPECT_EQ(result.exit_code, kExitProject);
        EXPECT_EQ(result.out, "");
        EXPECT_EQ(result.err,
                  api + ":4:9: bundles names project 'contracts', which is private and has no version\n" +
                          web + ":4:6: uses names project 'contracts', which is private and has no version\n");
    }
}

TEST_F(PrivateProjectsEndToEndTest, ProjectAndWorkspacePrintPrivateWhereAVersionGoes) {
    writeWorkspace(R"("apps/api", "libs/contracts")");
    work_.write("apps/api/notch.toml", projectTable("api", "1.4.0"));
    work_.write("libs/contracts/notch.toml", projectTable("contracts", "private"));

    const Result project = runIn(root() / "libs/contracts", {"project"});
    const Result workspace = notch({"workspace"});

    EXPECT_EQ(project.exit_code, kExitOk) << project.err;
    EXPECT_TRUE(project.out.starts_with("name: contracts\nversion: private\nroot: ")) << project.out;
    EXPECT_EQ(workspace.exit_code, kExitOk) << workspace.err;
    EXPECT_TRUE(workspace.out.ends_with(
            "\nprojects:\n"
            "  api        1.4.0    apps/api\n"
            "  contracts  private  libs/contracts\n"))
            << workspace.out;
}

// notch run

TEST_F(PrivateProjectsEndToEndTest, RunTreatsAPrivateProjectLikeAnyOther) {
    if (findShell().kind == ShellKind::kCmd) GTEST_SKIP() << "these Steps use sh syntax";

    writeWorkspace(R"("api", "contracts")");
    work_.write("api/notch.toml", projectTable("api", "1.4.0") + loggingBuild("api", "depends_on = [\"contracts/build\"]\n"));
    work_.write("contracts/notch.toml", projectTable("contracts", "private") + loggingBuild("contracts"));

    const Result own = runIn(root() / "contracts", {"run", "build"});
    EXPECT_EQ(own.exit_code, kExitOk) << own.err;
    EXPECT_EQ(takeLog(), "contracts\n");

    const Result dependency = runIn(root() / "api", {"run", "build"});
    EXPECT_EQ(dependency.exit_code, kExitOk) << dependency.err;
    EXPECT_EQ(takeLog(), "contracts\napi\n");

    work_.write("api/notch.toml", projectTable("api", "1.4.0") + loggingBuild("api"));
    const Result all = notch({"run", "--all", "build"});
    EXPECT_EQ(all.exit_code, kExitOk) << all.err;
    EXPECT_EQ(takeLog(), "api\ncontracts\n");
}

TEST_F(PrivateProjectsEndToEndTest, AChangedSharedInputOfAPrivateProjectRunsTheTargetThatIncludesItAgain) {
    if (findShell().kind == ShellKind::kCmd) GTEST_SKIP() << "these Steps use sh syntax";

    writeWorkspace(R"("api", "contracts")");
    work_.write("api/notch.toml", projectTable("api", "1.4.0") + loggingBuild("api", "inputs = [\"@contracts\"]\n"));
    work_.write("contracts/notch.toml", projectTable("contracts", "private") + "inputs = [\"src/**\"]\n");
    work_.write("contracts/src/a.ts", "1");
    const auto build = [this] {
        const Result result = runIn(root() / "api", {"run", "build"});
        EXPECT_EQ(result.exit_code, kExitOk) << result.err;
        return takeLog();
    };

    EXPECT_EQ(build(), "api\n");
    EXPECT_EQ(build(), "");

    work_.write("contracts/src/a.ts", "2");
    EXPECT_EQ(build(), "api\n");
    EXPECT_EQ(build(), "");
}

// notch version

TEST_F(PrivateProjectsEndToEndTest, AllVersionsOnlyTheVersionedProjectAndSaysNothingAboutTheOthers) {
    writeWorkspace(R"("contracts", "api", "e2e")");
    addRepository("");
    addPrivate("contracts", "contracts");
    addPrivate("e2e", "e2e");
    addApi("api");
    commit("feat: a", "contracts");
    commit("fix: b", "e2e");
    commit("feat: c", "api");
    const std::string contracts = readFile(root() / "contracts/notch.toml");
    const std::string e2e = readFile(root() / "e2e/notch.toml");

    const Result written = notch({"version", "--all"});

    EXPECT_EQ(written.exit_code, kExitOk);
    EXPECT_EQ(written.out, "api: 1.4.0 -> 1.5.0\n");
    EXPECT_EQ(written.err, "");
    EXPECT_EQ(git("", {"status", "--porcelain", "--untracked-files=all"}), " M api/notch.toml\n?? api/CHANGELOG.md\n?? notch-workspace.toml\n");

    git("", {"checkout", "--quiet", "--", "."});
    std::filesystem::remove(root() / "api/CHANGELOG.md");
    const Result released = notch({"version", "--all", "--release"});

    EXPECT_EQ(released.exit_code, kExitOk);
    EXPECT_TRUE(released.out.starts_with("api: 1.4.0 -> 1.5.0\n")) << released.out;
    EXPECT_EQ(released.out.find("contracts"), std::string::npos) << released.out;
    EXPECT_EQ(released.out.find("e2e"), std::string::npos) << released.out;
    EXPECT_EQ(released.err, "");
    EXPECT_EQ(filesInHead(""), "api/CHANGELOG.md\napi/notch.toml\n");
    EXPECT_EQ(git("", {"tag", "--points-at", "HEAD"}), "v1.5.0\n");
    EXPECT_EQ(readFile(root() / "contracts/notch.toml"), contracts);
    EXPECT_EQ(readFile(root() / "e2e/notch.toml"), e2e);
    EXPECT_FALSE(hasChangelog("contracts"));
    EXPECT_FALSE(hasChangelog("e2e"));
}

TEST_F(PrivateProjectsEndToEndTest, APrivateProjectInNoRepositoryDoesNotStopAll) {
    writeWorkspace(R"("api", "contracts")");
    work_.write("contracts/notch.toml", projectTable("contracts", "private"));
    addRepository("api");
    addApi("api");
    commit("feat: a", "api");

    const Result result = notch({"version", "--all"});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "api: 1.4.0 -> 1.5.0\n");
    EXPECT_EQ(result.err, "");
}

TEST_F(PrivateProjectsEndToEndTest, APrivateProjectOutsideAVersionedOneGivesItNoBump) {
    writeWorkspace(R"("api", "contracts")");
    addRepository("");
    addPrivate("contracts", "contracts");
    addApi("api");
    commit("feat: only contracts", "contracts");
    const std::string before = snapshot();

    const Result nothing = notch({"version", "--all"});

    EXPECT_EQ(nothing.exit_code, kExitNothingToRelease);
    EXPECT_EQ(nothing.out, "");
    EXPECT_EQ(nothing.err, "notch: api: no releasable commits since v1.4.0\n");
    EXPECT_EQ(snapshot(), before);

    const std::string shared = work_.write("contracts/shared.txt", "1").string();
    git("", {"add", "--", shared});
    const std::string both = commit("feat: both", "api");

    const Result raised = notch({"version", "--all"});

    EXPECT_EQ(raised.exit_code, kExitOk);
    EXPECT_EQ(raised.out, "api: 1.4.0 -> 1.5.0\n");
    EXPECT_EQ(raised.err, "");
    const std::string changelog = changelogIn("api");
    EXPECT_NE(changelog.find("both (" + hash7(both) + ")"), std::string::npos) << changelog;
    EXPECT_EQ(changelog.find("only contracts"), std::string::npos) << changelog;
}

TEST_F(PrivateProjectsEndToEndTest, ACommitInANestedPrivateProjectCountsForTheOuterOne) {
    writeWorkspace(R"("api", "api/contracts")");
    addRepository("");
    addPrivate("api/contracts", "contracts");
    addApi("api");
    const std::string hash = commit("feat: only contracts", "api/contracts");

    const Result plain = runIn(root() / "api", {"version", "--dry-run"});
    const Result all = notch({"version", "--all"});

    EXPECT_EQ(plain.exit_code, kExitOk) << plain.err;
    EXPECT_TRUE(plain.out.starts_with("1.4.0 -> 1.5.0\n")) << plain.out;
    EXPECT_EQ(all.exit_code, kExitOk);
    EXPECT_EQ(all.out, "api: 1.4.0 -> 1.5.0\n");
    EXPECT_EQ(all.err, "");
    const std::string changelog = changelogIn("api");
    EXPECT_NE(changelog.find("only contracts (" + hash7(hash) + ")"), std::string::npos) << changelog;
    EXPECT_FALSE(hasChangelog("api/contracts"));
}

TEST_F(PrivateProjectsEndToEndTest, AVersionedProjectBetweenOrBelowPrivateOnesKeepsItsOwnCommits) {
    addRepository("");
    // api > libs (private) > core (versioned) > fixtures (private)
    addPrivate("api/libs", "libs");
    commitProjectFile("api/libs/core", projectTable("core", "1.0.0") + "tag = \"core@{version}\"\n");
    git("", {"tag", "core@1.0.0"});
    addPrivate("api/libs/core/fixtures", "fixtures");
    addApi("api");
    commit("feat: only core", "api/libs/core");
    commit("feat: only fixtures", "api/libs/core/fixtures");

    const Result api = runIn(root() / "api", {"version", "--dry-run"});
    const Result core = runIn(root() / "api/libs/core", {"version", "--dry-run"});

    EXPECT_EQ(api.exit_code, kExitNothingToRelease) << api.out;
    EXPECT_EQ(core.exit_code, kExitOk) << core.err;
    EXPECT_NE(core.out.find("only core"), std::string::npos) << core.out;
    EXPECT_NE(core.out.find("only fixtures"), std::string::npos) << core.out;

    commit("fix: only libs", "api/libs");
    const Result raised = runIn(root() / "api", {"version", "--dry-run"});

    EXPECT_EQ(raised.exit_code, kExitOk) << raised.err;
    EXPECT_TRUE(raised.out.starts_with("1.4.0 -> 1.4.1\n")) << raised.out;
    EXPECT_EQ(raised.out.find("only core"), std::string::npos) << raised.out;
    EXPECT_EQ(raised.out.find("only fixtures"), std::string::npos) << raised.out;
}

TEST_F(PrivateProjectsEndToEndTest, ANestedProjectFileThatDoesNotParseIsNotPrivate) {
    addRepository("");
    addApi("api");
    commitProjectFile("api/fixture", "version = \"private\"\n[project\n");
    commit("feat: only the fixture", "api/fixture");

    const Result result = runIn(root() / "api", {"version"});

    EXPECT_EQ(result.exit_code, kExitNothingToRelease) << result.out;
    EXPECT_EQ(result.err, "notch: no releasable commits since v1.4.0\n");
}

TEST_F(PrivateProjectsEndToEndTest, OnlyPrivateProjectsHaveNothingToRelease) {
    writeWorkspace(R"("contracts", "e2e")");
    addRepository("");
    addPrivate("contracts", "contracts");
    addPrivate("e2e", "e2e");
    commit("feat: a", "contracts");
    const std::string before = snapshot();

    const Result text = notch({"version", "--all"});
    const Result json = notch({"version", "--all", "--json"});

    EXPECT_EQ(text.exit_code, kExitNothingToRelease);
    EXPECT_EQ(text.out, "");
    EXPECT_EQ(text.err, "notch: every project of the workspace is private\n");
    EXPECT_EQ(json.exit_code, kExitNothingToRelease);
    EXPECT_EQ(json.out, "{\"projects\":[]}\n");
    EXPECT_EQ(json.err, text.err);
    EXPECT_EQ(snapshot(), before);
}

TEST_F(PrivateProjectsEndToEndTest, APrivateProjectIsWarnedAboutANewMajorVersionOfOneItUses) {
    writeWorkspace(R"("api", "e2e")");
    addRepository("");
    addPrivate("e2e", "e2e", "uses.api = \"1\"\n");
    addApi("api");
    const std::string e2e = readFile(root() / "e2e/notch.toml");

    commit("feat: a", "api");
    const Result minor = notch({"version", "--all", "--dry-run"});
    commit("feat!: b", "api");
    const Result major = notch({"version", "--all"});

    EXPECT_EQ(minor.exit_code, kExitOk);
    EXPECT_EQ(minor.err, "");
    EXPECT_EQ(major.exit_code, kExitOk);
    EXPECT_EQ(major.out, "api: 1.4.0 -> 2.0.0\n");
    EXPECT_EQ(major.err, "notch: warning: e2e uses api 1, but api is at 2.0.0; once e2e works with it, set api = \"2\" in its [project.uses]\n");
    EXPECT_EQ(readFile(root() / "e2e/notch.toml"), e2e);
}

}  // namespace
}  // namespace notch
