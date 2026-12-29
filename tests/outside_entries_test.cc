// Tests of the check on entries of inputs and outputs that lead out of their Project,
// with real Project files in temporary folders.

#include "notch/outside_entries.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "notch/project.h"
#include "notch/qualified_name.h"
#include "notch/workspace.h"
#include "test_support.h"

namespace notch {
namespace {

constexpr std::string_view kNoWorkspace = "' is outside the project, but there is no notch-workspace.toml in ";

class OutsideEntriesTest : public testing::Test {
protected:
    // Writes the Project file of a Project called name in folder, which holds targets
    // from its fourth line on, and loads it.
    Project project(const std::filesystem::path &folder, const std::string &name, const std::string &targets) const {
        return loadProject(dir_.write(folder / "notch.toml", "[project]\nname = \"" + name + "\"\nversion = \"1.0.0\"\n" + targets));
    }

    // Makes folder a Workspace root. The file is broken, since nothing may read it.
    void addWorkspaceFile(const std::filesystem::path &folder) const {
        dir_.write(folder / kWorkspaceFileName, "[broken\n");
    }

    // relative inside the temporary folder, as notch prints it; "" is that folder itself.
    std::string pathOf(const std::filesystem::path &relative) const {
        if (relative.empty()) return dir_.path().string();

        return (dir_.path() / relative).make_preferred().string();
    }

    // The diagnostics as notch prints them.
    static std::vector<std::string> find(const std::vector<Project> &projects, const std::vector<QualifiedName> &targets) {
        std::vector<std::string> lines;
        for (const Diagnostic &diagnostic : findOutsideEntries(projects, targets)) {
            lines.push_back(formatDiagnostic(diagnostic));
        }

        return lines;
    }

    TempDir dir_;
};

using Lines = std::vector<std::string>;

TEST_F(OutsideEntriesTest, EntriesInsideTheProjectNeedNoWorkspaceFile) {
    const Project app = project("app", "app",
                                "[targets.build]\ncommand = \"x\"\n"
                                "inputs = [\".\", \"./src/**\", \"..src\", \"...\", \"!..old/**\"]\noutputs = [\"dist\", \"!..\", \"..dist/a\"]\n");

    EXPECT_EQ(find({app}, {{"app", "build"}}), Lines{});
}

TEST_F(OutsideEntriesTest, EveryEntryThatStartsWithDotDotNeedsAWorkspaceFile) {
    const Project app = project("app", "app",
                                "[targets.build]\ncommand = \"x\"\n"
                                "inputs = [\"src\", \"..\", \"!../a/**\", \"./../a\", \"../app/src\"]\noutputs = [\"../b\"]\n");

    const std::string file = pathOf("app/notch.toml");
    const std::string rest = std::string(kNoWorkspace) + pathOf("app") + " or its parents";
    EXPECT_EQ(find({app}, {{"app", "build"}}),
              (Lines{
                      file + ":6:18: '.." + rest,
                      file + ":6:24: '!../a/**" + rest,
                      file + ":6:36: './../a" + rest,
                      file + ":6:46: '../app/src" + rest,
                      file + ":7:12: '../b" + rest,
              }));
}

TEST_F(OutsideEntriesTest, EntriesUpToTheWorkspaceRootAreAccepted) {
    addWorkspaceFile("");
    const Project app = project("libs/app", "app",
                                "[targets.build]\ncommand = \"x\"\n"
                                "inputs = [\"../../lock.json\", \"../..\", \"../../*\", \"../api/src/**\", \"!.././../secret\"]\n"
                                "outputs = [\"../../out\"]\n");

    EXPECT_EQ(find({app}, {{"app", "build"}}), Lines{});
}

TEST_F(OutsideEntriesTest, EntriesAboveTheWorkspaceRootAreProblems) {
    addWorkspaceFile("work");
    // The second one leads back into the Workspace.
    const Project app = project("work/app", "app",
                                "[targets.build]\ncommand = \"x\"\n"
                                "inputs = [\"../a\", \"../../work/a\", \"!.././../a\"]\noutputs = [\"../../work2\"]\n");

    const std::string file = pathOf("work/app/notch.toml");
    const std::string rest = "' is outside the workspace root " + pathOf("work");
    EXPECT_EQ(find({app}, {{"app", "build"}}),
              (Lines{
                      file + ":6:19: '../../work/a" + rest,
                      file + ":6:35: '!.././../a" + rest,
                      file + ":7:12: '../../work2" + rest,
              }));
}

TEST_F(OutsideEntriesTest, AProjectInTheWorkspaceRootCannotLeaveIt) {
    addWorkspaceFile("work");
    const Project app = project("work", "app", "[targets.build]\ncommand = \"x\"\ninputs = [\"../a\"]\n");

    EXPECT_EQ(find({app}, {{"app", "build"}}),
              Lines{pathOf("work/notch.toml") + ":6:11: '../a' is outside the workspace root " + pathOf("work")});
}

TEST_F(OutsideEntriesTest, TheNearestWorkspaceFileCounts) {
    addWorkspaceFile("");
    addWorkspaceFile("inner");
    const Project app = project("inner/app", "app", "[targets.build]\ncommand = \"x\"\ninputs = [\"../../a\"]\n");

    EXPECT_EQ(find({app}, {{"app", "build"}}),
              Lines{pathOf("inner/app/notch.toml") + ":6:11: '../../a' is outside the workspace root " + pathOf("inner")});
}

TEST_F(OutsideEntriesTest, MoreDotDotThanThereAreFoldersIsAboveTheWorkspaceRoot) {
    addWorkspaceFile("");
    std::string entry = "a";
    for (int count = 0; count < 100; ++count) {
        entry.insert(0, "../");
    }
    const Project app = project("app", "app", "[targets.build]\ncommand = \"x\"\ninputs = [\"" + entry + "\"]\n");

    EXPECT_EQ(find({app}, {{"app", "build"}}),
              Lines{pathOf("app/notch.toml") + ":6:11: '" + entry + "' is outside the workspace root " + pathOf("")});
}

TEST_F(OutsideEntriesTest, OnlyTargetsInTheRunOrderCount) {
    const Project app = project("app", "app",
                                "[targets.other]\ncommand = \"x\"\ninputs = [\"../a\"]\n"
                                "[targets.build]\ncommand = \"x\"\ninputs = [\"src\"]\n");

    EXPECT_EQ(find({app}, {{"app", "build"}}), Lines{});
}

TEST_F(OutsideEntriesTest, DependenciesAndListedTargetsCountAndAreSortedByPosition) {
    const Project app = project("app", "app",
                                "[targets.listed]\ncommand = \"x\"\noutputs = [\"../a\"]\n"
                                "[targets.dependency]\ncommand = \"x\"\ninputs = [\"../b\"]\n"
                                "[targets.dev]\ndepends_on = [\"dependency\"]\nparallel = [\"listed\"]\n");

    const std::string file = pathOf("app/notch.toml");
    const std::string rest = std::string(kNoWorkspace) + pathOf("app") + " or its parents";
    EXPECT_EQ(find({app}, {{"app", "dev"}}), (Lines{file + ":6:12: '../a" + rest, file + ":9:11: '../b" + rest}));
}

TEST_F(OutsideEntriesTest, ProblemsComeByProjectInRunOrder) {
    addWorkspaceFile("");
    // The Run order is web/last, api/build, web/first, and api comes first in the Workspace.
    const Project api = project("api", "api", "[targets.build]\ncommand = \"x\"\ninputs = [\"../../c\"]\n");
    const Project web = project("web", "web",
                                "[targets.first]\ncommand = \"x\"\ninputs = [\"../../a\"]\ndepends_on = [\"last\", \"api/build\"]\n"
                                "[targets.last]\ncommand = \"x\"\ninputs = [\"../../b\"]\n");

    const std::string rest = "' is outside the workspace root " + pathOf("");
    EXPECT_EQ(find({api, web}, {{"web", "first"}}),
              (Lines{
                      pathOf("web/notch.toml") + ":6:11: '../../a" + rest,
                      pathOf("web/notch.toml") + ":10:11: '../../b" + rest,
                      pathOf("api/notch.toml") + ":6:11: '../../c" + rest,
              }));
}

}  // namespace
}  // namespace notch
