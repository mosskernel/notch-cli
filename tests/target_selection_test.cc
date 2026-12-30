// Tests of selectTargets, selectFromAll, selectProjects and privateProjectProblem, on
// Projects built by hand.

#include "notch/target_selection.h"

#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "notch/project.h"
#include "notch/qualified_name.h"

namespace notch {
namespace {

using Names = std::vector<std::string_view>;
using Strings = std::vector<std::string>;
using Projects = std::vector<Project>;

// A Project called name whose Targets each have one Step.
Project projectWith(const std::string &name, const std::vector<std::string> &targets) {
    Project project;
    project.name = name;
    project.version = "1.0.0";
    for (const std::string &target_name : targets) {
        Target &target = project.targets[target_name];
        target.name = target_name;
        target.steps = {"echo " + target_name};
    }

    return project;
}

// Three Projects, not in name order. Only app has generate; net has no test.
Projects workspaceProjects() {
    return {
            projectWith("net", {"build"}),
            projectWith("app", {"build", "generate", "test"}),
            projectWith("core", {"build", "test"}),
    };
}

// A private Project called name, without Targets.
Project privateProject(const std::string &name) {
    Project project = projectWith(name, {});
    project.version = kPrivateVersion;

    return project;
}

// The selected Targets as "<project>/<target>".
Strings selected(const Selection &selection) {
    Strings names;
    for (const QualifiedName &target : selection.targets) {
        names.push_back(formatQualifiedName(target));
    }

    return names;
}

// The names of the selected Projects.
Strings selected(const ProjectSelection &selection) {
    Strings names;
    for (const Project *project : selection.projects) {
        names.push_back(project->name);
    }

    return names;
}

TEST(TargetSelectionTest, PlainNameSelectsTheCurrentProjectsTarget) {
    const Selection selection = selectTargets(Names{"build"}, "app", workspaceProjects());

    EXPECT_EQ(selected(selection), (Strings{"app/build"}));
    EXPECT_EQ(selection.problems, Strings{});
}

TEST(TargetSelectionTest, QualifiedNameSelectsAnotherProjectsTarget) {
    const Selection selection = selectTargets(Names{"core/test"}, "app", workspaceProjects());

    EXPECT_EQ(selected(selection), (Strings{"core/test"}));
    EXPECT_EQ(selection.problems, Strings{});
}

TEST(TargetSelectionTest, QualifiedNameMayNameTheCurrentProject) {
    const Selection selection = selectTargets(Names{"app/build"}, "app", workspaceProjects());

    EXPECT_EQ(selected(selection), (Strings{"app/build"}));
    EXPECT_EQ(selection.problems, Strings{});
}

TEST(TargetSelectionTest, QualifiedNamesNeedNoCurrentProject) {
    const Selection selection = selectTargets(Names{"core/test", "net/build"}, "", workspaceProjects());

    EXPECT_EQ(selected(selection), (Strings{"core/test", "net/build"}));
    EXPECT_EQ(selection.problems, Strings{});
}

TEST(TargetSelectionTest, PlainAndQualifiedNamesKeepTheGivenOrder) {
    const Selection selection = selectTargets(Names{"test", "core/build", "build"}, "app", workspaceProjects());

    EXPECT_EQ(selected(selection), (Strings{"app/test", "core/build", "app/build"}));
    EXPECT_EQ(selection.problems, Strings{});
}

TEST(TargetSelectionTest, ATargetNamedTwiceIsSelectedTwice) {
    const Selection selection = selectTargets(Names{"build", "app/build"}, "app", workspaceProjects());

    EXPECT_EQ(selected(selection), (Strings{"app/build", "app/build"}));
    EXPECT_EQ(selection.problems, Strings{});
}

TEST(TargetSelectionTest, PlainNameTheCurrentProjectLacksIsAnUnknownTarget) {
    const Selection selection = selectTargets(Names{"generate"}, "core", workspaceProjects());

    EXPECT_EQ(selected(selection), Strings{});
    EXPECT_EQ(selection.problems, (Strings{"unknown target 'generate'"}));
}

TEST(TargetSelectionTest, PlainNameWithoutACurrentProjectIsAnUnknownTarget) {
    const Selection selection = selectTargets(Names{"build"}, "", workspaceProjects());

    EXPECT_EQ(selected(selection), Strings{});
    EXPECT_EQ(selection.problems, (Strings{"unknown target 'build'"}));
}

TEST(TargetSelectionTest, QualifiedNameOfAMissingTargetIsAnUnknownTargetAsTyped) {
    const Selection selection = selectTargets(Names{"core/generate"}, "app", workspaceProjects());

    EXPECT_EQ(selected(selection), Strings{});
    EXPECT_EQ(selection.problems, (Strings{"unknown target 'core/generate'"}));
}

TEST(TargetSelectionTest, QualifiedNameOfAMissingProjectIsAnUnknownProject) {
    const Selection selection = selectTargets(Names{"nope/build"}, "app", workspaceProjects());

    EXPECT_EQ(selected(selection), Strings{});
    EXPECT_EQ(selection.problems, (Strings{"unknown project 'nope'"}));
}

TEST(TargetSelectionTest, MalformedQualifiedNamesAreUnknownTargetsAsTyped) {
    const Selection selection = selectTargets(Names{"core/", "/build", "/", "core/build/x", "core/Build", "Nope/build"}, "app", workspaceProjects());

    EXPECT_EQ(selected(selection), Strings{});
    EXPECT_EQ(selection.problems, (Strings{
                                          "unknown target 'core/'",
                                          "unknown target '/build'",
                                          "unknown target '/'",
                                          "unknown target 'core/build/x'",
                                          "unknown target 'core/Build'",
                                          "unknown target 'Nope/build'",
                                  }));
}

TEST(TargetSelectionTest, EveryProblemIsReportedOnceInTheGivenOrder) {
    const Selection selection = selectTargets(Names{"nope/a", "zip", "core/zip", "nope/b", "zip", "core/zip", "core/"}, "app", workspaceProjects());

    EXPECT_EQ(selection.problems, (Strings{
                                          "unknown project 'nope'",
                                          "unknown target 'zip'",
                                          "unknown target 'core/zip'",
                                          "unknown target 'core/'",
                                  }));
}

TEST(TargetSelectionTest, FoundTargetsAreKeptNextToProblems) {
    const Selection selection = selectTargets(Names{"build", "nope/build", "core/test"}, "app", workspaceProjects());

    EXPECT_EQ(selected(selection), (Strings{"app/build", "core/test"}));
    EXPECT_EQ(selection.problems, (Strings{"unknown project 'nope'"}));
}

TEST(TargetSelectionTest, WithoutProjectsEveryNameIsUnknown) {
    const Selection selection = selectTargets(Names{"build", "core/build"}, "", Projects{});

    EXPECT_EQ(selected(selection), Strings{});
    EXPECT_EQ(selection.problems, (Strings{"unknown target 'build'", "unknown project 'core'"}));
}

TEST(TargetSelectionFromAllTest, SelectsTheTargetInEveryProjectInTheirOrder) {
    const Selection selection = selectFromAll(Names{"build"}, workspaceProjects());

    EXPECT_EQ(selected(selection), (Strings{"net/build", "app/build", "core/build"}));
    EXPECT_EQ(selection.problems, Strings{});
}

TEST(TargetSelectionFromAllTest, ProjectsWithoutTheTargetAreSkippedSilently) {
    const Selection selection = selectFromAll(Names{"test"}, workspaceProjects());

    EXPECT_EQ(selected(selection), (Strings{"app/test", "core/test"}));
    EXPECT_EQ(selection.problems, Strings{});
}

TEST(TargetSelectionFromAllTest, GoesNameByNameThenProjectByProject) {
    const Selection selection = selectFromAll(Names{"test", "build"}, workspaceProjects());

    EXPECT_EQ(selected(selection), (Strings{"app/test", "core/test", "net/build", "app/build", "core/build"}));
    EXPECT_EQ(selection.problems, Strings{});
}

TEST(TargetSelectionFromAllTest, NamesNoProjectHasAreReportedOnceInTheGivenOrder) {
    const Selection selection = selectFromAll(Names{"zip", "generate", "nope", "zip"}, workspaceProjects());

    EXPECT_EQ(selected(selection), (Strings{"app/generate"}));
    EXPECT_EQ(selection.problems, (Strings{
                                          "no project in the workspace has target 'zip'",
                                          "no project in the workspace has target 'nope'",
                                  }));
}

TEST(TargetSelectionFromAllTest, WithoutProjectsNoNameIsFound) {
    const Selection selection = selectFromAll(Names{"build"}, Projects{});

    EXPECT_EQ(selected(selection), Strings{});
    EXPECT_EQ(selection.problems, (Strings{"no project in the workspace has target 'build'"}));
}

TEST(TargetSelectionProjectsTest, WithoutNamesSelectsEveryProjectInTheirOrder) {
    const Projects projects = workspaceProjects();

    const ProjectSelection selection = selectProjects(Names{}, projects);

    EXPECT_EQ(selected(selection), (Strings{"net", "app", "core"}));
    EXPECT_EQ(selection.problems, Strings{});
}

TEST(TargetSelectionProjectsTest, NamesSelectThoseProjectsInTheProjectsOrder) {
    const Projects projects = workspaceProjects();

    const ProjectSelection selection = selectProjects(Names{"core", "net"}, projects);

    EXPECT_EQ(selection.projects, (std::vector<const Project *>{&projects[0], &projects[2]}));
    EXPECT_EQ(selection.problems, Strings{});
}

TEST(TargetSelectionProjectsTest, ANameGivenTwiceCountsOnce) {
    const Projects projects = workspaceProjects();

    const ProjectSelection selection = selectProjects(Names{"core", "app", "core"}, projects);

    EXPECT_EQ(selected(selection), (Strings{"app", "core"}));
    EXPECT_EQ(selection.problems, Strings{});
}

TEST(TargetSelectionProjectsTest, UnknownNamesAreReportedOnceInTheGivenOrder) {
    const Projects projects = workspaceProjects();

    const ProjectSelection selection = selectProjects(Names{"zip", "core", "nope", "zip"}, projects);

    EXPECT_EQ(selected(selection), (Strings{"core"}));
    EXPECT_EQ(selection.problems, (Strings{"unknown project 'zip'", "unknown project 'nope'"}));
}

TEST(TargetSelectionProjectsTest, WithoutProjectsOnlyNamesAreProblems) {
    const Projects projects;

    const ProjectSelection all = selectProjects(Names{}, projects);
    const ProjectSelection named = selectProjects(Names{"core"}, projects);

    EXPECT_EQ(selected(all), Strings{});
    EXPECT_EQ(all.problems, Strings{});
    EXPECT_EQ(selected(named), Strings{});
    EXPECT_EQ(named.problems, (Strings{"unknown project 'core'"}));
}

TEST(TargetSelectionProjectsTest, PrivateProjectProblemNamesTheProject) {
    EXPECT_EQ(privateProjectProblem(privateProject("contracts")), "project 'contracts' is private and has no version");
}

TEST(TargetSelectionProjectsTest, WithoutNamesPrivateProjectsAreLeftOutSilently) {
    const Projects projects = {privateProject("contracts"), projectWith("api", {}), privateProject("e2e"), projectWith("web", {})};

    const ProjectSelection selection = selectProjects(Names{}, projects);

    EXPECT_EQ(selected(selection), (Strings{"api", "web"}));
    EXPECT_EQ(selection.problems, Strings{});
}

TEST(TargetSelectionProjectsTest, WithoutNamesOnlyPrivateProjectsSelectNothingWithoutAProblem) {
    const Projects projects = {privateProject("contracts"), privateProject("e2e")};

    const ProjectSelection selection = selectProjects(Names{}, projects);

    EXPECT_EQ(selected(selection), Strings{});
    EXPECT_EQ(selection.problems, Strings{});
}

TEST(TargetSelectionProjectsTest, ANamedPrivateProjectIsAProblemAndNotSelected) {
    const Projects projects = {privateProject("contracts"), projectWith("api", {})};

    const ProjectSelection selection = selectProjects(Names{"api", "contracts"}, projects);

    EXPECT_EQ(selected(selection), (Strings{"api"}));
    EXPECT_EQ(selection.problems, (Strings{"project 'contracts' is private and has no version"}));
}

TEST(TargetSelectionProjectsTest, PrivateProjectsThatAreNotNamedGiveNoProblem) {
    const Projects projects = {privateProject("contracts"), projectWith("api", {})};

    const ProjectSelection selection = selectProjects(Names{"api"}, projects);

    EXPECT_EQ(selected(selection), (Strings{"api"}));
    EXPECT_EQ(selection.problems, Strings{});
}

TEST(TargetSelectionProjectsTest, PrivateAndUnknownNamesAreReportedOnceInTheGivenOrder) {
    const Projects projects = {privateProject("contracts"), projectWith("api", {}), privateProject("e2e")};

    const ProjectSelection selection = selectProjects(Names{"e2e", "zip", "contracts", "e2e", "api", "nope", "zip"}, projects);

    EXPECT_EQ(selection.problems, (Strings{
                                          "project 'e2e' is private and has no version",
                                          "unknown project 'zip'",
                                          "project 'contracts' is private and has no version",
                                          "unknown project 'nope'",
                                  }));
}

}  // namespace
}  // namespace notch
