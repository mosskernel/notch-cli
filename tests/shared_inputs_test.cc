#include "notch/shared_inputs.h"

#include <optional>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "notch/project.h"

namespace notch {
namespace {

using Texts = std::vector<std::string>;

std::vector<PathEntry> entriesOf(const Texts &texts) {
    std::vector<PathEntry> entries;
    for (const std::string &text : texts) {
        entries.push_back(PathEntry{text});
    }

    return entries;
}

Project project(const std::string &name, const Texts &inputs) {
    Project result;
    result.name = name;
    result.inputs = entriesOf(inputs);

    return result;
}

Texts namesOf(const ReachedInputs &reached) {
    Texts names;
    for (const Project *project : reached.projects) {
        names.push_back(project->name);
    }

    return names;
}

// Expects inputs to reach exactly the Projects called expected, in that order, and no
// name that projects lacks.
void expectReached(const std::vector<Project> &projects, const Texts &inputs, const Texts &expected) {
    const ReachedInputs reached = reachedInputs(projects, entriesOf(inputs));

    EXPECT_EQ(namesOf(reached), expected);
    EXPECT_EQ(reached.missing, std::nullopt);
}

TEST(SharedInputsTest, PathsReachNoProject) {
    const std::vector<Project> projects{project("core", {"src"})};

    expectReached(projects, {"core", "./@core", "!./@core", "**"}, {});
}

TEST(SharedInputsTest, AnEmptyListReachesNoProject) {
    expectReached({project("core", {"src"})}, {}, {});
}

TEST(SharedInputsTest, ANamedProjectIsTheOneInTheGivenProjects) {
    const std::vector<Project> projects{project("app", {"src"}), project("core", {"src"})};

    const ReachedInputs reached = reachedInputs(projects, entriesOf({"@core"}));

    EXPECT_EQ(reached.projects, std::vector<const Project *>{&projects[1]});
}

TEST(SharedInputsTest, AProjectComesBeforeThoseThatItsOwnListNamesAndThoseBeforeTheNextEntry) {
    const std::vector<Project> projects{
            project("a", {"@b", "src", "@c"}),
            project("b", {"@d"}),
            project("c", {"src"}),
            project("d", {"src"}),
            project("e", {"src"}),
    };

    expectReached(projects, {"src", "@a", "@e"}, {"a", "b", "d", "c", "e"});
}

TEST(SharedInputsTest, AProjectReachedInSeveralWaysIsThereOnceAtItsFirstPlace) {
    const std::vector<Project> projects{
            project("app", {"@left", "@right"}),
            project("left", {"@base"}),
            project("right", {"@base"}),
            project("base", {"src"}),
    };

    expectReached(projects, {"@app", "@base"}, {"app", "left", "base", "right"});
}

TEST(SharedInputsTest, AMissingProjectEndsTheWalk) {
    const std::vector<Project> projects{project("a", {"@gone", "@b"}), project("b", {"@lost"})};

    const ReachedInputs reached = reachedInputs(projects, entriesOf({"@a", "@b"}));

    EXPECT_EQ(reached.missing, "gone");
    EXPECT_EQ(namesOf(reached), Texts{"a"});
}

TEST(SharedInputsTest, AMissingProjectThatTheListItselfNamesIsFound) {
    const ReachedInputs reached = reachedInputs({}, entriesOf({"src", "@gone"}));

    EXPECT_EQ(reached.missing, "gone");
    EXPECT_TRUE(reached.projects.empty());
}

TEST(SharedInputsTest, AProjectWithoutSharedInputsIsReached) {
    expectReached({project("core", {})}, {"@core"}, {"core"});
}

TEST(SharedInputsTest, ProjectsThatIncludeEachOtherAreThereOnce) {
    expectReached({project("a", {"@b"}), project("b", {"@a"})}, {"@a"}, {"a", "b"});
}

}  // namespace
}  // namespace notch
