#include <map>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

#include "notch/project.h"

namespace notch {
namespace {

// Expects withVersion to refuse text with one diagnostic that has a message,
// but no file and no position.
void expectRefused(std::string_view text) {
    try {
        withVersion(text, "0.2.0");
        ADD_FAILURE() << "expected a ProjectError for: " << text;
    } catch (const ProjectError &error) {
        ASSERT_EQ(error.diagnostics().size(), 1u);

        const Diagnostic &diagnostic = error.diagnostics().front();
        EXPECT_TRUE(diagnostic.file.empty());
        EXPECT_EQ(diagnostic.line, 0);
        EXPECT_EQ(diagnostic.column, 0);
        EXPECT_FALSE(diagnostic.message.empty());
    }
}

// Expects withVersion to refuse text and recorded_versions with only message.
void expectRefusedWith(std::string_view text, const std::map<std::string, std::string> &recorded_versions, std::string_view message) {
    try {
        withVersion(text, "0.2.0", recorded_versions);
        ADD_FAILURE() << "expected a ProjectError for: " << text;
    } catch (const ProjectError &error) {
        ASSERT_EQ(error.diagnostics().size(), 1u);

        const Diagnostic &diagnostic = error.diagnostics().front();
        EXPECT_TRUE(diagnostic.file.empty());
        EXPECT_EQ(diagnostic.line, 0);
        EXPECT_EQ(diagnostic.column, 0);
        EXPECT_EQ(diagnostic.message, message);
    }
}

TEST(ProjectVersionTest, ReplacesOnlyALiteralStringAmongCommentsAndOddSpacing) {
    const std::string text =
            "# The Project file\n"
            "\n"
            "[ project ]   # version = '0.1.0'\n"
            "  name=\"notch\"\n"
            "\tversion   =  '0.1.0'   # was '0.0.9'\t\n"
            "\n\n";

    EXPECT_EQ(withVersion(text, "0.2.0"),
              "# The Project file\n"
              "\n"
              "[ project ]   # version = '0.1.0'\n"
              "  name=\"notch\"\n"
              "\tversion   =  \"0.2.0\"   # was '0.0.9'\t\n"
              "\n\n");
}

TEST(ProjectVersionTest, ReplacesABasicStringWithALongerVersion) {
    EXPECT_EQ(withVersion("[project]\nversion = \"0.9.0\"\nname = \"notch\"\n", "0.10.0-rc.1"),
              "[project]\nversion = \"0.10.0-rc.1\"\nname = \"notch\"\n");
}

TEST(ProjectVersionTest, ReplacesAStringWithEscapes) {
    EXPECT_EQ(withVersion("[project]\nversion = \"\\u0030.1.0\" # now\n", "0.2.0"),
              "[project]\nversion = \"0.2.0\" # now\n");
}

TEST(ProjectVersionTest, ReplacesAnEmptyString) {
    EXPECT_EQ(withVersion("[project]\nversion = \"\"\n", "0.2.0"), "[project]\nversion = \"0.2.0\"\n");
}

TEST(ProjectVersionTest, KeepsCrlfLineEndings) {
    EXPECT_EQ(withVersion("[project]\r\nname = \"notch\"\r\nversion = \"0.1.0\"\r\n# end\r\n", "0.2.0"),
              "[project]\r\nname = \"notch\"\r\nversion = \"0.2.0\"\r\n# end\r\n");
}

TEST(ProjectVersionTest, KeepsAByteOrderMarkBeforeAVersionOnTheFirstLine) {
    EXPECT_EQ(withVersion("\xEF\xBB\xBFproject.version = \"0.1.0\"\n", "0.2.0"),
              "\xEF\xBB\xBFproject.version = \"0.2.0\"\n");
}

TEST(ProjectVersionTest, KeepsAByteOrderMarkBeforeAVersionOnALaterLine) {
    EXPECT_EQ(withVersion("\xEF\xBB\xBF[project]\nversion = \"0.1.0\"\n", "0.2.0"),
              "\xEF\xBB\xBF[project]\nversion = \"0.2.0\"\n");
}

TEST(ProjectVersionTest, ReplacesTheValueOfADottedKey) {
    EXPECT_EQ(withVersion("project.name = \"notch\"\nproject . version = \"0.1.0\"\n", "0.2.0"),
              "project.name = \"notch\"\nproject . version = \"0.2.0\"\n");
}

TEST(ProjectVersionTest, ReplacesTheValueOfAQuotedKey) {
    EXPECT_EQ(withVersion("[\"project\"]\n\"version\" = \"0.1.0\"\n", "0.2.0"),
              "[\"project\"]\n\"version\" = \"0.2.0\"\n");
}

// The description is an e with an acute accent (2 bytes) and an emoji (4 bytes),
// escaped so the test does not depend on the compiler's source encoding.
TEST(ProjectVersionTest, ReplacesInAnInlineTableAfterNonAsciiText) {
    EXPECT_EQ(withVersion("project = { description = \"\xC3\xA9\xF0\x9F\x98\x80\", version = \"0.1.0\", name = \"\xC3\xA9\" }\n", "0.2.0"),
              "project = { description = \"\xC3\xA9\xF0\x9F\x98\x80\", version = \"0.2.0\", name = \"\xC3\xA9\" }\n");
}

TEST(ProjectVersionTest, ReplacesAMultiLineBasicString) {
    EXPECT_EQ(withVersion("[project]\nversion = \"\"\"\n0.1.0\"\"\" # \xC3\xA9\nname = \"notch\"\n", "0.2.0"),
              "[project]\nversion = \"0.2.0\" # \xC3\xA9\nname = \"notch\"\n");
}

TEST(ProjectVersionTest, ReplacesAMultiLineLiteralStringWithCrlf) {
    EXPECT_EQ(withVersion("[project]\r\nversion = '''\r\n0.1.0'''\r\nname = \"notch\"\r\n", "0.2.0"),
              "[project]\r\nversion = \"0.2.0\"\r\nname = \"notch\"\r\n");
}

TEST(ProjectVersionTest, ReplacesAtTheEndOfTextWithoutAFinalNewline) {
    EXPECT_EQ(withVersion("[project]\nversion = \"0.1.0\"", "0.2.0"), "[project]\nversion = \"0.2.0\"");
}

TEST(ProjectVersionTest, LeavesTheSameVersionInATargetAlone) {
    EXPECT_EQ(withVersion("[targets.tag]\ncommand = \"echo 0.1.0\"\nenv = { version = \"0.1.0\" }\n\n[project]\nversion = \"0.1.0\"\n", "0.2.0"),
              "[targets.tag]\ncommand = \"echo 0.1.0\"\nenv = { version = \"0.1.0\" }\n\n[project]\nversion = \"0.2.0\"\n");
}

TEST(ProjectVersionTest, RefusesTextThatDoesNotParse) {
    expectRefused("[project\nversion = \"0.1.0\"\n");
}

TEST(ProjectVersionTest, RefusesTextWithoutAProject) {
    expectRefused("");
    expectRefused("version = \"0.1.0\"\n");
}

TEST(ProjectVersionTest, RefusesAProjectThatIsNotATable) {
    expectRefused("project = \"0.1.0\"\n");
    expectRefused("[[project]]\nversion = \"0.1.0\"\n");
}

TEST(ProjectVersionTest, RefusesAProjectWithoutAVersion) {
    expectRefused("[project]\nname = \"notch\"\n");
}

TEST(ProjectVersionTest, RefusesAVersionThatIsNotAString) {
    expectRefused("[project]\nversion = 1.0\n");
}

TEST(ProjectVersionTest, ReplacesOnlyTheNamedRecordedVersionsInARegularTable) {
    const std::string text =
            "[project]\n"
            "name = \"api\"\n"
            "version = \"1.4.0\"  # ours\n"
            "\n"
            "[project.bundles]  # shipped\n"
            "  types\t=   \"1.2.0\"   # was \"1.1.0\"\n"
            "auth = '3.0.0'\n"
            "icons = '0.9.0' # literal\n";

    EXPECT_EQ(withVersion(text, "1.5.0", {{"icons", "0.10.0"}, {"types", "1.3.0-rc.1"}}),
              "[project]\n"
              "name = \"api\"\n"
              "version = \"1.5.0\"  # ours\n"
              "\n"
              "[project.bundles]  # shipped\n"
              "  types\t=   \"1.3.0-rc.1\"   # was \"1.1.0\"\n"
              "auth = '3.0.0'\n"
              "icons = \"0.10.0\" # literal\n");
}

TEST(ProjectVersionTest, KeepsEveryRecordedVersionWhenNoneIsNamed) {
    EXPECT_EQ(withVersion("[project]\nversion = \"1.4.0\"\nbundles = { types = '1.2.0' }\n", "1.5.0"),
              "[project]\nversion = \"1.5.0\"\nbundles = { types = '1.2.0' }\n");
}

TEST(ProjectVersionTest, ReplacesRecordedVersionsInAnInlineTable) {
    EXPECT_EQ(withVersion("[project]\nversion = \"1.4.0\"\nbundles = { types = \"1.2.0\", auth = '3.0.0' } # both\n", "1.5.0", {{"auth", "3.0.1"}, {"types", "1.3.0"}}),
              "[project]\nversion = \"1.5.0\"\nbundles = { types = \"1.3.0\", auth = \"3.0.1\" } # both\n");
}

TEST(ProjectVersionTest, ReplacesRecordedVersionsOfDottedKeys) {
    EXPECT_EQ(withVersion("project.version = \"1.4.0\"\nproject . bundles . types = \"1.2.0\"\nproject.bundles.\"auth\" = \"3.0.0\"\n", "1.5.0", {{"auth", "3.0.1"}, {"types", "1.3.0"}}),
              "project.version = \"1.5.0\"\nproject . bundles . types = \"1.3.0\"\nproject.bundles.\"auth\" = \"3.0.1\"\n");
}

TEST(ProjectVersionTest, ReplacesRecordedVersionsInATableBeforeTheVersion) {
    EXPECT_EQ(withVersion("[project.bundles]\ntypes = \"1.9.0\"\n\n[project]\nversion = \"1.4.0\"\n", "1.5.0", {{"types", "1.10.0-beta.1"}}),
              "[project.bundles]\ntypes = \"1.10.0-beta.1\"\n\n[project]\nversion = \"1.5.0\"\n");
}

// The Versions get longer and shorter, so a replacement moves the ones after it.
TEST(ProjectVersionTest, ReplacesRecordedVersionsAroundTheVersionOnOneLineWithNonAsciiText) {
    EXPECT_EQ(withVersion("project = { description = \"\xC3\xA9\xF0\x9F\x98\x80\", bundles = { types = '1.9.0', auth = \"3.0.0-rc.1\" }, name = \"\xC3\xA9\", version = \"1.4.0\" } # \xC3\xA9\n", "1.5.0", {{"auth", "3.0.0"}, {"types", "1.10.0"}}),
              "project = { description = \"\xC3\xA9\xF0\x9F\x98\x80\", bundles = { types = \"1.10.0\", auth = \"3.0.0\" }, name = \"\xC3\xA9\", version = \"1.5.0\" } # \xC3\xA9\n");
}

TEST(ProjectVersionTest, KeepsAByteOrderMarkAndCrlfAroundRecordedVersions) {
    EXPECT_EQ(withVersion("\xEF\xBB\xBFproject.bundles.types = \"1.2.0\" # \xC3\xA9\r\nproject.version = \"1.4.0\"\r\nproject.bundles.auth = '3.0.0'\r\n", "1.5.0", {{"auth", "3.0.1"}, {"types", "1.3.0"}}),
              "\xEF\xBB\xBFproject.bundles.types = \"1.3.0\" # \xC3\xA9\r\nproject.version = \"1.5.0\"\r\nproject.bundles.auth = \"3.0.1\"\r\n");
}

TEST(ProjectVersionTest, LeavesAUsedProjectWithTheSameNameAlone) {
    EXPECT_EQ(withVersion("[project]\nversion = \"1.4.0\"\nuses = { types = \"1\" }\nbundles = { types = \"1.2.0\" }\n", "1.5.0", {{"types", "1.3.0"}}),
              "[project]\nversion = \"1.5.0\"\nuses = { types = \"1\" }\nbundles = { types = \"1.3.0\" }\n");
}

TEST(ProjectVersionTest, RefusesARecordedVersionThatIsMissing) {
    constexpr std::string_view kMessage = "cannot set the version: the Project file has no project.bundles.types string";

    expectRefusedWith("[project]\nversion = \"1.4.0\"\n", {{"types", "1.3.0"}}, kMessage);
    expectRefusedWith("[project]\nversion = \"1.4.0\"\nuses = { types = \"1\" }\n", {{"types", "1.3.0"}}, kMessage);
    expectRefusedWith("[project]\nversion = \"1.4.0\"\nbundles = { auth = \"3.0.0\" }\n", {{"auth", "3.0.1"}, {"types", "1.3.0"}}, kMessage);
}

TEST(ProjectVersionTest, RefusesARecordedVersionThatIsNotAString) {
    constexpr std::string_view kMessage = "cannot set the version: the Project file has no project.bundles.types string";

    expectRefusedWith("[project]\nversion = \"1.4.0\"\nbundles = { types = 1.2 }\n", {{"types", "1.3.0"}}, kMessage);
    expectRefusedWith("[project]\nversion = \"1.4.0\"\nbundles = \"types\"\n", {{"types", "1.3.0"}}, kMessage);
    expectRefusedWith("[project]\nversion = \"1.4.0\"\n[[project.bundles]]\ntypes = \"1.2.0\"\n", {{"types", "1.3.0"}}, kMessage);
}

TEST(ProjectVersionTest, ReportsOnlyTheFirstMissingRecordedVersionByName) {
    expectRefusedWith("[project]\nversion = \"1.4.0\"\n", {{"types", "1.3.0"}, {"auth", "3.0.1"}},
                      "cannot set the version: the Project file has no project.bundles.auth string");
}

TEST(ProjectVersionTest, ReportsAMissingVersionBeforeAMissingRecordedVersion) {
    expectRefusedWith("[project]\nname = \"api\"\n", {{"types", "1.3.0"}},
                      "cannot set the version: the Project file has no project.version string");
}

}  // namespace
}  // namespace notch
