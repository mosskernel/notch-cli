#include <map>
#include <optional>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "notch/project.h"
#include "notch/qualified_name.h"
#include "notch/runner.h"

namespace notch {
namespace {

using Names = std::vector<std::string>;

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
            const std::optional<QualifiedName> qualified = parseQualifiedName(entry);
            target.depends_on.push_back(qualified ? TargetReference{qualified->project, qualified->target} : TargetReference{"", entry});
        }
    }

    return project;
}

// The same, for tests with only one Project.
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

// The Run order of targets across projects. Takes and returns qualified names.
Names runOrderAcross(const std::vector<Project> &projects, const Names &targets) {
    Names order;
    for (const RunStage &stage : notch::runOrder(projects, parsed(targets))) {
        order.push_back(formatQualifiedName(stage.target));
    }

    return order;
}

// What findOutsideDependency finds for targets, which are qualified names, as
// "<target> -> <dependency>", or "none".
std::string outsideDependency(const std::vector<Project> &projects, const Names &targets) {
    const std::optional<OutsideDependency> outside = findOutsideDependency(projects, parsed(targets));
    if (!outside) return "none";

    return formatQualifiedName(outside->target) + " -> " + formatQualifiedName(outside->dependency);
}

// The Run order of targets with project as the only Project, as plain names.
// Every Target in it must be in project.
Names runOrder(const Project &project, const Names &targets) {
    std::vector<QualifiedName> named;
    for (const std::string &target : targets) {
        named.push_back(QualifiedName{project.name, target});
    }

    Names order;
    for (const RunStage &stage : notch::runOrder({&project, 1}, named)) {
        EXPECT_EQ(stage.target.project, project.name);
        order.push_back(stage.target.target);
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

}  // namespace
}  // namespace notch
