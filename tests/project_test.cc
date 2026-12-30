#include "notch/project.h"

#include <stdexcept>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace notch {
namespace {

std::vector<std::string> messagesOf(const std::vector<Diagnostic> &diagnostics) {
    std::vector<std::string> messages;
    for (const Diagnostic &diagnostic : diagnostics) {
        messages.push_back(diagnostic.message);
    }

    return messages;
}

std::vector<std::string> messagesOf(const ProjectError &error) {
    return messagesOf(error.diagnostics());
}

TEST(ProjectTest, FormatDiagnosticWithAPositionNamesFileLineAndColumn) {
    const Diagnostic diagnostic{"/p/notch.toml", 12, 15, "depends_on names unknown target 'bulid'"};

    EXPECT_EQ(formatDiagnostic(diagnostic), "/p/notch.toml:12:15: depends_on names unknown target 'bulid'");
}

TEST(ProjectTest, FormatDiagnosticWithoutAPositionNamesOnlyTheFile) {
    const Diagnostic diagnostic{"/p/notch.toml", 0, 0, "missing required table [project]"};

    EXPECT_EQ(formatDiagnostic(diagnostic), "/p/notch.toml: missing required table [project]");
}

TEST(ProjectTest, FormatDiagnosticWithoutAFileIsPrefixedWithNotch) {
    const Diagnostic diagnostic{"", 0, 0, "cannot read missing.toml: No such file or directory"};

    EXPECT_EQ(formatDiagnostic(diagnostic), "notch: cannot read missing.toml: No such file or directory");
}

TEST(ProjectTest, SortByPositionOrdersByLineThenColumnWithPositionlessOnesFirst) {
    std::vector<Diagnostic> diagnostics{
            {"f", 9, 1, "c"},
            {"f", 2, 7, "b"},
            {"f", 2, 3, "a"},
            {"f", 0, 0, "first"},
    };

    sortByPosition(diagnostics);

    EXPECT_EQ(messagesOf(diagnostics), (std::vector<std::string>{"first", "a", "b", "c"}));
}

TEST(ProjectTest, SortByPositionKeepsTheGivenOrderAtTheSamePosition) {
    std::vector<Diagnostic> diagnostics{
            {"f", 4, 2, "one"},
            {"f", 1, 1, "zero"},
            {"f", 4, 2, "two"},
    };

    sortByPosition(diagnostics);

    EXPECT_EQ(messagesOf(diagnostics), (std::vector<std::string>{"zero", "one", "two"}));
}

TEST(ProjectTest, SortByPositionAcceptsNoDiagnostics) {
    std::vector<Diagnostic> diagnostics;

    sortByPosition(diagnostics);

    EXPECT_TRUE(diagnostics.empty());
}

TEST(ProjectTest, ProjectNamedPointsAtTheProjectWithThatName) {
    std::vector<Project> projects(2);
    projects[0].name = "app";
    projects[1].name = "core";

    EXPECT_EQ(projectNamed(projects, "app"), &projects[0]);
    EXPECT_EQ(projectNamed(projects, "core"), &projects[1]);
}

TEST(ProjectTest, ProjectNamedReturnsNullptrWithoutAMatch) {
    std::vector<Project> projects(1);
    projects[0].name = "core";

    EXPECT_EQ(projectNamed(projects, "cor"), nullptr);
    EXPECT_EQ(projectNamed({}, "core"), nullptr);
}

TEST(ProjectTest, AProjectWithThePrivateVersionIsPrivate) {
    Project project;
    project.version = "private";

    EXPECT_TRUE(project.isPrivate());
}

TEST(ProjectTest, AProjectWithAnyOtherVersionIsNotPrivate) {
    for (const std::string version : {"", "1.2.0", "1.0.0-private", "Private", "private "}) {
        SCOPED_TRACE(version);
        Project project;
        project.version = version;

        EXPECT_FALSE(project.isPrivate());
    }
}

TEST(ProjectTest, NamedProjectIsWhatFollowsTheAtSign) {
    const PathEntry input{"@my-lib_2"};

    EXPECT_EQ(namedProject(input), "my-lib_2");
}

TEST(ProjectTest, NamedProjectPointsIntoTheEntry) {
    const PathEntry input{"@core"};

    EXPECT_EQ(namedProject(input).data(), input.text.data() + 1);
}

TEST(ProjectTest, NamedProjectIsEmptyForAPath) {
    for (const std::string text : {"src", "**", "!node_modules", "../../tsconfig.json", "src/@core", "./@core", "!./@core"}) {
        const PathEntry input{text};

        EXPECT_EQ(namedProject(input), "") << text;
    }
}

TEST(ProjectTest, ProjectErrorSortsDiagnosticsByLineThenColumn) {
    const ProjectError error({
            {"f", 9, 1, "c"},
            {"f", 2, 7, "b"},
            {"f", 2, 3, "a"},
            {"f", 0, 0, "first"},
    });

    EXPECT_EQ(messagesOf(error), (std::vector<std::string>{"first", "a", "b", "c"}));
}

TEST(ProjectTest, ProjectErrorKeepsTheGivenOrderAtTheSamePosition) {
    const ProjectError error({
            {"f", 4, 2, "one"},
            {"f", 1, 1, "zero"},
            {"f", 4, 2, "two"},
            {"f", 4, 2, "three"},
    });

    EXPECT_EQ(messagesOf(error), (std::vector<std::string>{"zero", "one", "two", "three"}));
}

TEST(ProjectTest, ProjectErrorWhatIsTheFirstSortedDiagnostic) {
    const ProjectError error({
            {"/p/notch.toml", 7, 1, "unknown key 'comand' in [targets.build]"},
            {"/p/notch.toml", 6, 1, "[targets.build] is missing required key 'command'"},
    });

    EXPECT_STREQ(error.what(), "/p/notch.toml:6:1: [targets.build] is missing required key 'command'");
}

TEST(ProjectTest, ProjectErrorWithNoDiagnosticsThrowsInvalidArgument) {
    EXPECT_THROW(ProjectError(std::vector<Diagnostic>{}), std::invalid_argument);
}

}  // namespace
}  // namespace notch
