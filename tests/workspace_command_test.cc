// Tests of the command line for Workspaces, through run: usage errors and the
// messages for a missing Workspace file, against real files in temporary
// folders.

#include <filesystem>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "notch/cli.h"
#include "test_support.h"

namespace notch {
namespace {

// A Project whose build Step leaves a marker file in the Project root.
constexpr std::string_view kBuildFile =
        "[project]\nname = \"demo\"\nversion = \"1.0.0\"\n"
        "[targets.build]\ncommand = \"echo ran > marker.txt\"\n";

constexpr std::string_view kInvalidFile = "[project\nname = 1\n";

constexpr std::string_view kInvalidWorkspaceFile = "[workspace\nmembers = 1\n";

struct Result {
    int exit_code;
    std::string out;
    std::string err;
};

Result runNotch(const std::vector<std::string_view> &args) {
    std::ostringstream out;
    std::ostringstream err;
    const int exit_code = run(args, out, err);

    return {exit_code, out.str(), err.str()};
}

// The error for a missing Workspace file, searched from start.
std::string notFoundFrom(const std::filesystem::path &start) {
    return "notch: no notch-workspace.toml found in " + start.string() + " or its parents\n";
}

// Expects command_line to be a usage error with message, in a folder without a
// Project file or a Workspace file.
void expectUsageError(const std::vector<std::string_view> &command_line, const std::string &message) {
    const TempDir dir;
    dir.mkdir(".git");
    const ScopedCurrentPath current(dir.path());

    const Result result = runNotch(command_line);

    EXPECT_EQ(result.exit_code, kExitUsage) << message;
    EXPECT_EQ(result.out, "") << message;
    EXPECT_TRUE(result.err.starts_with("notch: " + message + "\n\nUsage: notch ")) << result.err;
}

// Help

TEST(WorkspaceCommandTest, HelpListsTheWorkspaceSubcommand) {
    const Result result = runNotch({"--help"});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_NE(result.out.find("\n  workspace           print the Workspace as notch understands it\n"), std::string::npos) << result.out;
}

// Usage errors

TEST(WorkspaceCommandTest, WorkspaceWithAnArgumentIsAUsageError) {
    expectUsageError({"workspace", "extra"}, "workspace takes no arguments, got 'extra'");
    expectUsageError({"workspace", "--all"}, "workspace takes no arguments, got '--all'");
}

TEST(WorkspaceCommandTest, AllWithoutANameIsAUsageError) {
    expectUsageError({"run", "--all"}, "run needs at least one target");
    expectUsageError({"run", "--all", "--", "x"}, "run needs at least one target");
}

TEST(WorkspaceCommandTest, AllGivenTwiceIsAUsageError) {
    expectUsageError({"run", "--all", "--all", "test"}, "--all given more than once");
    expectUsageError({"run", "--all", "test", "--all"}, "--all given more than once");
    expectUsageError({"run", "--all", "--all"}, "--all given more than once");
}

TEST(WorkspaceCommandTest, UnknownOptionsAndASecondAllAreReportedLeftToRight) {
    expectUsageError({"run", "--all", "-x", "--all"}, "run takes only target names before '--', got '-x'");
    expectUsageError({"run", "--all", "--all", "-x"}, "--all given more than once");
}

TEST(WorkspaceCommandTest, AQualifiedNameWithAllIsAUsageError) {
    expectUsageError({"run", "--all", "core/build"}, "run --all takes only plain target names, got 'core/build'");
    expectUsageError({"run", "test", "core/build", "--all"}, "run --all takes only plain target names, got 'core/build'");
    expectUsageError({"run", "--all", "core/"}, "run --all takes only plain target names, got 'core/'");
}

TEST(WorkspaceCommandTest, ArgumentsWithAllAreAUsageError) {
    expectUsageError({"run", "--all", "test", "--", "-v"}, "arguments after '--' cannot be used with --all");
    expectUsageError({"run", "a", "b", "--all", "--", "x"}, "arguments after '--' cannot be used with --all");
}

TEST(WorkspaceCommandTest, AQualifiedNameWithAllIsReportedBeforeItsArguments) {
    expectUsageError({"run", "--all", "core/test", "--", "-v"}, "run --all takes only plain target names, got 'core/test'");
}

TEST(WorkspaceCommandTest, ArgumentsForSeveralQualifiedNamesAreAUsageError) {
    expectUsageError({"run", "core/test", "app/test", "--", "-v"}, "arguments after '--' need exactly one target, got 2");
    expectUsageError({"run", "core/test", "build", "--", "-v"}, "arguments after '--' need exactly one target, got 2");
}

TEST(WorkspaceCommandTest, AllAfterTheSeparatorIsATargetArgument) {
    const TempDir dir;
    dir.write("notch.toml", kBuildFile);
    const ScopedCurrentPath current(dir.path());

    const Result result = runNotch({"run", "build", "--", "--all", "--all"});

    EXPECT_EQ(result.exit_code, kExitOk) << result.err;
    EXPECT_EQ(result.err, "> build: echo ran > marker.txt --all --all\n");
    EXPECT_TRUE(std::filesystem::exists(dir.path() / "marker.txt"));
}

// No Workspace file, without a current Project

TEST(WorkspaceCommandTest, WithoutAWorkspaceFileTheSearchFromTheCurrentFolderFails) {
    const TempDir dir;
    const std::filesystem::path start = dir.mkdir("a/b");
    const ScopedCurrentPath current(start);
    const std::vector<std::vector<std::string_view>> command_lines = {
            {"workspace"},
            {"run", "--all", "build"},
            {"run", "build", "--all"},
            {"run", "--all", "build", "--"},
            {"run", "core/build"},
            {"run", "core/build", "app/build"},
            {"run", "core/test", "--", "-v"},
            {"run", "core/"},
    };

    for (const std::vector<std::string_view> &command_line : command_lines) {
        const Result result = runNotch(command_line);

        EXPECT_EQ(result.exit_code, kExitProject) << command_line.back();
        EXPECT_EQ(result.out, "") << command_line.back();
        EXPECT_EQ(result.err, notFoundFrom(start)) << command_line.back();
    }
}

TEST(WorkspaceCommandTest, WithFileTheSearchStartsInItsFolderAndTheFileNeedNotExist) {
    const TempDir dir;
    const std::filesystem::path folder = dir.mkdir("work/app");
    const std::filesystem::path elsewhere = dir.mkdir("elsewhere");
    const ScopedCurrentPath current(elsewhere);
    const std::string absolute = (folder / "notch.toml").string();
    const std::vector<std::string_view> files = {absolute, "../work/app/notch.toml", "../elsewhere/../work/app/other.toml"};

    for (const std::string_view file : files) {
        EXPECT_EQ(runNotch({"--file", file, "workspace"}).err, notFoundFrom(folder)) << file;
        EXPECT_EQ(runNotch({"--file", file, "run", "--all", "build"}).err, notFoundFrom(folder)) << file;
        EXPECT_EQ(runNotch({"--file", file, "run", "core/build"}).err, notFoundFrom(folder)) << file;
        EXPECT_EQ(runNotch({"--file", file, "workspace"}).exit_code, kExitProject) << file;
    }
}

TEST(WorkspaceCommandTest, AnEmptyFileSearchesFromTheCurrentFolder) {
    const TempDir dir;
    const ScopedCurrentPath current(dir.path());

    const Result result = runNotch({"--file", "", "workspace"});

    EXPECT_EQ(result.exit_code, kExitProject);
    EXPECT_EQ(result.err, notFoundFrom(dir.path()));
}

TEST(WorkspaceCommandTest, CommandsWithoutACurrentProjectDoNotLoadTheProjectFile) {
    const TempDir dir;
    dir.write("notch.toml", kInvalidFile);
    const std::filesystem::path folder = dir.mkdir("src");
    const ScopedCurrentPath current(folder);

    EXPECT_EQ(runNotch({"workspace"}).err, notFoundFrom(folder));
    EXPECT_EQ(runNotch({"run", "--all", "build"}).err, notFoundFrom(folder));
    EXPECT_EQ(runNotch({"run", "core/build"}).err, notFoundFrom(folder));
}

// No Workspace file, with a current Project

TEST(WorkspaceCommandTest, PlainAndQualifiedNamesSearchFromTheProjectRootAndRunNothing) {
    const TempDir dir;
    dir.write("app/notch.toml", kBuildFile);
    const ScopedCurrentPath current(dir.mkdir("app/src"));
    const std::vector<std::vector<std::string_view>> command_lines = {
            {"run", "build", "core/test"},
            {"run", "core/test", "build"},
            {"run", "nope", "core/test"},
    };

    for (const std::vector<std::string_view> &command_line : command_lines) {
        const Result result = runNotch(command_line);

        EXPECT_EQ(result.exit_code, kExitProject);
        EXPECT_EQ(result.out, "");
        EXPECT_EQ(result.err, notFoundFrom(dir.path() / "app"));
        EXPECT_FALSE(std::filesystem::exists(dir.path() / "app" / "marker.txt"));
    }
}

TEST(WorkspaceCommandTest, PlainAndQualifiedNamesNeedAProjectFileFirst) {
    const TempDir dir;
    dir.mkdir(".git");
    const ScopedCurrentPath current(dir.path());

    const Result result = runNotch({"run", "core/test", "build"});

    EXPECT_EQ(result.exit_code, kExitProject);
    EXPECT_EQ(result.err, "notch: no notch.toml found in " + dir.path().string() + " or its parents\n");
}

// Commands that need no Workspace

TEST(WorkspaceCommandTest, CommandsThatNeedNoWorkspaceIgnoreAnInvalidOne) {
    const TempDir dir;
    dir.write("notch-workspace.toml", kInvalidWorkspaceFile);
    dir.write("app/notch.toml", kBuildFile);
    const ScopedCurrentPath current(dir.path() / "app");

    const Result project = runNotch({"project"});
    const Result unknown = runNotch({"run", "nope"});
    const Result build = runNotch({"run", "build"});

    EXPECT_EQ(project.exit_code, kExitOk) << project.err;
    EXPECT_EQ(unknown.exit_code, kExitUsage);
    EXPECT_EQ(unknown.err, "notch: unknown target 'nope'\n");
    EXPECT_EQ(build.exit_code, kExitOk);
    EXPECT_EQ(build.err, "> build: echo ran > marker.txt\n");
    EXPECT_TRUE(std::filesystem::exists(dir.path() / "app" / "marker.txt"));
}

}  // namespace
}  // namespace notch
