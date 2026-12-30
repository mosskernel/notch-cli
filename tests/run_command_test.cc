// Tests of the checks `notch run` makes before it runs anything, through run,
// against real files in temporary folders.

#include <algorithm>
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

// A Project with two Targets that each leave their own marker file.
constexpr std::string_view kTwoTargetsFile =
        "[project]\nname = \"demo\"\nversion = \"1.0.0\"\n"
        "[targets.a]\ncommand = \"echo ran > a.txt\"\n"
        "[targets.b]\ncommand = \"echo ran > b.txt\"\n";

// A Project with a Parallel Target, dev, that has a Dependency and lists a
// Target. Both of those leave their own marker file.
constexpr std::string_view kParallelFile =
        "[project]\nname = \"demo\"\nversion = \"1.0.0\"\n"
        "[targets.build]\ncommand = \"echo ran > build.txt\"\n"
        "[targets.server]\ncommand = \"echo ran > server.txt\"\n"
        "[targets.dev]\ndepends_on = [\"build\"]\nparallel = [\"server\"]\n";

constexpr std::string_view kInvalidFile = "[project\nname = 1\n";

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

// Lines of text, without their newlines.
std::vector<std::string> linesOf(const std::string &text) {
    std::vector<std::string> lines;
    std::istringstream stream(text);
    for (std::string line; std::getline(stream, line);) {
        lines.push_back(line);
    }

    return lines;
}

// The names of the marker files (*.txt) that Targets left in root, sorted.
std::vector<std::string> markersIn(const std::filesystem::path &root) {
    std::vector<std::string> markers;
    for (const std::filesystem::directory_entry &entry : std::filesystem::directory_iterator(root)) {
        if (entry.path().extension() == ".txt") {
            markers.push_back(entry.path().filename().string());
        }
    }
    std::ranges::sort(markers);

    return markers;
}

// Arguments

TEST(RunCommandTest, NoTargetNamesIsAUsageErrorEvenWithoutAProjectFile) {
    const TempDir dir;
    dir.mkdir(".git");
    const ScopedCurrentPath current(dir.path());
    const std::vector<std::vector<std::string_view>> command_lines = {{"run"}, {"run", "--"}, {"run", "--", "x"}};

    for (const std::vector<std::string_view> &command_line : command_lines) {
        const Result result = runNotch(command_line);

        EXPECT_EQ(result.exit_code, kExitUsage);
        EXPECT_EQ(result.out, "");
        EXPECT_TRUE(result.err.starts_with("notch: run needs at least one target\n\nUsage: notch ")) << result.err;
    }
}

TEST(RunCommandTest, AnOptionAfterRunIsAUsageError) {
    const TempDir dir;
    dir.write("notch.toml", kBuildFile);
    const ScopedCurrentPath current(dir.path());

    const Result result = runNotch({"run", "-x"});

    EXPECT_EQ(result.exit_code, kExitUsage);
    EXPECT_EQ(result.out, "");
    EXPECT_TRUE(result.err.starts_with("notch: run takes only target names before '--', got '-x'\n\nUsage: notch ")) << result.err;
}

TEST(RunCommandTest, AnOptionAfterATargetNameIsCheckedBeforeTheProjectLoads) {
    const TempDir dir;
    dir.mkdir(".git");
    const ScopedCurrentPath current(dir.path());

    const Result result = runNotch({"run", "dev", "--version"});

    EXPECT_EQ(result.exit_code, kExitUsage);
    EXPECT_EQ(result.out, "");
    EXPECT_TRUE(result.err.starts_with("notch: run takes only target names before '--', got '--version'\n\nUsage: notch ")) << result.err;
}

// Jobs and keep-going

TEST(RunCommandTest, JobsAndKeepGoingAreAcceptedBeforeBetweenAndAfterNames) {
    const std::vector<std::vector<std::string_view>> command_lines = {
            {"run", "-j", "1", "a", "b"},
            {"run", "a", "-j", "1024", "b"},
            {"run", "a", "b", "--jobs", "4"},
            {"run", "a", "-j", "auto", "b"},
            {"run", "a", "b", "-j", "04"},
            {"run", "-j", "0000000000000000000000000000000000000004", "a", "b"},
            {"run", "--keep-going", "a", "b"},
            {"run", "a", "--keep-going", "b"},
            {"run", "a", "b", "--keep-going"},
            {"run", "--keep-going", "a", "--jobs", "2", "b"},
    };

    for (const std::vector<std::string_view> &command_line : command_lines) {
        const TempDir dir;
        dir.write("notch.toml", kTwoTargetsFile);
        const ScopedCurrentPath current(dir.path());

        const Result result = runNotch(command_line);

        EXPECT_EQ(result.exit_code, kExitOk) << ::testing::PrintToString(command_line) << result.err;
        EXPECT_TRUE(std::filesystem::exists(dir.path() / "a.txt")) << ::testing::PrintToString(command_line);
        EXPECT_TRUE(std::filesystem::exists(dir.path() / "b.txt")) << ::testing::PrintToString(command_line);
    }
}

TEST(RunCommandTest, JobsWithAnyOtherValueIsAUsageErrorAndNothingRuns) {
    const TempDir dir;
    dir.write("notch.toml", kBuildFile);
    const ScopedCurrentPath current(dir.path());
    // The last one is 2^64 + 1, which would wrap around to 1.
    const std::vector<std::string_view> values = {
            "0",
            "00",
            "1025",
            "-1",
            "+4",
            "4x",
            "x4",
            " 4",
            "4 ",
            "1.5",
            "0x4",
            "build",
            "",
            "Auto",
            "auto ",
            "--all",
            "--keep-going",
            "-j",
            "123456789012345678901234567890",
            "18446744073709551617",
    };

    for (const std::string_view option : {"-j", "--jobs"}) {
        for (const std::string_view value : values) {
            const Result result = runNotch({"run", option, value, "build"});

            EXPECT_EQ(result.exit_code, kExitUsage) << value;
            EXPECT_EQ(result.out, "") << value;
            EXPECT_TRUE(result.err.starts_with("notch: --jobs needs a number from 1 to 1024 or 'auto', got '" + std::string(value) + "'\n\nUsage: notch ")) << result.err;
            EXPECT_FALSE(std::filesystem::exists(dir.path() / "marker.txt")) << value;
        }
    }
}

TEST(RunCommandTest, WrongJobsAndKeepGoingAreUsageErrorsEvenWithoutAProjectFile) {
    struct Case {
        std::vector<std::string_view> command_line;
        std::string_view message;
    };

    const TempDir dir;
    dir.mkdir(".git");
    const ScopedCurrentPath current(dir.path());
    const std::vector<Case> cases = {
            // No value
            {{"run", "build", "-j"}, "--jobs needs a number from 1 to 1024 or 'auto'"},
            {{"run", "build", "--jobs"}, "--jobs needs a number from 1 to 1024 or 'auto'"},
            {{"run", "build", "-j", "--", "x"}, "--jobs needs a number from 1 to 1024 or 'auto'"},
            {{"run", "build", "-j", "--", "4"}, "--jobs needs a number from 1 to 1024 or 'auto'"},
            // Another value
            {{"run", "build", "-j", "0"}, "--jobs needs a number from 1 to 1024 or 'auto', got '0'"},
            // More than once
            {{"run", "-j", "2", "--jobs", "2", "build"}, "--jobs given more than once"},
            {{"run", "--jobs", "2", "build", "-j", "nope"}, "--jobs given more than once"},
            {{"run", "build", "-j", "2", "-j"}, "--jobs given more than once"},
            {{"run", "--keep-going", "build", "--keep-going"}, "--keep-going given more than once"},
            // No space before the value
            {{"run", "-j4", "build"}, "run takes only target names before '--', got '-j4'"},
            {{"run", "--jobs=4", "build"}, "run takes only target names before '--', got '--jobs=4'"},
            // The first error from left to right
            {{"run", "-j", "0", "-x"}, "--jobs needs a number from 1 to 1024 or 'auto', got '0'"},
            {{"run", "-x", "-j", "0"}, "run takes only target names before '--', got '-x'"},
            {{"run", "--all", "--all", "-j"}, "--all given more than once"},
            {{"run", "--keep-going", "--keep-going", "-j", "0"}, "--keep-going given more than once"},
            // Options before names and Target arguments
            {{"run", "-j", "0"}, "--jobs needs a number from 1 to 1024 or 'auto', got '0'"},
            {{"run", "a", "b", "-j", "0", "--", "x"}, "--jobs needs a number from 1 to 1024 or 'auto', got '0'"},
            {{"run", "-j", "2", "--keep-going"}, "run needs at least one target"},
    };

    for (const Case &test_case : cases) {
        const Result result = runNotch(test_case.command_line);

        EXPECT_EQ(result.exit_code, kExitUsage) << result.err;
        EXPECT_EQ(result.out, "");
        EXPECT_TRUE(result.err.starts_with("notch: " + std::string(test_case.message) + "\n\nUsage: notch ")) << ::testing::PrintToString(test_case.command_line) << result.err;
    }
}

TEST(RunCommandTest, JobsAndKeepGoingAfterTheSeparatorAreTargetArguments) {
    const TempDir dir;
    dir.write("notch.toml", kBuildFile);
    const ScopedCurrentPath current(dir.path());

    const Result result = runNotch({"run", "--keep-going", "build", "-j", "2", "--", "-j", "--keep-going", "--keep-going"});

    EXPECT_EQ(result.exit_code, kExitOk) << result.err;
    EXPECT_NE(result.err.find("> build: echo ran > marker.txt -j --keep-going --keep-going\n"), std::string::npos) << result.err;
    EXPECT_TRUE(std::filesystem::exists(dir.path() / "marker.txt"));
}

// Target arguments

TEST(RunCommandTest, ArgumentsForSeveralNamesAreAUsageErrorEvenWithoutAProjectFile) {
    const TempDir dir;
    dir.mkdir(".git");
    const ScopedCurrentPath current(dir.path());
    const std::vector<std::vector<std::string_view>> command_lines = {{"run", "a", "b", "--", "x"}, {"run", "a", "a", "--", "x"}};

    for (const std::vector<std::string_view> &command_line : command_lines) {
        const Result result = runNotch(command_line);

        EXPECT_EQ(result.exit_code, kExitUsage);
        EXPECT_EQ(result.out, "");
        EXPECT_TRUE(result.err.starts_with("notch: arguments after '--' need exactly one target, got 2\n\nUsage: notch ")) << result.err;
    }
}

TEST(RunCommandTest, ArgumentsForSeveralTargetsRunNothing) {
    const TempDir dir;
    dir.write("notch.toml", kTwoTargetsFile);
    const ScopedCurrentPath current(dir.path());

    const Result result = runNotch({"run", "a", "b", "--", "x"});

    EXPECT_EQ(result.exit_code, kExitUsage);
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "a.txt"));
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "b.txt"));
}

TEST(RunCommandTest, AnOptionAmongTheNamesIsReportedBeforeTheNumberOfNames) {
    const TempDir dir;
    dir.mkdir(".git");
    const ScopedCurrentPath current(dir.path());

    const Result result = runNotch({"run", "a", "-x", "--", "y"});

    EXPECT_EQ(result.exit_code, kExitUsage);
    EXPECT_TRUE(result.err.starts_with("notch: run takes only target names before '--', got '-x'\n\n")) << result.err;
}

TEST(RunCommandTest, NothingAfterTheSeparatorRunsEveryNamedTargetAsWithoutIt) {
    const std::vector<std::vector<std::string_view>> name_lists = {{"run", "a"}, {"run", "a", "b"}};

    for (const std::vector<std::string_view> &without : name_lists) {
        const TempDir dir;
        dir.write("notch.toml", kTwoTargetsFile);
        const ScopedCurrentPath current(dir.path());
        std::vector<std::string_view> with = without;
        with.push_back("--");

        const Result expected = runNotch(without);
        std::filesystem::remove(dir.path() / "a.txt");
        std::filesystem::remove(dir.path() / "b.txt");
        const Result result = runNotch(with);

        EXPECT_EQ(result.exit_code, kExitOk);
        EXPECT_EQ(result.out, expected.out);
        EXPECT_EQ(result.err, expected.err);
        EXPECT_TRUE(std::filesystem::exists(dir.path() / "a.txt"));
        EXPECT_EQ(std::filesystem::exists(dir.path() / "b.txt"), without.size() == 3);
    }
}

TEST(RunCommandTest, OptionsAndEmptyArgumentsAfterTheSeparatorAreNotReadByNotch) {
    const std::vector<std::string_view> arguments = {"--help", "--version", "-f", "-x", "--", "nope", ""};

    for (const std::string_view argument : arguments) {
        const TempDir dir;
        dir.write("notch.toml", kBuildFile);
        const ScopedCurrentPath current(dir.path());

        const Result result = runNotch({"run", "build", "--", argument});

        EXPECT_EQ(result.exit_code, kExitOk) << argument << ": " << result.err;
        EXPECT_EQ(result.out, "") << argument;
        EXPECT_TRUE(std::filesystem::exists(dir.path() / "marker.txt")) << argument;
    }
}

TEST(RunCommandTest, ArgumentsForAParallelTargetAreRefusedAndNothingRuns) {
    const TempDir dir;
    dir.write("notch.toml", kParallelFile);
    const ScopedCurrentPath current(dir.path());

    const Result result = runNotch({"run", "dev", "--", "x"});

    EXPECT_EQ(result.exit_code, kExitUsage);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, "notch: arguments after '--' cannot be used with parallel target 'dev'\n");
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "build.txt"));
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "server.txt"));
}

TEST(RunCommandTest, AnEmptyArgumentForAParallelTargetIsRefusedToo) {
    const TempDir dir;
    dir.write("notch.toml", kParallelFile);
    const ScopedCurrentPath current(dir.path());

    const Result result = runNotch({"run", "dev", "--", ""});

    EXPECT_EQ(result.exit_code, kExitUsage);
    EXPECT_EQ(result.err, "notch: arguments after '--' cannot be used with parallel target 'dev'\n");
}

TEST(RunCommandTest, ATargetThatAParallelTargetListsTakesArguments) {
    const TempDir dir;
    dir.write("notch.toml", kParallelFile);
    const ScopedCurrentPath current(dir.path());

    const Result result = runNotch({"run", "server", "--", "x"});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.err, "> server: echo ran > server.txt x\n");
    EXPECT_TRUE(std::filesystem::exists(dir.path() / "server.txt"));
}

// Project

TEST(RunCommandTest, NoProjectFilePrintsTheNotFoundError) {
    const TempDir dir;
    dir.mkdir(".git");
    const ScopedCurrentPath current(dir.path());

    const Result result = runNotch({"run", "build"});

    EXPECT_EQ(result.exit_code, kExitProject);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, "notch: no notch.toml found in " + dir.path().string() + " or its parents\n");
}

TEST(RunCommandTest, AnInvalidProjectFilePrintsItsDiagnosticsBeforeTargetNamesAreChecked) {
    const TempDir dir;
    const std::filesystem::path file = dir.write("notch.toml", kInvalidFile);
    const ScopedCurrentPath current(dir.path());

    const Result result = runNotch({"run", "nope"});

    EXPECT_EQ(result.exit_code, kExitProject);
    EXPECT_EQ(result.out, "");
    EXPECT_TRUE(result.err.starts_with(file.string() + ":")) << result.err;
    EXPECT_EQ(result.err.find("unknown target"), std::string::npos) << result.err;
}

TEST(RunCommandTest, FileLoadsThatProjectFile) {
    const TempDir dir;
    dir.mkdir(".git");
    const std::filesystem::path file = dir.write("other/notch.toml", kInvalidFile);
    const ScopedCurrentPath current(dir.path());

    const Result result = runNotch({"-f", "other/notch.toml", "run", "build"});

    EXPECT_EQ(result.exit_code, kExitProject);
    EXPECT_TRUE(result.err.starts_with(file.string() + ":")) << result.err;
}

// Target names

TEST(RunCommandTest, AnUnknownTargetIsAUsageErrorWithoutUsage) {
    const TempDir dir;
    dir.write("notch.toml", kBuildFile);
    const ScopedCurrentPath current(dir.path());

    const Result result = runNotch({"run", "nope"});

    EXPECT_EQ(result.exit_code, kExitUsage);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, "notch: unknown target 'nope'\n");
}

TEST(RunCommandTest, AnUnknownTargetWithArgumentsIsAUsageErrorWithoutUsage) {
    const TempDir dir;
    dir.write("notch.toml", kBuildFile);
    const ScopedCurrentPath current(dir.path());

    const Result result = runNotch({"run", "nope", "--", "x"});

    EXPECT_EQ(result.exit_code, kExitUsage);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, "notch: unknown target 'nope'\n");
}

TEST(RunCommandTest, EveryUnknownTargetIsReportedOnceInOrderAndNothingRuns) {
    const TempDir dir;
    dir.write("notch.toml", kBuildFile);
    const ScopedCurrentPath current(dir.path());

    const Result result = runNotch({"run", "nope", "build", "nope", "other"});

    EXPECT_EQ(result.exit_code, kExitUsage);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(linesOf(result.err), (std::vector<std::string>{"notch: unknown target 'nope'", "notch: unknown target 'other'"}));
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "marker.txt"));
}

// Force

TEST(RunCommandTest, ForceIsAcceptedBeforeBetweenAndAfterNames) {
    const std::vector<std::vector<std::string_view>> command_lines = {
            {"run", "--force", "a", "b"},
            {"run", "a", "--force", "b"},
            {"run", "a", "-j", "2", "b", "--keep-going", "--force"},
    };

    for (const std::vector<std::string_view> &command_line : command_lines) {
        const TempDir dir;
        dir.write("notch.toml", kTwoTargetsFile);
        const ScopedCurrentPath current(dir.path());

        const Result result = runNotch(command_line);

        EXPECT_EQ(result.exit_code, kExitOk) << ::testing::PrintToString(command_line) << result.err;
        EXPECT_TRUE(std::filesystem::exists(dir.path() / "a.txt")) << ::testing::PrintToString(command_line);
        EXPECT_TRUE(std::filesystem::exists(dir.path() / "b.txt")) << ::testing::PrintToString(command_line);
    }
}

TEST(RunCommandTest, ForceGivenTwiceIsAUsageErrorFoundFromLeftToRight) {
    const TempDir dir;
    dir.mkdir(".git");
    const ScopedCurrentPath current(dir.path());

    struct TestCase {
        std::vector<std::string_view> command_line;
        std::string_view message;
    };
    const std::vector<TestCase> test_cases = {
            {{"run", "--force", "--force"}, "--force given more than once"},
            {{"run", "--force", "build", "--force", "-j", "0"}, "--force given more than once"},
            {{"run", "--keep-going", "--force", "--keep-going", "--force"}, "--keep-going given more than once"},
            {{"run", "--force"}, "run needs at least one target"},
    };

    for (const TestCase &test_case : test_cases) {
        const Result result = runNotch(test_case.command_line);

        EXPECT_EQ(result.exit_code, kExitUsage) << result.err;
        EXPECT_EQ(result.out, "");
        EXPECT_TRUE(result.err.starts_with("notch: " + std::string(test_case.message) + "\n\nUsage: notch ")) << result.err;
    }
}

TEST(RunCommandTest, ForceAfterTheSeparatorIsATargetArgument) {
    const TempDir dir;
    dir.write("notch.toml", kBuildFile);
    const ScopedCurrentPath current(dir.path());

    const Result result = runNotch({"run", "--force", "build", "--", "--force", "--force"});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_NE(result.err.find("> build: echo ran > marker.txt --force --force\n"), std::string::npos) << result.err;
}

// Entries outside the Project

// A Project with a Target that has an Input directly above the Project root, and
// one that has none. Both leave a marker file in the Project root.
constexpr std::string_view kOutsideFile =
        "[project]\nname = \"demo\"\nversion = \"1.0.0\"\n"
        "[targets.build]\ncommand = \"echo ran > marker.txt\"\ninputs = [\"../shared.txt\"]\n"
        "[targets.plain]\ncommand = \"echo ran > plain.txt\"\n";

TEST(RunCommandTest, AnOutsideEntryWithoutAWorkspaceFileRunsNothingAlsoWithForce) {
    const TempDir dir;
    const std::filesystem::path file = dir.write("app/notch.toml", kOutsideFile);
    const ScopedCurrentPath current(file.parent_path());
    const std::vector<std::vector<std::string_view>> command_lines = {{"run", "plain", "build"}, {"run", "--force", "plain", "build"}};

    for (const std::vector<std::string_view> &command_line : command_lines) {
        const Result result = runNotch(command_line);

        EXPECT_EQ(result.exit_code, kExitProject);
        EXPECT_EQ(result.out, "");
        EXPECT_EQ(result.err, file.string() + ":6:11: '../shared.txt' is outside the project, but there is no notch-workspace.toml in " +
                                      file.parent_path().string() + " or its parents\n");
        EXPECT_FALSE(std::filesystem::exists(file.parent_path() / "plain.txt"));
        EXPECT_FALSE(std::filesystem::exists(file.parent_path() / "marker.txt"));
    }
}

TEST(RunCommandTest, AnOutsideEntryBelowABrokenWorkspaceFileRunsWithPlainNames) {
    const TempDir dir;
    dir.write("notch-workspace.toml", "[broken\n");
    dir.write("shared.txt", "shared");
    const std::filesystem::path file = dir.write("app/notch.toml", kOutsideFile);
    const ScopedCurrentPath current(file.parent_path());

    const Result result = runNotch({"run", "build"});

    EXPECT_EQ(result.exit_code, kExitOk) << result.err;
    EXPECT_EQ(result.err, "> build: echo ran > marker.txt\n");
    EXPECT_TRUE(std::filesystem::exists(file.parent_path() / "marker.txt"));
}

TEST(RunCommandTest, AnEntryAboveTheWorkspaceRootOfAnotherProjectRunsNothing) {
    const TempDir dir;
    dir.write("notch-workspace.toml", "[workspace]\nmembers = [\"app\", \"lib\"]\n");
    const std::filesystem::path lib = dir.write("lib/notch.toml",
                                                "[project]\nname = \"lib\"\nversion = \"1.0.0\"\n"
                                                "[targets.build]\ncommand = \"echo ran > marker.txt\"\noutputs = [\"../../out\"]\n");
    const std::filesystem::path app = dir.write("app/notch.toml",
                                                "[project]\nname = \"app\"\nversion = \"1.0.0\"\n"
                                                "[targets.build]\ncommand = \"echo ran > marker.txt\"\ndepends_on = [\"lib/build\"]\n");
    const ScopedCurrentPath current(app.parent_path());
    const std::vector<std::vector<std::string_view>> command_lines = {{"run", "build"}, {"run", "app/build"}, {"run", "--all", "build"}};

    for (const std::vector<std::string_view> &command_line : command_lines) {
        const Result result = runNotch(command_line);

        EXPECT_EQ(result.exit_code, kExitProject);
        EXPECT_EQ(result.err, lib.string() + ":6:12: '../../out' is outside the workspace root " + dir.path().string() + "\n");
        EXPECT_FALSE(std::filesystem::exists(lib.parent_path() / "marker.txt"));
    }
}

TEST(RunCommandTest, ARunWithoutTheTargetThatHasAnOutsideEntryNeedsNoWorkspaceFile) {
    const TempDir dir;
    const std::filesystem::path file = dir.write("app/notch.toml", kOutsideFile);
    const ScopedCurrentPath current(file.parent_path());

    const Result result = runNotch({"run", "plain"});

    EXPECT_EQ(result.exit_code, kExitOk) << result.err;
    EXPECT_TRUE(std::filesystem::exists(file.parent_path() / "plain.txt"));
}

TEST(RunCommandTest, ProjectWithAnOutsideEntryNeedsNoWorkspaceFile) {
    const TempDir dir;
    const std::filesystem::path file = dir.write("app/notch.toml", kOutsideFile);
    const ScopedCurrentPath current(file.parent_path());

    const Result result = runNotch({"project"});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.err, "");
}

// Inputs of other Projects

// A Project whose Shared Inputs include those of core. build reaches core through them,
// direct names it itself, and test depends on build. lint and plain reach no other
// Project. Every Target leaves its own marker file, which is none of its Inputs.
constexpr std::string_view kSharedInputsFile =
        "[project]\nname = \"app\"\nversion = \"1.0.0\"\ninputs = [\"notch.toml\", \"@core\"]\n"
        "[targets.build]\ncommand = \"echo ran > build.txt\"\ninputs = [\"@app\"]\n"
        "[targets.direct]\ncommand = \"echo ran > direct.txt\"\ninputs = [\"@core\"]\n"
        "[targets.test]\ncommand = \"echo ran > test.txt\"\ndepends_on = [\"build\"]\n"
        "[targets.lint]\ncommand = \"echo ran > lint.txt\"\ninputs = [\"notch.toml\"]\n"
        "[targets.plain]\ncommand = \"echo ran > plain.txt\"\n";

// The Project core, with Shared Inputs and a Target that leaves a marker file.
constexpr std::string_view kCoreFile =
        "[project]\nname = \"core\"\nversion = \"1.0.0\"\ninputs = [\"notch.toml\"]\n"
        "[targets.build]\ncommand = \"echo ran > build.txt\"\n";

TEST(RunCommandTest, InputsOfAnotherProjectWithoutAWorkspaceFileRunNothing) {
    struct TestCase {
        std::vector<std::string_view> command_line;
        std::string_view target;
    };
    const std::vector<TestCase> test_cases = {
            {{"run", "plain", "build"}, "build"},
            {{"run", "plain", "direct"}, "direct"},
            {{"run", "plain", "test"}, "build"},
            {{"run", "--force", "-j", "2", "plain", "build"}, "build"},
    };

    for (const TestCase &test_case : test_cases) {
        const TempDir dir;
        dir.write("notch.toml", kSharedInputsFile);
        const ScopedCurrentPath current(dir.path());

        const Result result = runNotch(test_case.command_line);

        EXPECT_EQ(result.exit_code, kExitProject);
        EXPECT_EQ(result.out, "");
        EXPECT_EQ(result.err, "notch: target '" + std::string(test_case.target) +
                                      "' takes the inputs of project 'core', but no notch-workspace.toml was found in " +
                                      dir.path().string() + " or its parents\n");
        EXPECT_EQ(markersIn(dir.path()), std::vector<std::string>{}) << ::testing::PrintToString(test_case.command_line);
    }
}

TEST(RunCommandTest, InputsOfAnotherProjectLoadTheWorkspaceAndQualifyNames) {
    for (const std::string_view target : {"build", "direct"}) {
        const TempDir dir;
        dir.write("notch-workspace.toml", "[workspace]\nmembers = [\"app\", \"core\"]\n");
        const std::filesystem::path core = dir.write("core/notch.toml", kCoreFile);
        const std::filesystem::path app = dir.write("app/notch.toml", kSharedInputsFile);
        const ScopedCurrentPath current(app.parent_path());
        const std::string name(target);

        const Result result = runNotch({"run", target});

        EXPECT_EQ(result.exit_code, kExitOk) << result.err;
        EXPECT_NE(result.err.find("> app/" + name + ": echo ran > " + name + ".txt\n"), std::string::npos) << result.err;
        EXPECT_EQ(markersIn(app.parent_path()), std::vector<std::string>{name + ".txt"});
        EXPECT_EQ(markersIn(core.parent_path()), std::vector<std::string>{});
    }
}

TEST(RunCommandTest, InputsOfAnotherProjectNeedTheCurrentProjectToBeAMember) {
    const TempDir dir;
    const std::filesystem::path workspace = dir.write("notch-workspace.toml", "[workspace]\nmembers = [\"core\"]\n");
    dir.write("core/notch.toml", kCoreFile);
    const std::filesystem::path app = dir.write("app/notch.toml", kSharedInputsFile);
    const ScopedCurrentPath current(app.parent_path());

    const Result result = runNotch({"run", "plain", "build"});

    EXPECT_EQ(result.exit_code, kExitProject);
    EXPECT_EQ(result.err, "notch: " + app.string() + " is not a member of " + workspace.string() + "\n");
    EXPECT_EQ(markersIn(app.parent_path()), std::vector<std::string>{});
}

TEST(RunCommandTest, InputsOfAnotherProjectBelowABrokenWorkspaceFileRunNothing) {
    const TempDir dir;
    const std::filesystem::path workspace = dir.write("notch-workspace.toml", "[broken\n");
    const std::filesystem::path app = dir.write("app/notch.toml", kSharedInputsFile);
    const ScopedCurrentPath current(app.parent_path());

    const Result result = runNotch({"run", "plain", "build"});

    EXPECT_EQ(result.exit_code, kExitProject);
    EXPECT_TRUE(result.err.starts_with(workspace.string() + ":1:")) << result.err;
    EXPECT_EQ(markersIn(app.parent_path()), std::vector<std::string>{});
}

TEST(RunCommandTest, TargetsThatReachNoOtherProjectNeedNoWorkspaceFile) {
    for (const bool broken_workspace : {false, true}) {
        const TempDir dir;
        if (broken_workspace) {
            dir.write("notch-workspace.toml", "[broken\n");
        }
        const std::filesystem::path app = dir.write("app/notch.toml", kSharedInputsFile);
        const ScopedCurrentPath current(app.parent_path());

        const Result result = runNotch({"run", "lint", "plain"});

        EXPECT_EQ(result.exit_code, kExitOk) << result.err;
        EXPECT_EQ(result.err, "> lint: echo ran > lint.txt\n> plain: echo ran > plain.txt\n");
        EXPECT_EQ(markersIn(app.parent_path()), (std::vector<std::string>{"lint.txt", "plain.txt"}));
    }
}

// Services that would keep the run from going on

// A Project with two Services that nothing needs, api and web, a Target that needs the
// Service mail, seed, and ordinary Targets. dev lists both api and web. Every Target
// leaves its own marker file and ends by itself, so that a run that isn't refused ends.
constexpr std::string_view kServicesFile =
        "[project]\nname = \"demo\"\nversion = \"1.0.0\"\n"
        "[targets.api]\ncommand = \"echo ran > api.txt\"\nready = \"true\"\n"
        "[targets.web]\ncommand = \"echo ran > web.txt\"\nready = \"true\"\n"
        "[targets.mail]\ncommand = \"echo ran > mail.txt\"\nready = \"true\"\n"
        "[targets.seed]\ncommand = \"echo ran > seed.txt\"\ndepends_on = [\"mail\"]\n"
        "[targets.build]\ncommand = \"echo ran > build.txt\"\n"
        "[targets.test]\ncommand = \"echo ran > test.txt\"\n"
        "[targets.outside]\ncommand = \"echo ran > outside.txt\"\ninputs = [\"../shared.txt\"]\n"
        "[targets.dev]\nparallel = [\"api\", \"web\"]\n";

TEST(RunCommandTest, AServiceThatKeepsLaterTargetsFromStartingIsRefusedAndNothingRuns) {
    struct TestCase {
        std::vector<std::string_view> command_line;
        std::string_view service;
        std::string_view next;
    };
    const std::vector<TestCase> test_cases = {
            {{"run", "api", "web"}, "api", "web"},
            {{"run", "api", "test"}, "api", "test"},
            {{"run", "build", "api", "test"}, "api", "test"},
            {{"run", "api", "seed"}, "api", "mail"},
            {{"run", "mail", "dev"}, "mail", "dev"},
            {{"run", "--keep-going", "--force", "api", "web"}, "api", "web"},
    };

    for (const TestCase &test_case : test_cases) {
        const TempDir dir;
        dir.write("notch.toml", kServicesFile);
        const ScopedCurrentPath current(dir.path());

        const Result result = runNotch(test_case.command_line);

        EXPECT_EQ(result.exit_code, kExitUsage);
        EXPECT_EQ(result.out, "");
        EXPECT_EQ(result.err, "notch: service '" + std::string(test_case.service) + "' keeps running, so '" + std::string(test_case.next) +
                                      "' would never start: use -j, or list both in 'parallel'\n");
        EXPECT_EQ(markersIn(dir.path()), std::vector<std::string>{}) << ::testing::PrintToString(test_case.command_line);
    }
}

TEST(RunCommandTest, AServiceThatKeepsNothingFromStartingRuns) {
    struct TestCase {
        std::vector<std::string_view> command_line;
        std::vector<std::string> markers;
    };
    const std::vector<TestCase> test_cases = {
            {{"run", "api"}, {"api.txt"}},
            {{"run", "build", "api"}, {"api.txt", "build.txt"}},
            {{"run", "dev", "build"}, {"api.txt", "build.txt", "web.txt"}},
            {{"run", "-j", "2", "api", "web"}, {"api.txt", "web.txt"}},
            {{"run", "-j", "1", "api", "test"}, {"api.txt", "test.txt"}},
    };

    for (const TestCase &test_case : test_cases) {
        const TempDir dir;
        dir.write("notch.toml", kServicesFile);
        const ScopedCurrentPath current(dir.path());

        const Result result = runNotch(test_case.command_line);

        EXPECT_EQ(result.exit_code, kExitOk) << ::testing::PrintToString(test_case.command_line) << result.err;
        EXPECT_EQ(markersIn(dir.path()), test_case.markers) << ::testing::PrintToString(test_case.command_line);
    }
}

TEST(RunCommandTest, AnUnknownTargetIsReportedBeforeAServiceThatKeepsRunning) {
    const TempDir dir;
    dir.write("notch.toml", kServicesFile);
    const ScopedCurrentPath current(dir.path());

    const Result result = runNotch({"run", "api", "web", "nope"});

    EXPECT_EQ(result.exit_code, kExitUsage);
    EXPECT_EQ(result.err, "notch: unknown target 'nope'\n");
}

TEST(RunCommandTest, AnOutsideEntryIsReportedBeforeAServiceThatKeepsRunning) {
    const TempDir dir;
    const std::filesystem::path file = dir.write("app/notch.toml", kServicesFile);
    const ScopedCurrentPath current(file.parent_path());

    const Result result = runNotch({"run", "api", "outside"});

    EXPECT_EQ(result.exit_code, kExitProject);
    EXPECT_NE(result.err.find("'../shared.txt' is outside the project"), std::string::npos) << result.err;
    EXPECT_EQ(result.err.find("keeps running"), std::string::npos) << result.err;
    EXPECT_EQ(markersIn(file.parent_path()), std::vector<std::string>{});
}

// Help

TEST(RunCommandTest, HelpListsTheRunSubcommand) {
    const Result result = runNotch({"--help"});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_NE(result.out.find("\n  run [--all] [-j|--jobs <n>] [--keep-going] [--force] <target>... [-- <arg>...]\n"
                              "                      run targets and their dependencies;\n"
                              "                      <project>/<target> names a target in another project;\n"
                              "                      --all runs them in every project of the workspace;\n"
                              "                      arguments after -- go to the target's last step;\n"
                              "                      --jobs runs up to <n> of them at the same time,\n"
                              "                      or one per processor core with 'auto';\n"
                              "                      --keep-going goes on after a failure with every\n"
                              "                      target that doesn't depend on the failed one;\n"
                              "                      --force also runs targets that are up to date\n"),
              std::string::npos)
            << result.out;
}

}  // namespace
}  // namespace notch
