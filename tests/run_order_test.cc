#include <algorithm>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "notch/project.h"
#include "notch/qualified_name.h"
#include "notch/runner.h"

namespace notch {
namespace {

using Names = std::vector<std::string>;

// entry as it is in depends_on or parallel: "<target>" or "<project>/<target>".
TargetReference reference(const std::string &entry) {
    const std::optional<QualifiedName> qualified = parseQualifiedName(entry);
    return qualified ? TargetReference{qualified->project, qualified->target} : TargetReference{"", entry};
}

// A Project called project_name whose Targets each have one Step and the given
// Dependencies, written as in depends_on: "<target>" or "<project>/<target>".
Project projectCalled(const std::string &project_name, const std::map<std::string, Names> &dependencies) {
    Project project;
    project.name = project_name;
    project.version = "1.0.0";
    for (const auto &[name, depends_on] : dependencies) {
        Target &target = project.targets[name];
        target.name = name;
        target.steps = {"echo " + name};
        for (const std::string &entry : depends_on) {
            target.depends_on.push_back(reference(entry));
        }
    }

    return project;
}

// Turns the Target called name of project into a Parallel Target that lists
// entries, written as in parallel. It keeps its Dependencies.
Project withParallel(Project project, const std::string &name, const Names &entries) {
    Target &target = project.targets.at(name);
    target.steps.clear();
    for (const std::string &entry : entries) {
        target.parallel.push_back(reference(entry));
    }

    return project;
}

// The entries of inputs that texts, written as in the Project file, stand for.
std::vector<PathEntry> inputEntries(const Names &texts) {
    std::vector<PathEntry> entries;
    for (const std::string &text : texts) {
        entries.push_back(PathEntry{text});
    }

    return entries;
}

// Gives project the Shared Inputs in entries.
Project withSharedInputs(Project project, const Names &entries) {
    project.inputs = inputEntries(entries);
    return project;
}

// Gives the Target called name of project the inputs in entries.
Project withInputs(Project project, const std::string &name, const Names &entries) {
    project.targets.at(name).inputs = inputEntries(entries);
    return project;
}

// projectCalled, for tests with only one Project.
Project projectWith(const std::map<std::string, Names> &dependencies) {
    return projectCalled("demo", dependencies);
}

// The QualifiedNames that names, all qualified, stand for.
std::vector<QualifiedName> parsed(const Names &names) {
    std::vector<QualifiedName> result;
    for (const std::string &name : names) {
        result.push_back(parseQualifiedName(name).value());
    }

    return result;
}

// The name of stage's Target, as shown gives it, followed for a Parallel Target
// by what it runs: "dev [a, b]", or "dev []" when nothing is left to run.
template <typename Shown>
std::string describeStage(std::span<const Project> projects, const RunStage &stage, Shown shown) {
    const Target &target = projectNamed(projects, stage.target.project)->targets.at(stage.target.target);
    if (target.parallel.empty()) {
        EXPECT_TRUE(stage.listed.empty());
        return shown(stage.target);
    }

    std::string listed;
    for (const QualifiedName &name : stage.listed) {
        listed += (listed.empty() ? "" : ", ") + shown(name);
    }

    return shown(stage.target) + " [" + listed + "]";
}

// The Run order of targets across projects, each stage as describeStage gives
// it. Takes and returns qualified names.
Names runOrderAcross(const std::vector<Project> &projects, const Names &targets) {
    Names order;
    for (const RunStage &stage : notch::runOrder(projects, parsed(targets))) {
        order.push_back(describeStage(projects, stage, formatQualifiedName));
    }

    return order;
}

// What findOutsideDependency finds for targets, which are qualified names, as
// "<target> -> <dependency>" for an entry of depends_on, "<target> => <dependency>"
// for one of parallel, "<target> @<project>" for one that inputs lead to, or "none".
std::string outsideDependency(const std::vector<Project> &projects, const Names &targets) {
    const std::optional<OutsideDependency> outside = findOutsideDependency(projects, parsed(targets));
    if (!outside) return "none";

    if (outside->kind == EntryKind::kInputs) {
        EXPECT_EQ(outside->dependency.target, "");
        return formatQualifiedName(outside->target) + " @" + outside->dependency.project;
    }

    const std::string arrow = outside->kind == EntryKind::kParallel ? " => " : " -> ";
    return formatQualifiedName(outside->target) + arrow + formatQualifiedName(outside->dependency);
}

// The Run order of targets with project as the only Project, each stage as
// describeStage gives it, with plain names. Every Target in it must be in project.
Names runOrder(const Project &project, const Names &targets) {
    std::vector<QualifiedName> named;
    for (const std::string &target : targets) {
        named.push_back(QualifiedName{project.name, target});
    }

    const auto plain = [&project](const QualifiedName &name) {
        EXPECT_EQ(name.project, project.name);
        return name.target;
    };

    Names order;
    for (const RunStage &stage : notch::runOrder({&project, 1}, named)) {
        order.push_back(describeStage({&project, 1}, stage, plain));
    }

    return order;
}

// What the stage of stage_target waits for in the Run order of targets across
// projects. Takes and returns qualified names.
Names waitsForAcross(const std::vector<Project> &projects, const Names &targets, const std::string &stage_target) {
    for (const RunStage &stage : notch::runOrder(projects, parsed(targets))) {
        if (formatQualifiedName(stage.target) != stage_target) continue;

        Names names;
        for (const QualifiedName &name : stage.waits_for) {
            names.push_back(formatQualifiedName(name));
        }

        return names;
    }

    ADD_FAILURE() << "no stage for " << stage_target;
    return {};
}

// waitsForAcross with project as the only Project, with plain names.
Names waitsFor(const Project &project, const Names &targets, const std::string &stage_target) {
    std::vector<QualifiedName> named;
    for (const std::string &target : targets) {
        named.push_back(QualifiedName{project.name, target});
    }

    for (const RunStage &stage : notch::runOrder({&project, 1}, named)) {
        if (stage.target.target != stage_target) continue;

        Names names;
        for (const QualifiedName &name : stage.waits_for) {
            EXPECT_EQ(name.project, project.name);
            names.push_back(name.target);
        }

        return names;
    }

    ADD_FAILURE() << "no stage for " << stage_target;
    return {};
}

TEST(RunOrderTest, ATargetWithNoDependenciesRunsAlone) {
    const Project project = projectWith({{"a", {}}, {"b", {}}});

    EXPECT_EQ(runOrder(project, Names{"a"}), (Names{"a"}));
}

TEST(RunOrderTest, DependenciesRunFirstInDependsOnOrder) {
    const Project project = projectWith({{"a", {}}, {"b", {}}, {"c", {"a", "b"}}});

    EXPECT_EQ(runOrder(project, Names{"c"}), (Names{"a", "b", "c"}));
}

TEST(RunOrderTest, DependsOnOrderWinsOverAlphabeticalOrder) {
    const Project project = projectWith({{"a", {}}, {"b", {}}, {"c", {"b", "a"}}});

    EXPECT_EQ(runOrder(project, Names{"c"}), (Names{"b", "a", "c"}));
}

TEST(RunOrderTest, DependenciesAreWalkedDepthFirst) {
    const Project project = projectWith({{"a", {}}, {"b", {"a"}}, {"c", {}}, {"d", {"b", "c"}}});

    EXPECT_EQ(runOrder(project, Names{"d"}), (Names{"a", "b", "c", "d"}));
}

TEST(RunOrderTest, ASharedDependencyInADiamondRunsOnce) {
    const Project project = projectWith({{"a", {}}, {"b", {"a"}}, {"c", {"a"}}, {"d", {"b", "c"}}});

    EXPECT_EQ(runOrder(project, Names{"d"}), (Names{"a", "b", "c", "d"}));
}

TEST(RunOrderTest, NamedTargetsRunInCommandLineOrder) {
    const Project project = projectWith({{"x", {}}, {"y", {}}});

    EXPECT_EQ(runOrder(project, Names{"x", "y"}), (Names{"x", "y"}));
    EXPECT_EQ(runOrder(project, Names{"y", "x"}), (Names{"y", "x"}));
}

TEST(RunOrderTest, ATargetNamedTwiceRunsOnce) {
    const Project project = projectWith({{"a", {}}});

    EXPECT_EQ(runOrder(project, Names{"a", "a"}), (Names{"a"}));
}

TEST(RunOrderTest, ANamedTargetAlreadyRunAsADependencyRunsOnce) {
    const Project project = projectWith({{"a", {}}, {"b", {"a"}}});

    EXPECT_EQ(runOrder(project, Names{"b", "a"}), (Names{"a", "b"}));
}

TEST(RunOrderTest, ALaterNamedTargetSharingADependencyDoesNotRepeatIt) {
    const Project project = projectWith({{"a", {}}, {"b", {"a"}}, {"c", {"a"}}});

    EXPECT_EQ(runOrder(project, Names{"b", "c"}), (Names{"a", "b", "c"}));
}

TEST(RunOrderTest, NoNamedTargetsGiveAnEmptyOrder) {
    const Project project = projectWith({{"a", {}}});

    EXPECT_EQ(runOrder(project, Names{}), (Names{}));
}

TEST(RunOrderTest, ADependencyInAnotherProjectRunsFirst) {
    const std::vector<Project> projects = {
            projectCalled("app", {{"generate", {}}, {"build", {"generate", "core/build"}}}),
            projectCalled("core", {{"build", {}}}),
    };

    EXPECT_EQ(runOrderAcross(projects, {"app/build"}), (Names{"app/generate", "core/build", "app/build"}));
}

TEST(RunOrderTest, APlainDependencyIsInTheProjectOfTheTargetThatHasIt) {
    const std::vector<Project> projects = {
            projectCalled("app", {{"generate", {}}, {"build", {"core/build"}}}),
            projectCalled("core", {{"generate", {}}, {"build", {"generate"}}}),
    };

    EXPECT_EQ(runOrderAcross(projects, {"app/build"}), (Names{"core/generate", "core/build", "app/build"}));
}

TEST(RunOrderTest, ADependencyMayLeadBackToAnotherTargetOfTheFirstProject) {
    const std::vector<Project> projects = {
            projectCalled("app", {{"generate", {}}, {"build", {"core/build"}}}),
            projectCalled("core", {{"build", {"app/generate"}}}),
    };

    EXPECT_EQ(runOrderAcross(projects, {"app/build"}), (Names{"app/generate", "core/build", "app/build"}));
}

TEST(RunOrderTest, ATargetThatTwoProjectsDependOnRunsOnce) {
    const std::vector<Project> projects = {
            projectCalled("app", {{"build", {"core/build"}}}),
            projectCalled("core", {{"build", {}}}),
            projectCalled("net", {{"build", {"core/build"}}}),
    };

    EXPECT_EQ(runOrderAcross(projects, {"app/build", "net/build"}), (Names{"core/build", "app/build", "net/build"}));
}

TEST(RunOrderTest, TargetsWithTheSameNameInTwoProjectsBothRunInTheOrderGiven) {
    const std::vector<Project> projects = {
            projectCalled("app", {{"test", {}}}),
            projectCalled("core", {{"test", {}}}),
    };

    EXPECT_EQ(runOrderAcross(projects, {"app/test", "core/test"}), (Names{"app/test", "core/test"}));
    EXPECT_EQ(runOrderAcross(projects, {"core/test", "app/test"}), (Names{"core/test", "app/test"}));
}

TEST(RunOrderTest, AParallelTargetIsOneStageWithItsTargetsInListOrder) {
    const Project project = withParallel(projectWith({{"a", {}}, {"b", {}}, {"dev", {}}}), "dev", {"b", "a"});

    EXPECT_EQ(runOrder(project, Names{"dev"}), (Names{"dev [b, a]"}));
}

TEST(RunOrderTest, AParallelTargetMayListOneTarget) {
    const Project project = withParallel(projectWith({{"a", {}}, {"dev", {}}}), "dev", {"a"});

    EXPECT_EQ(runOrder(project, Names{"dev"}), (Names{"dev [a]"}));
}

TEST(RunOrderTest, DependenciesOfAParallelTargetRunBeforeThoseOfItsList) {
    const Project project = withParallel(projectWith({{"generate", {}},
                                                      {"build", {"generate"}},
                                                      {"install", {}},
                                                      {"setup", {}},
                                                      {"backend", {"build"}},
                                                      {"frontend", {"install"}},
                                                      {"dev", {"setup"}}}),
                                         "dev", {"frontend", "backend"});

    EXPECT_EQ(runOrder(project, Names{"dev"}), (Names{"setup", "install", "generate", "build", "dev [frontend, backend]"}));
}

TEST(RunOrderTest, ADependencySharedByListedTargetsRunsOnce) {
    const Project project = withParallel(projectWith({{"build", {}}, {"a", {"build"}}, {"b", {"build"}}, {"dev", {"build"}}}), "dev", {"a", "b"});

    EXPECT_EQ(runOrder(project, Names{"dev"}), (Names{"build", "dev [a, b]"}));
}

TEST(RunOrderTest, AListedTargetThatAlreadyRanIsNotInTheList) {
    const Project project = withParallel(projectWith({{"build", {}}, {"a", {"build"}}, {"b", {}}, {"dev", {}}}), "dev", {"a", "b"});

    EXPECT_EQ(runOrder(project, Names{"a", "dev"}), (Names{"build", "a", "dev [b]"}));
}

TEST(RunOrderTest, ATargetNamedAfterTheParallelTargetThatListsItRunsOnce) {
    const Project project = withParallel(projectWith({{"a", {}}, {"b", {}}, {"dev", {}}}), "dev", {"a", "b"});

    EXPECT_EQ(runOrder(project, Names{"dev", "a"}), (Names{"dev [a, b]"}));
}

TEST(RunOrderTest, ATargetInTwoListsIsOnlyInTheFirst) {
    const Project first = withParallel(projectWith({{"a", {}}, {"b", {}}, {"c", {}}, {"one", {}}, {"two", {}}}), "one", {"a", "b"});
    const Project project = withParallel(first, "two", {"b", "c"});

    EXPECT_EQ(runOrder(project, Names{"one", "two"}), (Names{"one [a, b]", "two [c]"}));
}

TEST(RunOrderTest, AParallelTargetWhoseWholeListAlreadyRanHasNothingLeft) {
    const Project project = withParallel(projectWith({{"setup", {}}, {"a", {}}, {"b", {}}, {"dev", {"setup"}}}), "dev", {"a", "b"});

    EXPECT_EQ(runOrder(project, Names{"b", "a", "dev"}), (Names{"b", "a", "setup", "dev []"}));
}

TEST(RunOrderTest, ATargetThatDependsOnAParallelTargetRunsAfterIt) {
    const Project project = withParallel(projectWith({{"lint", {}}, {"test", {}}, {"check", {}}, {"release", {"check"}}}), "check", {"lint", "test"});

    EXPECT_EQ(runOrder(project, Names{"release"}), (Names{"check [lint, test]", "release"}));
}

TEST(RunOrderTest, AListedTargetMayDependOnAnotherParallelTarget) {
    const Project first = withParallel(projectWith({{"a", {"check"}}, {"b", {}}, {"lint", {}}, {"test", {}}, {"check", {}}, {"dev", {}}}), "check", {"lint", "test"});
    const Project project = withParallel(first, "dev", {"b", "a"});

    EXPECT_EQ(runOrder(project, Names{"dev"}), (Names{"check [lint, test]", "dev [b, a]"}));
}

TEST(RunOrderTest, AParallelTargetMayListTheSameNameInTwoProjects) {
    const std::vector<Project> projects = {
            withParallel(projectCalled("all", {{"dev", {}}}), "dev", {"api/dev", "web/dev"}),
            projectCalled("api", {{"build", {}}, {"dev", {"build"}}}),
            projectCalled("web", {{"build", {}}, {"dev", {"build"}}}),
    };

    EXPECT_EQ(runOrderAcross(projects, {"all/dev"}), (Names{"api/build", "web/build", "all/dev [api/dev, web/dev]"}));
    EXPECT_EQ(runOrderAcross(projects, {"web/dev", "all/dev"}), (Names{"web/build", "web/dev", "api/build", "all/dev [api/dev]"}));
}

TEST(RunOrderTest, APlainEntryOfAListIsInTheProjectOfTheParallelTarget) {
    const std::vector<Project> projects = {
            projectCalled("app", {{"serve", {}}, {"start", {"web/dev"}}}),
            withParallel(projectCalled("web", {{"serve", {}}, {"dev", {}}}), "dev", {"serve"}),
    };

    EXPECT_EQ(runOrderAcross(projects, {"app/start"}), (Names{"web/dev [web/serve]", "app/start"}));
}

TEST(RunOrderTest, AProjectThatInputsNameAddsNothingAndMayBeMissing) {
    const Project project = withInputs(projectWith({{"generate", {}}, {"build", {"generate"}}}), "build", {"@core", "src"});

    EXPECT_EQ(runOrder(project, {"build"}), (Names{"generate", "build"}));
    EXPECT_EQ(waitsFor(project, {"build"}, "build"), (Names{"generate"}));
}

TEST(RunOrderTest, NoTargetOfAProjectThatInputsNameRuns) {
    const std::vector<Project> projects = {
            withInputs(projectCalled("app", {{"build", {}}}), "build", {"@core"}),
            withSharedInputs(projectCalled("core", {{"build", {}}}), {"src"}),
    };

    EXPECT_EQ(runOrderAcross(projects, {"app/build"}), (Names{"app/build"}));
}

TEST(WaitsForTest, ATargetWithoutDependenciesWaitsForNothing) {
    const Project project = projectWith({{"a", {}}, {"b", {}}});

    EXPECT_EQ(waitsFor(project, {"a", "b"}, "b"), (Names{}));
}

TEST(WaitsForTest, ATargetWaitsForItsDependenciesInDependsOnOrder) {
    const Project project = projectWith({{"a", {}}, {"b", {}}, {"c", {"b", "a"}}});

    EXPECT_EQ(waitsFor(project, {"c"}, "c"), (Names{"b", "a"}));
}

TEST(WaitsForTest, InADiamondEachTargetWaitsOnlyForItsOwnDependencies) {
    const Project project = projectWith({{"a", {}}, {"b", {"a"}}, {"c", {"a"}}, {"d", {"b", "c"}}});

    EXPECT_EQ(waitsFor(project, {"d"}, "a"), (Names{}));
    EXPECT_EQ(waitsFor(project, {"d"}, "b"), (Names{"a"}));
    EXPECT_EQ(waitsFor(project, {"d"}, "c"), (Names{"a"}));
    EXPECT_EQ(waitsFor(project, {"d"}, "d"), (Names{"b", "c"}));
}

TEST(WaitsForTest, ADependencyThatRanAsANamedTargetIsStillWaitedFor) {
    const Project project = projectWith({{"a", {}}, {"b", {"a"}}});

    EXPECT_EQ(waitsFor(project, {"a", "b"}, "b"), (Names{"a"}));
}

TEST(WaitsForTest, ADependencyOnAParallelTargetStandsForItsDependenciesAndThenItsList) {
    const Project project = withParallel(projectWith({{"setup", {}}, {"lint", {}}, {"test", {}}, {"check", {"setup"}}, {"release", {"check"}}}), "check", {"test", "lint"});

    EXPECT_EQ(waitsFor(project, {"release"}, "release"), (Names{"setup", "test", "lint"}));
}

TEST(WaitsForTest, ADependencyOnAParallelTargetIncludesListedTargetsThatRanElsewhere) {
    const Project project = withParallel(projectWith({{"lint", {}}, {"test", {}}, {"check", {}}, {"release", {"check"}}}), "check", {"lint", "test"});

    EXPECT_EQ(waitsFor(project, {"test", "release"}, "release"), (Names{"lint", "test"}));
    EXPECT_EQ(waitsFor(project, {"test", "lint", "release"}, "release"), (Names{"lint", "test"}));
}

TEST(WaitsForTest, ADependencyOnAParallelTargetThatDependsOnAnotherOneStandsForBoth) {
    const Project first = withParallel(projectWith({{"lint", {}}, {"test", {}}, {"docs", {}}, {"check", {}}, {"all", {"check"}}, {"release", {"all"}}}), "check", {"lint", "test"});
    const Project project = withParallel(first, "all", {"docs"});

    EXPECT_EQ(waitsFor(project, {"release"}, "all"), (Names{"lint", "test"}));
    EXPECT_EQ(waitsFor(project, {"release"}, "release"), (Names{"lint", "test", "docs"}));
}

TEST(WaitsForTest, AParallelTargetWaitsForItsDependenciesAndThenThoseOfItsList) {
    const Project project = withParallel(projectWith({{"build", {}}, {"install", {}}, {"setup", {}}, {"backend", {"build"}}, {"frontend", {"install"}}, {"dev", {"setup"}}}),
                                         "dev", {"frontend", "backend"});

    EXPECT_EQ(waitsFor(project, {"dev"}, "dev"), (Names{"setup", "install", "build"}));
}

TEST(WaitsForTest, AParallelTargetWaitsForTheListOfAParallelTargetThatAListedOneDependsOn) {
    const Project first = withParallel(projectWith({{"a", {"check"}}, {"b", {}}, {"lint", {}}, {"test", {}}, {"check", {}}, {"dev", {}}}), "check", {"lint", "test"});
    const Project project = withParallel(first, "dev", {"b", "a"});

    EXPECT_EQ(waitsFor(project, {"dev"}, "dev"), (Names{"lint", "test"}));
}

TEST(WaitsForTest, AParallelTargetDoesNotWaitForListedTargetsWithAnotherPlaceNorForTheirDependencies) {
    const Project project = withParallel(projectWith({{"build", {}}, {"install", {}}, {"a", {"build"}}, {"b", {"install"}}, {"dev", {}}}), "dev", {"a", "b"});

    EXPECT_EQ(waitsFor(project, {"a", "dev"}, "dev"), (Names{"install"}));
}

TEST(WaitsForTest, AParallelTargetWithNothingLeftToRunWaitsForItsOwnDependencies) {
    const Project project = withParallel(projectWith({{"build", {}}, {"setup", {}}, {"a", {"build"}}, {"dev", {"setup"}}}), "dev", {"a"});

    EXPECT_EQ(waitsFor(project, {"a", "dev"}, "dev"), (Names{"setup"}));
}

TEST(WaitsForTest, ATargetReachedInSeveralWaysIsThereOnce) {
    const Project first = withParallel(projectWith({{"lint", {}}, {"test", {}}, {"one", {"lint"}}, {"two", {}}, {"dev", {"test", "one", "two"}}, {"a", {"lint", "one"}}}), "one", {"test"});
    const Project second = withParallel(first, "two", {"test", "lint"});
    const Project project = withParallel(second, "dev", {"a"});

    EXPECT_EQ(waitsFor(project, {"dev"}, "dev"), (Names{"test", "lint"}));
}

// Two ways lead from each level to the one below, so following all of them would
// never end.
TEST(WaitsForTest, ALongChainOfParallelTargetsIsFollowedOnce) {
    constexpr int kLevels = 60;
    std::map<std::string, Names> dependencies = {{"leaf", {}}, {"left0", {}}, {"right0", {}}};
    for (int level = 1; level <= kLevels; ++level) {
        const std::string below = std::to_string(level - 1);
        dependencies["left" + std::to_string(level)] = {"left" + below, "right" + below};
        dependencies["right" + std::to_string(level)] = {"left" + below, "right" + below};
    }
    dependencies["end"] = {"left" + std::to_string(kLevels)};
    Project project = projectWith(dependencies);
    for (int level = 0; level <= kLevels; ++level) {
        project = withParallel(project, "left" + std::to_string(level), {"leaf"});
        project = withParallel(project, "right" + std::to_string(level), {"leaf"});
    }

    EXPECT_EQ(waitsFor(project, {"end"}, "end"), (Names{"leaf"}));
}

TEST(WaitsForTest, EntriesAreInTheProjectOfTheTargetThatHasThem) {
    const std::vector<Project> projects = {
            projectCalled("app", {{"generate", {}}, {"build", {"generate", "core/build", "core/check"}}}),
            withParallel(projectCalled("core", {{"generate", {}}, {"build", {}}, {"lint", {}}, {"check", {"generate"}}}), "check", {"lint", "web/lint"}),
            projectCalled("web", {{"lint", {}}}),
    };

    EXPECT_EQ(waitsForAcross(projects, {"app/build"}, "app/build"),
              (Names{"app/generate", "core/build", "core/generate", "core/lint", "web/lint"}));
}

TEST(WaitsForTest, AParallelTargetWaitsForTheDependenciesOfListedTargetsInOtherProjects) {
    const std::vector<Project> projects = {
            withParallel(projectCalled("all", {{"build", {}}, {"dev", {"build"}}}), "dev", {"api/dev", "web/dev"}),
            projectCalled("api", {{"build", {}}, {"dev", {"build"}}}),
            projectCalled("web", {{"build", {}}, {"dev", {"build", "api/build"}}}),
    };

    EXPECT_EQ(waitsForAcross(projects, {"all/dev"}, "all/dev"), (Names{"all/build", "api/build", "web/build"}));
}

// What ownDependencies gives for target across projects. Takes and returns qualified names.
Names ownDependenciesAcross(const std::vector<Project> &projects, const std::string &target) {
    Names names;
    for (const QualifiedName &name : ownDependencies(projects, parseQualifiedName(target).value())) {
        names.push_back(formatQualifiedName(name));
    }

    return names;
}

TEST(OwnDependenciesTest, ATargetWithoutDependenciesHasNone) {
    EXPECT_EQ(ownDependenciesAcross({projectWith({{"build", {}}})}, "demo/build"), Names{});
}

TEST(OwnDependenciesTest, OnlyDirectDependenciesAreGivenInDependsOnOrder) {
    const Project project = projectWith({{"install", {}}, {"lint", {}}, {"build", {"install"}}, {"test", {"lint", "build"}}});

    EXPECT_EQ(ownDependenciesAcross({project}, "demo/test"), (Names{"demo/lint", "demo/build"}));
}

TEST(OwnDependenciesTest, AParallelTargetStandsForItsDependenciesAndThenItsList) {
    const Project project = withParallel(projectWith({{"setup", {}}, {"lint", {}}, {"test", {}}, {"check", {"setup"}}, {"release", {"check"}}}), "check", {"test", "lint"});

    EXPECT_EQ(ownDependenciesAcross({project}, "demo/release"), (Names{"demo/setup", "demo/test", "demo/lint"}));
}

TEST(OwnDependenciesTest, ATargetReachedInSeveralWaysIsThereOnce) {
    const Project project = withParallel(projectWith({{"lint", {}}, {"test", {}}, {"check", {"lint"}}, {"release", {"lint", "check", "test"}}}), "check", {"test"});

    EXPECT_EQ(ownDependenciesAcross({project}, "demo/release"), (Names{"demo/lint", "demo/test"}));
}

TEST(OwnDependenciesTest, AListedTargetHasOnlyItsOwn) {
    const Project project = withParallel(projectWith({{"setup", {}}, {"build", {}}, {"install", {}}, {"backend", {"build"}}, {"frontend", {"install"}}, {"dev", {"setup"}}}),
                                         "dev", {"backend", "frontend"});

    EXPECT_EQ(ownDependenciesAcross({project}, "demo/backend"), Names{"demo/build"});
    EXPECT_EQ(ownDependenciesAcross({project}, "demo/frontend"), Names{"demo/install"});
}

TEST(OwnDependenciesTest, AParallelTargetItselfDoesNotHaveItsList) {
    const Project project = withParallel(projectWith({{"setup", {}}, {"build", {}}, {"backend", {"build"}}, {"dev", {"setup"}}}), "dev", {"backend"});

    EXPECT_EQ(ownDependenciesAcross({project}, "demo/dev"), Names{"demo/setup"});
}

TEST(OwnDependenciesTest, EntriesAreInTheProjectOfTheTargetThatHasThem) {
    const Project core = withParallel(projectCalled("core", {{"build", {}}, {"lint", {}}, {"all", {}}}), "all", {"build", "lint"});
    const Project app = projectCalled("app", {{"build", {}}, {"test", {"build", "core/all"}}});

    EXPECT_EQ(ownDependenciesAcross({app, core}, "app/test"), (Names{"app/build", "core/build", "core/lint"}));
}

TEST(OutsideDependencyTest, NoneWhenEveryDependencyIsInTheProject) {
    const Project app = projectCalled("app", {{"generate", {}}, {"build", {"generate"}}});

    EXPECT_EQ(outsideDependency({app}, {"app/build"}), "none");
}

TEST(OutsideDependencyTest, NoneWhenEveryProjectReachedIsKnown) {
    const std::vector<Project> projects = {
            projectCalled("app", {{"build", {"core/build"}}}),
            projectCalled("core", {{"generate", {}}, {"build", {"generate"}}}),
    };

    EXPECT_EQ(outsideDependency(projects, {"app/build"}), "none");
}

TEST(OutsideDependencyTest, NoneWithoutNamedTargets) {
    const Project app = projectCalled("app", {{"build", {"core/build"}}});

    EXPECT_EQ(outsideDependency({app}, {}), "none");
}

TEST(OutsideDependencyTest, NoneWhenOnlyATargetThatIsNotReachedHasOne) {
    const Project app = projectCalled("app", {{"build", {"core/build"}}, {"lint", {}}});

    EXPECT_EQ(outsideDependency({app}, {"app/lint"}), "none");
}

TEST(OutsideDependencyTest, FindsOneOfTheNamedTarget) {
    const Project app = projectCalled("app", {{"build", {"core/build"}}});

    EXPECT_EQ(outsideDependency({app}, {"app/build"}), "app/build -> core/build");
}

TEST(OutsideDependencyTest, FindsOneOfALaterNamedTarget) {
    const Project app = projectCalled("app", {{"build", {"core/build"}}, {"lint", {}}});

    EXPECT_EQ(outsideDependency({app}, {"app/lint", "app/build"}), "app/build -> core/build");
}

TEST(OutsideDependencyTest, FindsOneReachedThroughAnotherTarget) {
    const Project app = projectCalled("app", {{"build", {"core/build"}}, {"test", {"build"}}, {"check", {"test"}}});

    EXPECT_EQ(outsideDependency({app}, {"app/check"}), "app/build -> core/build");
}

TEST(OutsideDependencyTest, FindsOneReachedThroughAnotherProject) {
    const std::vector<Project> projects = {
            projectCalled("app", {{"build", {"core/build"}}}),
            projectCalled("core", {{"build", {"net/build"}}}),
    };

    EXPECT_EQ(outsideDependency(projects, {"app/build"}), "core/build -> net/build");
}

TEST(OutsideDependencyTest, OfSeveralTheFirstOneReachedIsFound) {
    const Project app = projectCalled("app", {{"generate", {"net/generate"}},
                                              {"build", {"generate", "core/build"}},
                                              {"test", {"core/test", "build"}}});

    EXPECT_EQ(outsideDependency({app}, {"app/build"}), "app/generate -> net/generate");
    EXPECT_EQ(outsideDependency({app}, {"app/test"}), "app/test -> core/test");
}

TEST(OutsideDependencyTest, NoneWhenEveryListedTargetIsKnown) {
    const std::vector<Project> projects = {
            withParallel(projectCalled("app", {{"serve", {}}, {"dev", {}}}), "dev", {"serve", "api/dev"}),
            projectCalled("api", {{"build", {}}, {"dev", {"build"}}}),
    };

    EXPECT_EQ(outsideDependency(projects, {"app/dev"}), "none");
}

TEST(OutsideDependencyTest, FindsAListedOne) {
    const Project app = withParallel(projectCalled("app", {{"serve", {}}, {"dev", {}}}), "dev", {"serve", "api/dev"});

    EXPECT_EQ(outsideDependency({app}, {"app/dev"}), "app/dev => api/dev");
    EXPECT_EQ(outsideDependency({app}, {"app/serve"}), "none");
}

TEST(OutsideDependencyTest, FindsAListedOneReachedThroughADependency) {
    const Project app = withParallel(projectCalled("app", {{"dev", {}}, {"demo", {"dev"}}}), "dev", {"api/dev"});

    EXPECT_EQ(outsideDependency({app}, {"app/demo"}), "app/dev => api/dev");
}

TEST(OutsideDependencyTest, FindsADependencyOfAListedTarget) {
    const Project app = withParallel(projectCalled("app", {{"serve", {"core/build"}}, {"dev", {}}}), "dev", {"serve"});

    EXPECT_EQ(outsideDependency({app}, {"app/dev"}), "app/serve -> core/build");
}

TEST(OutsideDependencyTest, DependsOnComesBeforeParallel) {
    const Project app = withParallel(projectCalled("app", {{"dev", {"core/build"}}}), "dev", {"api/dev"});

    EXPECT_EQ(outsideDependency({app}, {"app/dev"}), "app/dev -> core/build");
}

TEST(OutsideDependencyTest, EachListedTargetIsFollowedBeforeTheNextEntry) {
    const Project project = projectCalled("app", {{"serve", {"core/build"}}, {"dev", {}}});

    EXPECT_EQ(outsideDependency({withParallel(project, "dev", {"serve", "api/dev"})}, {"app/dev"}), "app/serve -> core/build");
    EXPECT_EQ(outsideDependency({withParallel(project, "dev", {"api/dev", "serve"})}, {"app/dev"}), "app/dev => api/dev");
}

TEST(OutsideDependencyTest, NoneWhenInputsReachOnlyPathsAndKnownProjects) {
    const Project app = withSharedInputs(projectCalled("app", {{"build", {}}}), {"src"});
    const Project core = withSharedInputs(projectCalled("core", {}), {"src"});

    EXPECT_EQ(outsideDependency({withInputs(app, "build", {"src", "./@core", "!./@core"})}, {"app/build"}), "none");
    EXPECT_EQ(outsideDependency({withInputs(app, "build", {"@app"})}, {"app/build"}), "none");
    EXPECT_EQ(outsideDependency({withInputs(app, "build", {"@app", "@core"}), core}, {"app/build"}), "none");
}

TEST(OutsideDependencyTest, FindsAProjectThatInputsName) {
    const Project app = withInputs(projectCalled("app", {{"build", {}}}), "build", {"src", "@core", "@net"});

    EXPECT_EQ(outsideDependency({app}, {"app/build"}), "app/build @core");
}

TEST(OutsideDependencyTest, FindsAProjectThatInputsReachThroughSharedInputs) {
    const Project app = withSharedInputs(withInputs(projectCalled("app", {{"build", {}}}), "build", {"@app"}), {"src", "@core"});
    const Project core = withSharedInputs(projectCalled("core", {}), {"@net"});

    EXPECT_EQ(outsideDependency({app}, {"app/build"}), "app/build @core");
    EXPECT_EQ(outsideDependency({app, core}, {"app/build"}), "app/build @net");
}

TEST(OutsideDependencyTest, NoneWhenOnlyInputsThatAreNotReachedNameAProject) {
    const Project project = projectCalled("app", {{"build", {}}, {"lint", {}}, {"serve", {}}});
    const Project app = withSharedInputs(withInputs(withInputs(project, "build", {"@app"}), "lint", {"src"}), {"@core"});

    EXPECT_EQ(outsideDependency({app}, {"app/lint", "app/serve"}), "none");
}

TEST(OutsideDependencyTest, TheTargetsOfAProjectThatInputsReachDoNotCount) {
    const Project app = withInputs(projectCalled("app", {{"build", {}}}), "build", {"@core"});
    const Project core = withInputs(projectCalled("core", {{"build", {"net/build"}}}), "build", {"@net"});

    EXPECT_EQ(outsideDependency({app, withSharedInputs(core, {"src"})}, {"app/build"}), "none");
}

TEST(OutsideDependencyTest, FindsAProjectThatTheInputsOfADependencyName) {
    const Project app = withInputs(projectCalled("app", {{"build", {}}, {"test", {"build"}}}), "build", {"@core"});

    EXPECT_EQ(outsideDependency({app}, {"app/test"}), "app/build @core");
}

TEST(OutsideDependencyTest, FindsAProjectThatTheInputsOfAListedTargetName) {
    const Project app = withInputs(projectCalled("app", {{"serve", {}}, {"dev", {}}}), "serve", {"@core"});

    EXPECT_EQ(outsideDependency({withParallel(app, "dev", {"serve", "api/dev"})}, {"app/dev"}), "app/serve @core");
    EXPECT_EQ(outsideDependency({withParallel(app, "dev", {"api/dev", "serve"})}, {"app/dev"}), "app/dev => api/dev");
}

TEST(OutsideDependencyTest, DependsOnAndWhatItLeadsToComeBeforeInputs) {
    const Project direct = withInputs(projectCalled("app", {{"build", {"core/build"}}}), "build", {"@net"});
    const Project project = projectCalled("app", {{"generate", {"core/build"}}, {"build", {"generate"}}});

    EXPECT_EQ(outsideDependency({direct}, {"app/build"}), "app/build -> core/build");
    EXPECT_EQ(outsideDependency({withInputs(project, "build", {"@net"})}, {"app/build"}), "app/generate -> core/build");
}

TEST(OutsideDependencyTest, InputsComeBeforeTheNextEntryThatLeadsElsewhere) {
    const Project app = withInputs(projectCalled("app", {{"generate", {}}, {"build", {"generate", "core/build"}}}), "generate", {"@net"});

    EXPECT_EQ(outsideDependency({app}, {"app/build"}), "app/generate @net");
}

// Gives the Target called name of project a ready check, which makes it a Service. It
// keeps its Steps and its Dependencies.
Project withService(Project project, const std::string &name) {
    project.targets.at(name).ready = "test -f " + name;
    return project;
}

// A Parallel Target dev that lists entries, of which server depends on the Service bundler.
Project bundlerAndServer(const Names &entries) {
    const Project project = projectWith({{"bundler", {}}, {"server", {"bundler"}}, {"lint", {}}, {"dev", {}}});

    return withParallel(withService(project, "bundler"), "dev", entries);
}

TEST(RunOrderServicesTest, AListedServiceThatAnotherEntryDependsOnGetsItsOwnStageFirst) {
    EXPECT_EQ(runOrder(bundlerAndServer({"bundler", "server"}), Names{"dev"}), (Names{"bundler", "dev [server]"}));
    EXPECT_EQ(runOrder(bundlerAndServer({"server", "bundler"}), Names{"dev"}), (Names{"bundler", "dev [server]"}));
}

TEST(RunOrderServicesTest, TheRestOfTheListWaitsForTheServiceAndStaysInListOrder) {
    const Project project = bundlerAndServer({"lint", "bundler", "server"});

    EXPECT_EQ(runOrder(project, Names{"dev"}), (Names{"bundler", "dev [lint, server]"}));
    EXPECT_EQ(waitsFor(project, {"dev"}, "dev"), (Names{"bundler"}));
}

TEST(RunOrderServicesTest, AChainOfListedServicesGetsAStageEach) {
    const Project chain = withService(withService(projectWith({{"db", {}}, {"api", {"db"}}, {"web", {"api"}}, {"dev", {}}}), "db"), "api");

    EXPECT_EQ(runOrder(withParallel(chain, "dev", {"db", "api", "web"}), Names{"dev"}), (Names{"db", "api", "dev [web]"}));
    EXPECT_EQ(runOrder(withParallel(chain, "dev", {"web", "api", "db"}), Names{"dev"}), (Names{"db", "api", "dev [web]"}));
}

TEST(RunOrderServicesTest, AListedServiceReachedThroughAParallelTargetIsInThatOnesStage) {
    const Project project = withService(projectWith({{"bundler", {}}, {"mail", {}}, {"server", {"backing"}}, {"backing", {}}, {"dev", {}}}), "bundler");
    const Project backing = withParallel(project, "backing", {"bundler", "mail"});

    EXPECT_EQ(runOrder(withParallel(backing, "dev", {"bundler", "server"}), Names{"dev"}), (Names{"backing [bundler, mail]", "dev [server]"}));
    EXPECT_EQ(runOrder(withParallel(backing, "dev", {"server", "bundler"}), Names{"dev"}), (Names{"backing [bundler, mail]", "dev [server]"}));
}

// The loop that runs a stage starts everything in its listed at once, so this has to hold
// for every list.
TEST(RunOrderServicesTest, NoTargetDependsOnAnotherOneInTheSameList) {
    const Project targets = projectWith({{"db", {}}, {"api", {"db"}}, {"web", {"backing"}}, {"mail", {}}, {"backing", {"api"}}, {"dev", {}}});
    const Project services = withParallel(withService(withService(withService(targets, "db"), "api"), "mail"), "backing", {"mail"});

    Names entries = {"api", "db", "mail", "web"};
    do {
        const Project project = withParallel(services, "dev", entries);
        const std::vector<QualifiedName> named = {QualifiedName{"demo", "dev"}};
        for (const RunStage &stage : notch::runOrder({&project, 1}, named)) {
            for (const QualifiedName &listed : stage.listed) {
                for (const QualifiedName &dependency : ownDependencies({&project, 1}, listed)) {
                    EXPECT_EQ(std::ranges::count(stage.listed, dependency), 0) << listed.target << " depends on " << dependency.target;
                }
            }
        }
    } while (std::ranges::next_permutation(entries).found);
}

// What neededServices finds in the Run order of targets across projects, sorted. Takes
// and returns qualified names.
Names neededAcross(const std::vector<Project> &projects, const Names &targets) {
    Names names;
    for (const QualifiedName &name : neededServices(projects, notch::runOrder(projects, parsed(targets)))) {
        names.push_back(formatQualifiedName(name));
    }

    return names;
}

// What findEndlessService finds in the Run order of targets across projects, as
// "<service>, then <next>", or "none". Takes and returns qualified names.
std::string endlessAcross(const std::vector<Project> &projects, const Names &targets) {
    const std::optional<EndlessService> endless = findEndlessService(projects, notch::runOrder(projects, parsed(targets)));
    if (!endless) return "none";

    return formatQualifiedName(endless->service) + ", then " + formatQualifiedName(endless->next);
}

// The Services api, web and mail, the Target seed that depends on mail, and the ordinary
// Targets build and test.
Project servicesProject() {
    const Project project = projectWith({{"api", {}}, {"web", {}}, {"mail", {}}, {"seed", {"mail"}}, {"build", {}}, {"test", {}}});

    return withService(withService(withService(project, "api"), "web"), "mail");
}

TEST(RunOrderNeededServicesTest, AnEmptyOrderNeedsNone) {
    EXPECT_EQ(neededAcross({servicesProject()}, {}), Names{});
}

TEST(RunOrderNeededServicesTest, AnOrdinaryDependencyIsNotAService) {
    EXPECT_EQ(neededAcross({projectWith({{"build", {}}, {"test", {"build"}}})}, {"demo/test"}), Names{});
}

TEST(RunOrderNeededServicesTest, AServiceThatIsOnlyNamedIsNotNeeded) {
    EXPECT_EQ(neededAcross({servicesProject()}, {"demo/mail", "demo/test"}), Names{});
}

TEST(RunOrderNeededServicesTest, AServiceThatIsOnlyListedIsNotNeeded) {
    const Project project = withParallel(withService(projectWith({{"api", {}}, {"build", {}}, {"dev", {}}}), "api"), "dev", {"api", "build"});

    EXPECT_EQ(neededAcross({project}, {"demo/dev"}), Names{});
}

TEST(RunOrderNeededServicesTest, AServiceThatATargetDependsOnIsNeeded) {
    EXPECT_EQ(neededAcross({servicesProject()}, {"demo/seed"}), Names{"demo/mail"});
    EXPECT_EQ(neededAcross({servicesProject()}, {"demo/api", "demo/mail", "demo/seed"}), Names{"demo/mail"});
}

TEST(RunOrderNeededServicesTest, AServiceThatAListedTargetDependsOnIsNeeded) {
    EXPECT_EQ(neededAcross({bundlerAndServer({"bundler", "server"})}, {"demo/dev"}), Names{"demo/bundler"});
}

TEST(RunOrderNeededServicesTest, AServiceThatAParallelTargetDependsOnIsNeededAlsoWithNothingLeftToRun) {
    const Project project = withParallel(withService(projectWith({{"mail", {}}, {"a", {}}, {"dev", {"mail"}}}), "mail"), "dev", {"a"});

    EXPECT_EQ(neededAcross({project}, {"demo/dev"}), Names{"demo/mail"});
    EXPECT_EQ(neededAcross({project}, {"demo/a", "demo/dev"}), Names{"demo/mail"});
}

TEST(RunOrderNeededServicesTest, ADependencyOnAParallelTargetNeedsTheServicesItListsAndDependsOn) {
    const Project services = withService(withService(withService(projectWith({{"db", {}}, {"api", {}}, {"web", {}}, {"up", {"db"}}, {"test", {"up"}}}), "db"), "api"), "web");
    const Project project = withParallel(services, "up", {"web", "api"});

    EXPECT_EQ(neededAcross({project}, {"demo/test"}), (Names{"demo/api", "demo/db", "demo/web"}));
    EXPECT_EQ(neededAcross({project}, {"demo/up"}), Names{"demo/db"});
}

TEST(RunOrderNeededServicesTest, AServiceThatAnotherServiceDependsOnIsNeeded) {
    const Project project = withService(withService(projectWith({{"db", {}}, {"api", {"db"}}, {"test", {"api"}}}), "db"), "api");

    EXPECT_EQ(neededAcross({project}, {"demo/test"}), (Names{"demo/api", "demo/db"}));
    EXPECT_EQ(neededAcross({project}, {"demo/api"}), Names{"demo/db"});
}

TEST(RunOrderNeededServicesTest, AServiceInAnotherProjectIsNeededAndNotItsNamesake) {
    const std::vector<Project> projects = {
            withService(projectCalled("app", {{"serve", {}}, {"test", {"core/serve"}}}), "serve"),
            withService(projectCalled("core", {{"serve", {}}}), "serve"),
    };

    EXPECT_EQ(neededAcross(projects, {"app/serve", "app/test"}), Names{"core/serve"});
}

TEST(RunOrderEndlessServiceTest, NoneInAnEmptyOrderOrWithoutServices) {
    EXPECT_EQ(endlessAcross({servicesProject()}, {}), "none");
    EXPECT_EQ(endlessAcross({servicesProject()}, {"demo/build", "demo/test"}), "none");
}

TEST(RunOrderEndlessServiceTest, AServiceBeforeAnotherServiceIsFound) {
    EXPECT_EQ(endlessAcross({servicesProject()}, {"demo/api", "demo/web"}), "demo/api, then demo/web");
}

TEST(RunOrderEndlessServiceTest, AServiceBeforeAnOrdinaryTargetIsFound) {
    EXPECT_EQ(endlessAcross({servicesProject()}, {"demo/api", "demo/test"}), "demo/api, then demo/test");
}

TEST(RunOrderEndlessServiceTest, AServiceThatComesLastIsNot) {
    EXPECT_EQ(endlessAcross({servicesProject()}, {"demo/api"}), "none");
    EXPECT_EQ(endlessAcross({servicesProject()}, {"demo/build", "demo/api"}), "none");
}

TEST(RunOrderEndlessServiceTest, AServiceThatTheRunNeedsIsNot) {
    EXPECT_EQ(endlessAcross({servicesProject()}, {"demo/mail", "demo/seed"}), "none");
    EXPECT_EQ(endlessAcross({servicesProject()}, {"demo/mail", "demo/test", "demo/seed"}), "none");
}

TEST(RunOrderEndlessServiceTest, TheNextTargetMayBeADependencyOfTheNamedOne) {
    EXPECT_EQ(endlessAcross({servicesProject()}, {"demo/api", "demo/seed"}), "demo/api, then demo/mail");
}

TEST(RunOrderEndlessServiceTest, OfSeveralTheFirstServiceAndTheFirstTargetAfterItAreFound) {
    EXPECT_EQ(endlessAcross({servicesProject()}, {"demo/build", "demo/web", "demo/test", "demo/api", "demo/seed"}), "demo/web, then demo/test");
}

TEST(RunOrderEndlessServiceTest, AParallelTargetAfterItIsNamedItself) {
    const Project project = withParallel(withService(projectWith({{"api", {}}, {"a", {}}, {"b", {}}, {"check", {}}}), "api"), "check", {"a", "b"});

    EXPECT_EQ(endlessAcross({project}, {"demo/api", "demo/check"}), "demo/api, then demo/check");
}

TEST(RunOrderEndlessServiceTest, AParallelTargetWithNothingLeftToRunIsPassedOver) {
    const Project project = withParallel(withService(projectWith({{"api", {}}, {"test", {}}, {"dev", {}}}), "api"), "dev", {"api"});

    EXPECT_EQ(endlessAcross({project}, {"demo/api", "demo/dev"}), "none");
    EXPECT_EQ(endlessAcross({project}, {"demo/api", "demo/dev", "demo/test"}), "demo/api, then demo/test");
}

TEST(RunOrderEndlessServiceTest, AListedServiceNeverCounts) {
    const Project project = withParallel(withService(projectWith({{"api", {}}, {"build", {}}, {"test", {}}, {"dev", {}}}), "api"), "dev", {"api", "build"});

    EXPECT_EQ(endlessAcross({project}, {"demo/dev", "demo/test"}), "none");
}

TEST(RunOrderEndlessServiceTest, ServicesWithTheSameNameInTwoProjectsAreTwoServices) {
    const std::vector<Project> projects = {
            withService(projectCalled("app", {{"serve", {}}, {"test", {"core/serve"}}}), "serve"),
            withService(projectCalled("core", {{"serve", {}}}), "serve"),
    };

    EXPECT_EQ(endlessAcross(projects, {"app/serve", "core/serve"}), "app/serve, then core/serve");
    EXPECT_EQ(endlessAcross(projects, {"core/serve", "app/test"}), "none");
    EXPECT_EQ(endlessAcross(projects, {"app/serve", "app/test"}), "app/serve, then core/serve");
}

}  // namespace
}  // namespace notch
