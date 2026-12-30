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
    // Writes the Project file of a Project called name in folder, which holds rest, the
    // other keys of [project] and the Targets, from its fourth line on, and loads it.
    Project project(const std::filesystem::path &folder, const std::string &name, const std::string &rest) const {
        return loadProject(dir_.write(folder / "notch.toml", "[project]\nname = \"" + name + "\"\nversion = \"1.0.0\"\n" + rest));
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

TEST_F(OutsideEntriesTest, SharedInputsOfTheOwnProjectCount) {
    const Project app = project("app", "app",
                                "inputs = [\"src\", \"../a\", \"!../b\"]\n"
                                "[targets.build]\ncommand = \"x\"\ninputs = [\"@app\"]\n");

    const std::string file = pathOf("app/notch.toml");
    const std::string rest = std::string(kNoWorkspace) + pathOf("app") + " or its parents";
    EXPECT_EQ(find({app}, {{"app", "build"}}), (Lines{file + ":4:18: '../a" + rest, file + ":4:26: '!../b" + rest}));
}

TEST_F(OutsideEntriesTest, SharedInputsThatNoTargetInTheRunReachesDoNotCount) {
    const Project core = project("core", "core", "inputs = [\"../a\"]\n");
    const Project app = project("app", "app",
                                "inputs = [\"../b\", \"@core\"]\n"
                                "[targets.build]\ncommand = \"x\"\ninputs = [\"src\"]\n"
                                "[targets.other]\ncommand = \"x\"\ninputs = [\"@app\"]\n"
                                "[targets.serve]\ncommand = \"x\"\n");

    EXPECT_EQ(find({core, app}, {{"app", "build"}, {"app", "serve"}}), Lines{});
}

TEST_F(OutsideEntriesTest, SharedInputsCountFromTheRootOfTheirOwnProject) {
    addWorkspaceFile("work");
    // From the root of app, both entries of core would be above the Workspace root.
    const Project core = project("work/libs/core", "core", "inputs = [\"../../a\", \"../../../b\"]\n");
    const Project app = project("work/app", "app", "[targets.build]\ncommand = \"x\"\ninputs = [\"@core\"]\n");

    EXPECT_EQ(find({app, core}, {{"app", "build"}}),
              Lines{pathOf("work/libs/core/notch.toml") + ":4:22: '../../../b' is outside the workspace root " + pathOf("work")});
}

TEST_F(OutsideEntriesTest, TheWorkspaceFileOfSharedInputsIsSearchedFromTheirOwnProject) {
    addWorkspaceFile("work");
    const Project core = project("core", "core", "inputs = [\"../a\"]\n");
    const Project app = project("work/app", "app", "[targets.build]\ncommand = \"x\"\ninputs = [\"../a\", \"@core\"]\n");

    EXPECT_EQ(find({app, core}, {{"app", "build"}}),
              Lines{pathOf("core/notch.toml") + ":4:11: '../a" + std::string(kNoWorkspace) + pathOf("core") + " or its parents"});
}

TEST_F(OutsideEntriesTest, SharedInputsReachedInSeveralWaysCountOnce) {
    addWorkspaceFile("");
    // The Targets of app reach core directly, through app and through web.
    const Project core = project("core", "core", "inputs = [\"../../a\"]\n");
    const Project web = project("web", "web", "inputs = [\"@core\"]\n");
    const Project app = project("app", "app",
                                "inputs = [\"@core\", \"@web\", \"../../b\"]\n"
                                "[targets.build]\ncommand = \"x\"\ninputs = [\"@core\", \"@app\"]\n"
                                "[targets.test]\ncommand = \"x\"\ninputs = [\"@app\"]\ndepends_on = [\"build\"]\n");

    const std::string rest = "' is outside the workspace root " + pathOf("");
    EXPECT_EQ(find({app, core, web}, {{"app", "test"}}),
              (Lines{
                      pathOf("app/notch.toml") + ":4:28: '../../b" + rest,
                      pathOf("core/notch.toml") + ":4:11: '../../a" + rest,
              }));
}

TEST_F(OutsideEntriesTest, ProblemsOfSharedInputsComeInTheOrderInWhichTheRunReachesTheProjects) {
    addWorkspaceFile("");
    // app/first reaches web and then api. app/second reaches core, whose own Target comes
    // last in the Run order.
    const Project api = project("api", "api", "inputs = [\"../../api\"]\n");
    const Project core = project("core", "core",
                                 "inputs = [\"../../core\"]\n"
                                 "[targets.build]\ncommand = \"x\"\noutputs = [\"../../out\"]\n");
    const Project web = project("web", "web", "inputs = [\"../../web\", \"@api\"]\n");
    const Project app = project("app", "app",
                                "[targets.first]\ncommand = \"x\"\ninputs = [\"@web\", \"../../app\"]\n"
                                "[targets.second]\ncommand = \"x\"\ninputs = [\"@core\"]\n"
                                "[targets.dev]\nparallel = [\"first\", \"second\"]\n");

    const std::string rest = "' is outside the workspace root " + pathOf("");
    EXPECT_EQ(find({api, app, core, web}, {{"app", "dev"}, {"core", "build"}}),
              (Lines{
                      pathOf("app/notch.toml") + ":6:19: '../../app" + rest,
                      pathOf("web/notch.toml") + ":4:11: '../../web" + rest,
                      pathOf("api/notch.toml") + ":4:11: '../../api" + rest,
                      pathOf("core/notch.toml") + ":4:11: '../../core" + rest,
                      pathOf("core/notch.toml") + ":7:12: '../../out" + rest,
              }));
}

}  // namespace
}  // namespace notch
