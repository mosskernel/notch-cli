// Tests of printWorkspace, on Workspaces built by hand.
#include "notch/workspace_printer.h"

#include <filesystem>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "notch/project.h"
#include "notch/workspace.h"

namespace notch {
namespace {

Target target(const std::string &name, const std::string &description) {
    Target result;
    result.name = name;
    result.description = description;
    result.steps = {"make " + name};

    return result;
}

// A Member in folder, which is relative to the Workspace root; empty is the root itself.
// Its paths have the platform's own separators, as loaded ones do.
Project member(const std::string &name, const std::string &version, const std::string &folder, const std::vector<Target> &targets) {
    Project result;
    result.file = (std::filesystem::path("/home/me/work") / folder / "notch.toml").make_preferred();
    result.root = result.file.parent_path();
    result.name = name;
    result.version = version;
    for (const Target &target : targets) {
        result.targets.emplace(target.name, target);
    }

    return result;
}

// A Member without Targets, in the folder with its own name.
Project relatedMember(const std::string &name, const std::string &version, const std::vector<Relationship> &bundles, const std::vector<Relationship> &uses) {
    Project result = member(name, version, name, {});
    result.bundles = bundles;
    result.uses = uses;

    return result;
}

// The root and file are printed as spelled here, so they read the same on every platform.
Workspace workspace(std::vector<Project> projects) {
    Workspace result;
    result.file = std::filesystem::path("/home/me/work/notch-workspace.toml");
    result.root = result.file.parent_path();
    result.projects = std::move(projects);

    return result;
}

std::string print(const Workspace &workspace) {
    std::ostringstream out;
    printWorkspace(workspace, out);

    return out.str();
}

TEST(WorkspacePrinterTest, PrintsTheSpecExampleExactly) {
    const Workspace example = workspace({
            member("app", "1.4.0", "app", {target("generate", ""), target("build", "Build the app")}),
            member("core", "0.12.1", "libs/core", {target("build", "")}),
    });

    const std::string output = print(example);

    EXPECT_EQ(output,
              "root: /home/me/work\n"
              "file: /home/me/work/notch-workspace.toml\n"
              "\n"
              "projects:\n"
              "  app   1.4.0   app\n"
              "    build     Build the app\n"
              "    generate\n"
              "  core  0.12.1  libs/core\n"
              "    build\n");
}

TEST(WorkspacePrinterTest, WithoutMembersPrintsProjectsNone) {
    const std::string output = print(workspace({}));

    EXPECT_EQ(output,
              "root: /home/me/work\n"
              "file: /home/me/work/notch-workspace.toml\n"
              "\n"
              "projects: none\n");
}

TEST(WorkspacePrinterTest, AProjectWithoutTargetsHasOnlyItsOwnLine) {
    const Workspace mixed = workspace({
            member("docs", "1.0.0", "docs", {}),
            member("app", "1.0.0", "app", {target("build", "")}),
    });

    const std::string output = print(mixed);

    EXPECT_EQ(output,
              "root: /home/me/work\n"
              "file: /home/me/work/notch-workspace.toml\n"
              "\n"
              "projects:\n"
              "  docs  1.0.0  docs\n"
              "  app   1.0.0  app\n"
              "    build\n");
}

TEST(WorkspacePrinterTest, TheWorkspaceRootIsPrintedAsADot) {
    const Workspace shared = workspace({
            member("all", "1.0.0", "", {}),
            member("core", "1.0.0", "libs/cpp/core", {}),
    });

    const std::string output = print(shared);

    EXPECT_EQ(output,
              "root: /home/me/work\n"
              "file: /home/me/work/notch-workspace.toml\n"
              "\n"
              "projects:\n"
              "  all   1.0.0  .\n"
              "  core  1.0.0  libs/cpp/core\n");
}

TEST(WorkspacePrinterTest, NamesAndVersionsArePaddedToTheLongestOfAnyMember) {
    const Workspace uneven = workspace({
            member("long-name", "1.0.0", "a", {}),
            member("x", "1.0.0-rc.1", "b", {}),
            member("mid", "2.0.0", "c", {}),
    });

    const std::string output = print(uneven);

    EXPECT_EQ(output,
              "root: /home/me/work\n"
              "file: /home/me/work/notch-workspace.toml\n"
              "\n"
              "projects:\n"
              "  long-name  1.0.0       a\n"
              "  x          1.0.0-rc.1  b\n"
              "  mid        2.0.0       c\n");
}

TEST(WorkspacePrinterTest, APrivateProjectPrintsPrivateInTheVersionColumn) {
    const Workspace mixed = workspace({
            member("api", "1.4.0", "apps/api", {}),
            member("contracts", "private", "libs/contracts", {}),
    });

    const std::string output = print(mixed);

    EXPECT_EQ(output,
              "root: /home/me/work\n"
              "file: /home/me/work/notch-workspace.toml\n"
              "\n"
              "projects:\n"
              "  api        1.4.0    apps/api\n"
              "  contracts  private  libs/contracts\n");
}

TEST(WorkspacePrinterTest, TargetNamesArePaddedPerProject) {
    const Workspace uneven = workspace({
            member("app", "1.0.0", "app", {target("a", "First"), target("lint:format", "")}),
            member("core", "1.0.0", "core", {target("b", "Second")}),
    });

    const std::string output = print(uneven);

    EXPECT_EQ(output,
              "root: /home/me/work\n"
              "file: /home/me/work/notch-workspace.toml\n"
              "\n"
              "projects:\n"
              "  app   1.0.0  app\n"
              "    a            First\n"
              "    lint:format\n"
              "  core  1.0.0  core\n"
              "    b  Second\n");
}

TEST(WorkspacePrinterTest, RelationshipsFollowTheFolder) {
    const Workspace related = workspace({
            relatedMember("types", "1.2.0", {}, {}),
            relatedMember("api", "1.4.0", {{"types", "1.2.0"}}, {}),
            relatedMember("web", "2.0.0", {}, {{"api", "1"}}),
            relatedMember("admin", "0.3.0", {{"types", "1.2.0"}}, {{"api", "1"}, {"auth", "3"}}),
            relatedMember("auth", "3.1.0", {}, {}),
    });

    const std::string output = print(related);

    EXPECT_EQ(output,
              "root: /home/me/work\n"
              "file: /home/me/work/notch-workspace.toml\n"
              "\n"
              "projects:\n"
              "  types  1.2.0  types\n"
              "  api    1.4.0  api  (bundles types 1.2.0)\n"
              "  web    2.0.0  web  (uses api 1)\n"
              "  admin  0.3.0  admin  (bundles types 1.2.0; uses api 1, auth 3)\n"
              "  auth   3.1.0  auth\n");
}

TEST(WorkspacePrinterTest, PrintsTheMainProjectSpecExample) {
    Project axon = member("axon", "0.2.0", "kernel", {});
    axon.is_main = true;

    Project cursor = member("cursor", "0.1.0", "plugins/cursor", {});
    cursor.uses = {{"axon", "0"}};

    Project app = member("app", "1.4.0", "app", {});
    app.is_main = true;
    app.bundles = {{"types", "1.2.0"}};
    app.uses = {{"api", "1"}};

    const std::string output = print(workspace({axon, cursor, app}));

    EXPECT_EQ(output,
              "root: /home/me/work\n"
              "file: /home/me/work/notch-workspace.toml\n"
              "\n"
              "projects:\n"
              "  axon    0.2.0  kernel  (main)\n"
              "  cursor  0.1.0  plugins/cursor  (uses axon 0)\n"
              "  app     1.4.0  app  (main; bundles types 1.2.0; uses api 1)\n");
}

TEST(WorkspacePrinterTest, PrintsMainWithOnlyBundles) {
    Project app = member("app", "1.4.0", "app", {});
    app.is_main = true;
    app.bundles = {{"types", "1.2.0"}};

    const std::string output = print(workspace({app}));

    EXPECT_EQ(output,
              "root: /home/me/work\n"
              "file: /home/me/work/notch-workspace.toml\n"
              "\n"
              "projects:\n"
              "  app  1.4.0  app  (main; bundles types 1.2.0)\n");
}

TEST(WorkspacePrinterTest, PrintsMainWithOnlyUses) {
    Project app = member("app", "1.4.0", "app", {});
    app.is_main = true;
    app.uses = {{"api", "1"}};

    const std::string output = print(workspace({app}));

    EXPECT_EQ(output,
              "root: /home/me/work\n"
              "file: /home/me/work/notch-workspace.toml\n"
              "\n"
              "projects:\n"
              "  app  1.4.0  app  (main; uses api 1)\n");
}

TEST(WorkspacePrinterTest, UnmarkedProjectsPrintNoMainNote) {
    Project plain = member("types", "1.2.0", "types", {});
    plain.is_main = false;

    Project related = member("api", "1.4.0", "api", {});
    related.is_main = false;
    related.bundles = {{"types", "1.2.0"}};

    const std::string output = print(workspace({plain, related}));

    EXPECT_EQ(output,
              "root: /home/me/work\n"
              "file: /home/me/work/notch-workspace.toml\n"
              "\n"
              "projects:\n"
              "  types  1.2.0  types\n"
              "  api    1.4.0  api  (bundles types 1.2.0)\n");
}

TEST(WorkspacePrinterTest, TargetsFollowTheLineWithTheRelationships) {
    Project api = member("api", "1.4.0", "services/api", {target("build", "Build the server")});
    api.bundles = {{"auth", "3.0.0-rc.1"}, {"types", "1.2.0"}};

    const std::string output = print(workspace({api}));

    EXPECT_EQ(output,
              "root: /home/me/work\n"
              "file: /home/me/work/notch-workspace.toml\n"
              "\n"
              "projects:\n"
              "  api  1.4.0  services/api  (bundles auth 3.0.0-rc.1, types 1.2.0)\n"
              "    build  Build the server\n");
}

}  // namespace
}  // namespace notch
