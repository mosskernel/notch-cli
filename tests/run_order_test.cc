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
// for one of parallel, or "none".
std::string outsideDependency(const std::vector<Project> &projects, const Names &targets) {
    const std::optional<OutsideDependency> outside = findOutsideDependency(projects, parsed(targets));
    if (!outside) return "none";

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

}  // namespace
}  // namespace notch
