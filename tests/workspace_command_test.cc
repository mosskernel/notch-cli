// Tests of the command line for Workspaces, through run: usage errors, the
// messages for a missing Workspace file, the names `notch version` takes and when
// plain `notch version` reads the Workspace, against real files and git
// repositories in temporary folders.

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
#include "test_support.h"

namespace notch {
namespace {

// A Project whose build Step leaves a marker file in the Project root.
constexpr std::string_view kBuildFile =
        "[project]\nname = \"demo\"\nversion = \"1.0.0\"\n"
        "[targets.build]\ncommand = \"echo ran > marker.txt\"\n";

// A Project whose Parallel Target, dev, has a Dependency and lists a Target of its
// own and one of the Project web. e2e depends on dev. The Targets with Steps each
// leave their own marker file.
constexpr std::string_view kParallelFile =
        "[project]\nname = \"app\"\nversion = \"1.0.0\"\n"
        "[targets.build]\ncommand = \"echo ran > build.txt\"\n"
        "[targets.server]\ncommand = \"echo ran > server.txt\"\n"
        "[targets.dev]\ndepends_on = [\"build\"]\nparallel = [\"server\", \"web/dev\"]\n"
        "[targets.e2e]\ncommand = \"echo ran > e2e.txt\"\ndepends_on = [\"dev\"]\n";

// The Project web that kParallelFile needs.
constexpr std::string_view kWebFile =
        "[project]\nname = \"web\"\nversion = \"1.0.0\"\n"
        "[targets.dev]\ncommand = \"echo ran > dev.txt\"\n";

constexpr std::string_view kInvalidFile = "[project\nname = 1\n";

constexpr std::string_view kInvalidWorkspaceFile = "[workspace\nmembers = 1\n";

constexpr std::string_view kTypesFile = "[project]\nname = \"types\"\nversion = \"1.2.0\"\ntag = \"types@{version}\"\n";

constexpr std::string_view kApiFile =
        "[project]\nname = \"api\"\nversion = \"1.4.0\"\ntag = \"api@{version}\"\n";

constexpr std::string_view kApiWorkspaceFile = "[workspace]\nmembers = [\"types\", \"api\"]\n";

// The two tables that make plain `notch version` look for the Workspace.
constexpr std::string_view kBundlesTypes = "[project.bundles]\ntypes = \"1.2.0\"\n";
constexpr std::string_view kUsesTypes = "[project.uses]\ntypes = \"1\"\n";

constexpr std::string_view kPrivateFile = "[project]\nname = \"contracts\"\nversion = \"private\"\n";

constexpr std::string_view kPrivateError = "notch: project 'contracts' is private and has no version\n";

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

// The error of a run in root that reaches the parallel list of kParallelFile
// without a Workspace file.
std::string parallelNeedsWorkspace(const std::filesystem::path &root) {
    return "notch: target 'dev' runs 'web/dev' in parallel, but no notch-workspace.toml was found in " + root.string() +
           " or its parents\n";
}

// Expects that no Target of kParallelFile, in root, has run.
void expectNothingRan(const std::filesystem::path &root) {
    for (const std::string_view marker : {"build.txt", "server.txt", "e2e.txt"}) {
        EXPECT_FALSE(std::filesystem::exists(root / marker)) << marker;
    }
}

// The warning of plain `notch version` when no Workspace file is found from root.
std::string uncheckedWarning(const std::filesystem::path &root) {
    return "notch: warning: no notch-workspace.toml found in " + root.string() +
           " or its parents; not checking bundled and used projects\n";
}

// Writes the Projects types and api, the latter with the tables in relationships,
// and commits everything with message, as a change to api.
void commitTypesAndApi(const TestRepository &repository, std::string_view relationships, const std::string &message) {
    repository.dir().write("types/notch.toml", kTypesFile);
    repository.dir().write("api/notch.toml", std::string(kApiFile) + std::string(relationships));
    repository.git({"add", "."});
    repository.commit(message, "api/file.txt");
}

// Expects `notch version` with arguments, in the current folder, to print only
// errors and exit with exit_code, for each choice of its options.
void expectVersionFails(const std::vector<std::string_view> &arguments, int exit_code, std::string_view errors) {
    const std::vector<std::vector<std::string_view>> choices = {
            {},
            {"--json"},
            {"--dry-run"},
            {"--release"},
            {"--json", "--dry-run", "--release"},
    };

    for (const std::vector<std::string_view> &options : choices) {
        std::vector<std::string_view> command_line = {"version"};
        command_line.insert(command_line.end(), arguments.begin(), arguments.end());
        command_line.insert(command_line.end(), options.begin(), options.end());

        const Result result = runNotch(command_line);

        EXPECT_EQ(result.exit_code, exit_code) << testing::PrintToString(command_line);
        EXPECT_EQ(result.out, "") << testing::PrintToString(command_line);
        EXPECT_EQ(result.err, errors) << testing::PrintToString(command_line);
    }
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

// Parallel Targets

TEST(WorkspaceCommandTest, AParallelEntryInAnotherProjectNeedsAWorkspaceFileAndRunsNothing) {
    const TempDir dir;
    dir.write("app/notch.toml", kParallelFile);
    const ScopedCurrentPath current(dir.mkdir("app/src"));
    // Without an argument after it, `--` changes nothing. The arguments for e2e
    // aren't for the Parallel Target it depends on.
    const std::vector<std::vector<std::string_view>> command_lines = {
            {"run", "dev"},
            {"run", "dev", "--"},
            {"run", "server", "dev"},
            {"run", "e2e"},
            {"run", "e2e", "--", "x"},
    };

    for (const std::vector<std::string_view> &command_line : command_lines) {
        const Result result = runNotch(command_line);

        EXPECT_EQ(result.exit_code, kExitProject);
        EXPECT_EQ(result.out, "");
        EXPECT_EQ(result.err, parallelNeedsWorkspace(dir.path() / "app"));
        expectNothingRan(dir.path() / "app");
    }
}

TEST(WorkspaceCommandTest, OtherTargetsRunWithoutTheWorkspaceFileThatAParallelTargetNeeds) {
    const TempDir dir;
    dir.write("notch.toml", kParallelFile);
    const ScopedCurrentPath current(dir.path());

    const Result result = runNotch({"run", "server"});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.err, "> server: echo ran > server.txt\n");
    EXPECT_TRUE(std::filesystem::exists(dir.path() / "server.txt"));
}

TEST(WorkspaceCommandTest, AParallelEntryInAnotherProjectLoadsTheWorkspace) {
    const TempDir dir;
    const std::filesystem::path file = dir.write("notch-workspace.toml", kInvalidWorkspaceFile);
    dir.write("app/notch.toml", kParallelFile);
    const ScopedCurrentPath current(dir.path() / "app");

    const Result result = runNotch({"run", "dev"});

    EXPECT_EQ(result.exit_code, kExitProject);
    EXPECT_TRUE(result.err.starts_with(file.string() + ":")) << result.err;
    expectNothingRan(dir.path() / "app");
}

TEST(WorkspaceCommandTest, ArgumentsForAParallelTargetAreRefusedBeforeTheMissingWorkspaceFile) {
    const TempDir dir;
    dir.write("notch.toml", kParallelFile);
    const ScopedCurrentPath current(dir.path());

    const Result result = runNotch({"run", "dev", "--", "x"});

    EXPECT_EQ(result.exit_code, kExitUsage);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, "notch: arguments after '--' cannot be used with parallel target 'dev'\n");
    expectNothingRan(dir.path());
}

TEST(WorkspaceCommandTest, ArgumentsForAQualifiedParallelTargetAreRefusedWithTheNameAsGiven) {
    const TempDir dir;
    dir.write("notch-workspace.toml", "[workspace]\nmembers = [\"app\", \"web\"]\n");
    dir.write("app/notch.toml", kParallelFile);
    dir.write("web/notch.toml", kWebFile);
    const ScopedCurrentPath current(dir.path());

    const Result parallel = runNotch({"run", "app/dev", "--", "x"});
    const Result listed = runNotch({"run", "web/dev", "--", "x"});

    EXPECT_EQ(parallel.exit_code, kExitUsage);
    EXPECT_EQ(parallel.out, "");
    EXPECT_EQ(parallel.err, "notch: arguments after '--' cannot be used with parallel target 'app/dev'\n");
    expectNothingRan(dir.path() / "app");
    EXPECT_EQ(listed.exit_code, kExitOk);
    EXPECT_EQ(listed.err, "> web/dev: echo ran > dev.txt x\n");
}

// Services that would keep the run from going on

// A Project called name with a Service, serve, that nothing needs and that ends by
// itself, and a Target, e2e, that depends on a Target of the Project lib.
std::string serveFile(const std::string &name) {
    return "[project]\nname = \"" + name +
           "\"\nversion = \"1.0.0\"\n"
           "[targets.serve]\ncommand = \"echo ran > marker.txt\"\nready = \"true\"\n"
           "[targets.e2e]\ncommand = \"echo ran > marker.txt\"\ndepends_on = [\"lib/build\"]\n";
}

constexpr std::string_view kLibFile =
        "[project]\nname = \"lib\"\nversion = \"1.0.0\"\n"
        "[targets.build]\ncommand = \"echo ran > marker.txt\"\n";

TEST(WorkspaceCommandTest, AServiceThatKeepsLaterTargetsFromStartingIsRefusedWithQualifiedNames) {
    const TempDir dir;
    dir.write("notch-workspace.toml", "[workspace]\nmembers = [\"api\", \"web\", \"lib\"]\n");
    dir.write("api/notch.toml", serveFile("api"));
    dir.write("web/notch.toml", serveFile("web"));
    dir.write("lib/notch.toml", kLibFile);
    const ScopedCurrentPath current(dir.path() / "api");

    struct TestCase {
        std::vector<std::string_view> command_line;
        std::string_view next;
    };
    // The last one names only Targets of the current Project, but e2e needs the Workspace.
    const std::vector<TestCase> test_cases = {
            {{"run", "--all", "serve"}, "web/serve"},
            {{"run", "serve", "web/serve"}, "web/serve"},
            {{"run", "serve", "e2e"}, "lib/build"},
    };

    for (const TestCase &test_case : test_cases) {
        const Result result = runNotch(test_case.command_line);

        EXPECT_EQ(result.exit_code, kExitUsage);
        EXPECT_EQ(result.out, "");
        EXPECT_EQ(result.err, "notch: service 'api/serve' keeps running, so '" + std::string(test_case.next) +
                                      "' would never start: use -j, or list both in 'parallel'\n");
        for (const std::string_view project : {"api", "web", "lib"}) {
            EXPECT_FALSE(std::filesystem::exists(dir.path() / project / "marker.txt")) << project;
        }
    }
}

TEST(WorkspaceCommandTest, AllWithServicesAndJobsIsNotRefused) {
    const TempDir dir;
    dir.write("notch-workspace.toml", "[workspace]\nmembers = [\"api\", \"web\", \"lib\"]\n");
    dir.write("api/notch.toml", serveFile("api"));
    dir.write("web/notch.toml", serveFile("web"));
    dir.write("lib/notch.toml", kLibFile);
    const ScopedCurrentPath current(dir.path());

    const Result result = runNotch({"run", "-j", "2", "--all", "serve"});

    EXPECT_EQ(result.exit_code, kExitOk) << result.err;
    EXPECT_TRUE(std::filesystem::exists(dir.path() / "api" / "marker.txt"));
    EXPECT_TRUE(std::filesystem::exists(dir.path() / "web" / "marker.txt"));
}

TEST(WorkspaceCommandTest, ABrokenWorkspaceIsReportedBeforeAServiceThatKeepsRunning) {
    const TempDir dir;
    const std::filesystem::path file = dir.write("notch-workspace.toml", kInvalidWorkspaceFile);
    dir.write("api/notch.toml", serveFile("api"));
    const ScopedCurrentPath current(dir.path() / "api");
    const std::vector<std::vector<std::string_view>> command_lines = {{"run", "--all", "serve"}, {"run", "serve", "web/serve"}, {"run", "serve", "e2e"}};

    for (const std::vector<std::string_view> &command_line : command_lines) {
        const Result result = runNotch(command_line);

        EXPECT_EQ(result.exit_code, kExitProject);
        EXPECT_TRUE(result.err.starts_with(file.string() + ":")) << result.err;
        EXPECT_EQ(result.err.find("keeps running"), std::string::npos) << result.err;
    }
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

// notch version: usage errors

TEST(WorkspaceCommandTest, VersionWithAnUnknownOrRepeatedOptionIsAUsageError) {
    const std::string message = "version takes only --all, --dry-run, --json and --release as options, got ";

    expectUsageError({"version", "--all", "--all"}, message + "'--all'");
    expectUsageError({"version", "--all", "--release", "--all"}, message + "'--all'");
    expectUsageError({"version", "--all", "--foo"}, message + "'--foo'");
    expectUsageError({"version", "core", "--foo"}, message + "'--foo'");
    expectUsageError({"version", "core", "--release", "app", "--release"}, message + "'--release'");
    expectUsageError({"version", "--dry-run", "core", "--dry-run"}, message + "'--dry-run'");
    expectUsageError({"version", "core", "--"}, message + "'--'");
    expectUsageError({"version", "--json", "--all", "--json"}, message + "'--json'");
    expectUsageError({"version", "--json", "core", "--json"}, message + "'--json'");
    expectUsageError({"version", "--all", "--json", "--foo"}, message + "'--foo'");
    expectUsageError({"version", "core", "--json", "--foo"}, message + "'--foo'");
}

TEST(WorkspaceCommandTest, VersionWithAnInvalidProjectNameIsAUsageError) {
    for (const std::string_view name : {"2.0.0", "", "Core", "core/build", "_core", "a b"}) {
        const std::string message = "version takes only project names, got '" + std::string(name) + "'";

        expectUsageError({"version", name}, message);
        expectUsageError({"version", "core", name}, message);
        expectUsageError({"version", "--release", name}, message);
        expectUsageError({"version", "--all", name}, message);
        expectUsageError({"version", "--json", name}, message);
    }
}

TEST(WorkspaceCommandTest, VersionWithAllAndNamesIsAUsageError) {
    const std::string message = "version takes --all or project names, not both";

    expectUsageError({"version", "--all", "core"}, message);
    expectUsageError({"version", "core", "--all"}, message);
    expectUsageError({"version", "core", "--dry-run", "--all", "--release", "app"}, message);
    expectUsageError({"version", "--json", "--all", "core"}, message);
    expectUsageError({"version", "core", "--json", "--all"}, message);
}

TEST(WorkspaceCommandTest, VersionReportsTheFirstBadArgumentBeforeAllWithNames) {
    expectUsageError({"version", "--all", "core", "2.0.0", "--foo"}, "version takes only project names, got '2.0.0'");
    expectUsageError({"version", "--all", "core", "--foo", "2.0.0"},
                     "version takes only --all, --dry-run, --json and --release as options, got '--foo'");
}

TEST(WorkspaceCommandTest, VersionChecksItsArgumentsBeforeLoadingTheWorkspace) {
    const TempDir dir;
    dir.write("notch-workspace.toml", kInvalidWorkspaceFile);
    const ScopedCurrentPath current(dir.path());

    EXPECT_EQ(runNotch({"version", "--all", "core"}).exit_code, kExitUsage);
    EXPECT_EQ(runNotch({"version", "core", "2.0.0"}).exit_code, kExitUsage);
}

// notch version: finding the Workspace

TEST(WorkspaceCommandTest, VersionWithAllOrNamesNeedsAWorkspaceFile) {
    const TempDir dir;
    // Neither run needs a current Project, so the invalid one isn't loaded.
    dir.write("notch.toml", kInvalidFile);
    const std::filesystem::path start = dir.mkdir("a/b");
    const ScopedCurrentPath current(start);
    const std::vector<std::vector<std::string_view>> command_lines = {
            {"version", "--all"},
            {"version", "--all", "--dry-run", "--release"},
            {"version", "--release", "--all", "--dry-run"},
            {"version", "core"},
            {"version", "core", "2fast", "core"},
            {"version", "--dry-run", "core", "--release", "app"},
            {"version", "--json", "--all"},
            {"version", "--all", "--json"},
            {"version", "--release", "--json", "--all", "--dry-run"},
            {"version", "--json", "core"},
            {"version", "core", "--json"},
            {"version", "core", "--json", "app"},
    };

    for (const std::vector<std::string_view> &command_line : command_lines) {
        const Result result = runNotch(command_line);

        EXPECT_EQ(result.exit_code, kExitProject) << command_line.back();
        EXPECT_EQ(result.out, "") << command_line.back();
        EXPECT_EQ(result.err, notFoundFrom(start)) << command_line.back();
    }
}

TEST(WorkspaceCommandTest, VersionWithFileSearchesTheWorkspaceFromItsFolder) {
    const TempDir dir;
    const std::filesystem::path folder = dir.mkdir("work/app");
    const ScopedCurrentPath current(dir.mkdir("elsewhere"));
    const std::string file = (folder / "notch.toml").string();

    EXPECT_EQ(runNotch({"--file", file, "version", "--all"}).err, notFoundFrom(folder));
    EXPECT_EQ(runNotch({"--file", file, "version", "core"}).err, notFoundFrom(folder));
}

TEST(WorkspaceCommandTest, VersionWithAllOrNamesPrintsTheDiagnosticsOfAnInvalidWorkspaceFile) {
    const TempDir dir;
    const std::string file = dir.write("notch-workspace.toml", kInvalidWorkspaceFile).string();
    const ScopedCurrentPath current(dir.path());

    for (const std::string_view argument : {"--all", "core"}) {
        const Result result = runNotch({"version", argument});
        const Result as_json = runNotch({"version", "--json", argument});

        EXPECT_EQ(result.exit_code, kExitProject) << argument;
        EXPECT_EQ(result.out, "") << argument;
        EXPECT_TRUE(result.err.starts_with(file + ":1:")) << result.err;
        EXPECT_EQ(as_json.exit_code, kExitProject) << argument;
        EXPECT_EQ(as_json.out, "") << argument;
        EXPECT_EQ(as_json.err, result.err) << argument;
    }
}

// notch version: names

TEST(WorkspaceCommandTest, VersionReportsEachUnknownProjectOnceInTheGivenOrder) {
    const TempDir dir;
    dir.write("notch-workspace.toml", "[workspace]\nmembers = [\"app\"]\n");
    dir.write("app/notch.toml", kBuildFile);
    const ScopedCurrentPath current(dir.path());

    const Result result = runNotch({"version", "zip", "demo", "nope", "--release", "zip"});

    EXPECT_EQ(result.exit_code, kExitUsage);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, "notch: unknown project 'zip'\nnotch: unknown project 'nope'\n");
}

TEST(WorkspaceCommandTest, VersionWithJsonReportsAnUnknownProjectAndPrintsNoDocument) {
    const TempDir dir;
    dir.write("notch-workspace.toml", "[workspace]\nmembers = [\"app\"]\n");
    dir.write("app/notch.toml", kBuildFile);
    const ScopedCurrentPath current(dir.path());

    const Result result = runNotch({"version", "demo", "--json", "nope"});

    EXPECT_EQ(result.exit_code, kExitUsage);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, "notch: unknown project 'nope'\n");
}

// The Workspace has one Project, without a releasable commit.
TEST(WorkspaceCommandTest, VersionWithAllOrAKnownNameRunsInTheWorkspace) {
    const TestRepository repository;
    repository.dir().write("notch-workspace.toml", "[workspace]\nmembers = [\"app\"]\n");
    repository.dir().write("app/notch.toml", kBuildFile);
    repository.git({"add", "."});
    repository.commit("chore: start", "app/file.txt");
    const std::string file = (repository.dir().path() / "app" / "notch.toml").string();
    const TempDir elsewhere;
    const std::vector<std::vector<std::string_view>> arguments = {
            {"version", "--all"},
            {"version", "demo"},
            {"version", "demo", "--release", "demo"},
            {"version", "--dry-run", "--all"},
    };

    for (const std::vector<std::string_view> &command_line : arguments) {
        std::vector<std::string_view> with_file = {"--file", file};
        with_file.insert(with_file.end(), command_line.begin(), command_line.end());

        const ScopedCurrentPath outside(elsewhere.path());
        const Result from_file = runNotch(with_file);
        const ScopedCurrentPath top(repository.dir().path());
        const Result from_folder = runNotch(command_line);

        EXPECT_EQ(from_file.exit_code, kExitNothingToRelease) << from_file.err;
        EXPECT_EQ(from_file.out, "");
        EXPECT_EQ(from_folder.exit_code, kExitNothingToRelease) << from_folder.err;
        EXPECT_EQ(from_folder.out, "");
    }
}

TEST(WorkspaceCommandTest, VersionWithAllInAWorkspaceWithoutMembersHasNothingToRelease) {
    const TempDir dir;
    dir.write("notch-workspace.toml", "[workspace]\nmembers = []\n");
    const ScopedCurrentPath current(dir.path());

    const Result result = runNotch({"version", "--all"});

    EXPECT_EQ(result.exit_code, kExitNothingToRelease) << result.err;
    EXPECT_EQ(result.out, "");
}

TEST(WorkspaceCommandTest, PlainVersionWithoutRelationshipsIgnoresAnInvalidWorkspaceFile) {
    const TestRepository repository;
    repository.dir().write("notch-workspace.toml", kInvalidWorkspaceFile);
    repository.dir().write("app/notch.toml", kBuildFile);
    repository.git({"add", "."});
    repository.commit("feat: start", "app/file.txt");
    const ScopedCurrentPath current(repository.dir().path() / "app");

    const Result result = runNotch({"version", "--dry-run"});

    EXPECT_EQ(result.exit_code, kExitOk) << result.err;
    EXPECT_TRUE(result.out.starts_with("1.0.0 -> 1.1.0\n")) << result.out;
    EXPECT_EQ(result.err, "");
}

// notch version: the Workspace of a Project with relationships

TEST(WorkspaceCommandTest, PlainVersionWithoutAWorkspaceFileWarnsAndCountsItsOwnCommits) {
    for (const std::string_view relationships : {kBundlesTypes, kUsesTypes}) {
        const TestRepository repository;
        commitTypesAndApi(repository, relationships, "feat: start");
        const std::filesystem::path api = repository.dir().path() / "api";
        const ScopedCurrentPath current(api);

        const Result result = runNotch({"version"});

        EXPECT_EQ(result.exit_code, kExitOk) << relationships;
        EXPECT_EQ(result.out, "1.4.0 -> 1.5.0\n") << relationships;
        EXPECT_EQ(result.err, uncheckedWarning(api));
        EXPECT_TRUE(readFile(api / "notch.toml").ends_with(relationships)) << relationships;
    }
}

TEST(WorkspaceCommandTest, PlainVersionWithoutAWorkspaceFileOrReleasableCommitsWarnsAndExitsFour) {
    const TestRepository repository;
    commitTypesAndApi(repository, kBundlesTypes, "chore: start");
    const std::filesystem::path api = repository.dir().path() / "api";
    const ScopedCurrentPath current(api);

    const Result result = runNotch({"version"});

    EXPECT_EQ(result.exit_code, kExitNothingToRelease);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, uncheckedWarning(api) + "notch: no releasable commits since the first commit\n");
    EXPECT_EQ(repository.git({"status", "--porcelain"}), "");
}

TEST(WorkspaceCommandTest, PlainVersionWarnsAboutTheMissingWorkspaceFileBeforeItRunsGit) {
    const TestRepository isolated_configuration;
    const TempDir dir;
    dir.write("notch.toml", std::string(kApiFile) + std::string(kBundlesTypes));
    const ScopedCurrentPath current(dir.path());

    const Result result = runNotch({"version"});

    EXPECT_EQ(result.exit_code, kExitGit);
    EXPECT_EQ(result.out, "");
    EXPECT_TRUE(result.err.starts_with(uncheckedWarning(dir.path()) + "notch: ")) << result.err;
}

TEST(WorkspaceCommandTest, PlainVersionWithRelationshipsRunsInItsWorkspace) {
    for (const std::string_view relationships : {kBundlesTypes, kUsesTypes}) {
        const TestRepository repository;
        repository.dir().write("notch-workspace.toml", kApiWorkspaceFile);
        commitTypesAndApi(repository, relationships, "feat: start");
        const ScopedCurrentPath current(repository.dir().path() / "api");

        const Result result = runNotch({"version"});

        EXPECT_EQ(result.exit_code, kExitOk) << result.err;
        EXPECT_EQ(result.out, "1.4.0 -> 1.5.0\n") << relationships;
        EXPECT_EQ(result.err.find("no notch-workspace.toml found"), std::string::npos) << result.err;
        EXPECT_TRUE(std::filesystem::exists(repository.dir().path() / "api" / "CHANGELOG.md")) << relationships;
        EXPECT_FALSE(std::filesystem::exists(repository.dir().path() / "types" / "CHANGELOG.md")) << relationships;
    }
}

TEST(WorkspaceCommandTest, PlainVersionWithRelationshipsNeedsAValidWorkspaceAndWritesNothing) {
    for (const std::string_view relationships : {kBundlesTypes, kUsesTypes}) {
        const TestRepository repository;
        const std::string file = repository.dir().write("notch-workspace.toml", kInvalidWorkspaceFile).string();
        commitTypesAndApi(repository, relationships, "feat: start");
        const std::string before = repository.state();
        const ScopedCurrentPath current(repository.dir().path() / "api");

        const Result result = runNotch({"version", "--release"});

        EXPECT_EQ(result.exit_code, kExitProject) << relationships;
        EXPECT_EQ(result.out, "") << relationships;
        EXPECT_TRUE(result.err.starts_with(file + ":1:")) << result.err;
        EXPECT_EQ(repository.git({"status", "--porcelain"}), "") << relationships;
        EXPECT_EQ(repository.state(), before) << relationships;
    }
}

// Only a Workspace run that names Projects checks for a shared Tag pattern.
TEST(WorkspaceCommandTest, PlainVersionWithRelationshipsAllowsATagPatternSharedWithAnotherMember) {
    const TestRepository repository;
    repository.dir().write("notch-workspace.toml", "[workspace]\nmembers = [\"x\", \"y\"]\n");
    repository.dir().write("x/notch.toml", "[project]\nname = \"x\"\nversion = \"1.2.0\"\n");
    repository.dir().write("y/notch.toml", "[project]\nname = \"y\"\nversion = \"1.4.0\"\n[project.bundles]\nx = \"1.1.0\"\n");
    repository.git({"add", "."});
    repository.commit("chore: start", "y/file.txt");
    const std::string before = repository.state();
    const ScopedCurrentPath current(repository.dir().path() / "y");

    const Result named = runNotch({"version", "y"});

    EXPECT_EQ(named.exit_code, kExitProject);
    EXPECT_EQ(named.out, "");
    EXPECT_EQ(named.err, "notch: projects 'x' and 'y' share the tag pattern 'v{version}' in one repository; set tag in notch.toml\n");
    EXPECT_EQ(repository.git({"status", "--porcelain"}), "");
    EXPECT_EQ(repository.state(), before);

    const Result plain = runNotch({"version"});

    EXPECT_EQ(plain.exit_code, kExitOk) << plain.err;
    EXPECT_EQ(plain.out, "1.4.0 -> 1.5.0\n");
    EXPECT_EQ(plain.err, "notch: bundles x 1.1.0 -> 1.2.0\n");
}

// The Workspace has a Member with the same name, so only the file tells them apart.
TEST(WorkspaceCommandTest, PlainVersionWithRelationshipsMustBeInAMemberAndWritesNothing) {
    const TestRepository repository;
    const std::string workspace_file = repository.dir().write("notch-workspace.toml", "[workspace]\nmembers = [\"types\", \"other\"]\n").string();
    repository.dir().write("other/notch.toml", kApiFile);
    commitTypesAndApi(repository, kBundlesTypes, "feat: start");
    const std::string before = repository.state();
    const std::filesystem::path api = repository.dir().path() / "api";
    const ScopedCurrentPath current(api);

    const Result result = runNotch({"version", "--release"});

    EXPECT_EQ(result.exit_code, kExitProject);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, "notch: " + (api / "notch.toml").string() + " is not a member of " + workspace_file + "\n");
    EXPECT_EQ(repository.git({"status", "--porcelain"}), "");
    EXPECT_EQ(repository.state(), before);
}

// The folder that notch is started from has an invalid Workspace file of its own.
TEST(WorkspaceCommandTest, PlainVersionWithFileSearchesTheWorkspaceFromTheProjectRoot) {
    const TestRepository repository;
    commitTypesAndApi(repository, kBundlesTypes, "feat: start");
    const std::filesystem::path api = repository.dir().path() / "api";
    const std::string file = (api / "notch.toml").string();
    const TempDir elsewhere;
    elsewhere.write("notch-workspace.toml", kInvalidWorkspaceFile);
    const ScopedCurrentPath current(elsewhere.path());

    const Result without_workspace = runNotch({"--file", file, "version", "--dry-run"});
    repository.dir().write("notch-workspace.toml", kApiWorkspaceFile);
    const Result with_workspace = runNotch({"--file", file, "version", "--dry-run"});

    EXPECT_EQ(without_workspace.exit_code, kExitOk) << without_workspace.err;
    EXPECT_EQ(without_workspace.err, uncheckedWarning(api));
    EXPECT_EQ(with_workspace.exit_code, kExitOk) << with_workspace.err;
    EXPECT_TRUE(with_workspace.out.starts_with("1.4.0 -> 1.5.0\n")) << with_workspace.out;
    EXPECT_EQ(with_workspace.err.find("no notch-workspace.toml found"), std::string::npos) << with_workspace.err;
}

TEST(WorkspaceCommandTest, PlainVersionFindsItsMemberThroughASymlink) {
    const TestRepository repository;
    repository.dir().write("notch-workspace.toml", kApiWorkspaceFile);
    commitTypesAndApi(repository, kBundlesTypes, "feat: start");
    const std::filesystem::path top = repository.dir().path();
    const TempDir elsewhere;
    std::error_code error;
    std::filesystem::create_directory_symlink(top, elsewhere.path() / "workspace", error);
    if (error) GTEST_SKIP() << "cannot create a symlink: " << error.message();

    // Below the Workspace, but not spelled as the Member is.
    std::filesystem::create_directory_symlink(top / "api", top / "alias");

    for (const std::filesystem::path &root : {elsewhere.path() / "workspace" / "api", top / "alias"}) {
        const std::string file = (root / "notch.toml").string();

        const Result result = runNotch({"--file", file, "version", "--dry-run"});

        EXPECT_EQ(result.exit_code, kExitOk) << result.err;
        EXPECT_TRUE(result.out.starts_with("1.4.0 -> 1.5.0\n")) << result.out;
        EXPECT_EQ(result.err.find("no notch-workspace.toml found"), std::string::npos) << result.err;
    }
}

TEST(WorkspaceCommandTest, PlainVersionWithEmptyRelationshipTablesNeverSearchesTheWorkspace) {
    const TestRepository repository;
    commitTypesAndApi(repository, "[project.bundles]\n[project.uses]\n", "feat: start");
    const ScopedCurrentPath current(repository.dir().path() / "api");

    const Result without_workspace = runNotch({"version", "--dry-run"});
    repository.dir().write("notch-workspace.toml", kInvalidWorkspaceFile);
    const Result below_invalid_workspace = runNotch({"version", "--dry-run"});

    EXPECT_EQ(without_workspace.exit_code, kExitOk);
    EXPECT_EQ(without_workspace.err, "");
    EXPECT_EQ(below_invalid_workspace.exit_code, kExitOk);
    EXPECT_EQ(below_invalid_workspace.err, "");
    EXPECT_EQ(below_invalid_workspace.out, without_workspace.out);
}

// notch version: private Projects

TEST(WorkspaceCommandTest, PlainVersionInAPrivateProjectIsAnErrorAndWritesNothing) {
    const TestRepository repository;
    repository.dir().write("notch.toml", kPrivateFile);
    repository.git({"add", "."});
    repository.commit("feat: start");
    const std::string before = repository.state();
    const ScopedCurrentPath current(repository.dir().path());

    expectVersionFails({}, kExitProject, kPrivateError);

    EXPECT_EQ(repository.git({"status", "--porcelain"}), "");
    EXPECT_EQ(repository.state(), before);
}

TEST(WorkspaceCommandTest, PlainVersionInAPrivateProjectNeedsNoRepository) {
    const TestRepository isolated_configuration;
    const TempDir dir;
    const std::filesystem::path file = dir.write("notch.toml", kPrivateFile);
    const ScopedCurrentPath current(dir.path());

    expectVersionFails({}, kExitProject, kPrivateError);

    EXPECT_EQ(readFile(file), kPrivateFile);
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "CHANGELOG.md"));
}

// uses is what makes plain `notch version` look for the Workspace.
TEST(WorkspaceCommandTest, PlainVersionInAPrivateProjectNeverSearchesTheWorkspace) {
    const TempDir dir;
    dir.write("contracts/notch.toml", std::string(kPrivateFile) + std::string(kUsesTypes));
    const ScopedCurrentPath current(dir.path() / "contracts");

    expectVersionFails({}, kExitProject, kPrivateError);

    dir.write("notch-workspace.toml", kInvalidWorkspaceFile);
    expectVersionFails({}, kExitProject, kPrivateError);
}

TEST(WorkspaceCommandTest, VersionThatNamesAPrivateProjectVersionsNothing) {
    const TestRepository repository;
    repository.dir().write("notch-workspace.toml", "[workspace]\nmembers = [\"api\", \"contracts\"]\n");
    repository.dir().write("api/notch.toml", kApiFile);
    repository.dir().write("contracts/notch.toml", kPrivateFile);
    repository.git({"add", "."});
    repository.commit("feat: start", "api/file.txt");
    const std::string before = repository.state();
    const std::string private_error(kPrivateError);
    const ScopedCurrentPath current(repository.dir().path());

    expectVersionFails({"contracts"}, kExitUsage, private_error);
    expectVersionFails({"api", "contracts"}, kExitUsage, private_error);
    expectVersionFails({"contracts", "nope", "api", "contracts"}, kExitUsage, private_error + "notch: unknown project 'nope'\n");
    expectVersionFails({"nope", "contracts"}, kExitUsage, "notch: unknown project 'nope'\n" + private_error);

    EXPECT_EQ(repository.git({"status", "--porcelain"}), "");
    EXPECT_EQ(repository.state(), before);
}

TEST(WorkspaceCommandTest, VersionThatNamesAPrivateProjectNeedsNoRepository) {
    const TestRepository isolated_configuration;
    const TempDir dir;
    dir.write("notch-workspace.toml", "[workspace]\nmembers = [\"contracts\"]\n");
    dir.write("contracts/notch.toml", kPrivateFile);
    const ScopedCurrentPath current(dir.path());

    expectVersionFails({"contracts"}, kExitUsage, kPrivateError);
}

}  // namespace
}  // namespace notch
