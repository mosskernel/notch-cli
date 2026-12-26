// Tests of memberFolders, against real folders.

#include "notch/workspace_members.h"

#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include <gtest/gtest.h>

#include "test_support.h"

namespace notch {
namespace {

using Folders = std::vector<std::filesystem::path>;

// A Workspace root on disk, with folders that hold an empty notch.toml.
class WorkspaceMembersTest : public testing::Test {
protected:
    void addProject(const std::filesystem::path &folder) const {
        temp_.write(folder / "notch.toml", "");
    }

    // Expects entry to stand for exactly these folders.
    void expectFolders(const std::string &entry, const Folders &expected) const {
        const MemberFolders found = memberFolders(root(), entry);

        EXPECT_EQ(found.folders, expected) << entry;
        EXPECT_EQ(found.problem, "") << entry;
    }

    // Expects entry to be invalid, with this problem.
    void expectProblem(const std::string &entry, const std::string &problem) const {
        const MemberFolders found = memberFolders(root(), entry);

        EXPECT_EQ(found.folders, Folders{}) << entry;
        EXPECT_EQ(found.problem, problem) << entry;
    }

    const std::filesystem::path &root() const { return temp_.path(); }

    const TempDir temp_;
};

// Paths.

TEST_F(WorkspaceMembersTest, APathGivesItsFolder) {
    addProject("libs/core");

    expectFolders("libs/core", {"libs/core"});
}

TEST_F(WorkspaceMembersTest, APathIsNormalized) {
    addProject("app");

    expectFolders("./libs/../app/", {"app"});
}

TEST_F(WorkspaceMembersTest, ADotGivesTheRootAsAnEmptyPath) {
    addProject("");

    expectFolders(".", {""});
}

TEST_F(WorkspaceMembersTest, APathMayNameADotFolder) {
    addProject(".tools");

    expectFolders(".tools", {".tools"});
}

TEST_F(WorkspaceMembersTest, APathWithoutAProjectFileIsAProblem) {
    temp_.mkdir("app");

    expectProblem("app", "member 'app' has no notch.toml");
    expectProblem("missing", "member 'missing' has no notch.toml");
    expectProblem(".", "member '.' has no notch.toml");
}

TEST_F(WorkspaceMembersTest, AFolderNamedLikeTheProjectFileDoesNotCount) {
    temp_.mkdir("app/notch.toml");

    expectProblem("app", "member 'app' has no notch.toml");
    expectFolders("*", {});
}

// Invalid entries.

TEST_F(WorkspaceMembersTest, AnEmptyEntryIsAProblem) {
    addProject("");

    expectProblem("", "member '' must be a relative path inside the workspace root");
}

TEST_F(WorkspaceMembersTest, AnAbsoluteEntryIsAProblem) {
    expectProblem("/abs", "member '/abs' must be a relative path inside the workspace root");
    expectProblem("/abs/*", "member '/abs/*' must be a relative path inside the workspace root");
}

TEST_F(WorkspaceMembersTest, AnEntryOutsideTheRootIsAProblem) {
    addProject("");

    expectProblem("../x", "member '../x' must be a relative path inside the workspace root");
    expectProblem("..", "member '..' must be a relative path inside the workspace root");
    expectProblem("app/../../x", "member 'app/../../x' must be a relative path inside the workspace root");
    expectProblem("../*", "member '../*' must be a relative path inside the workspace root");
}

TEST_F(WorkspaceMembersTest, ADoubleStarIsAProblem) {
    addProject("a/b");

    expectProblem("a/**", "member 'a/**' must not contain '**'");
    expectProblem("**/b", "member '**/b' must not contain '**'");
    expectProblem("a**", "member 'a**' must not contain '**'");
}

TEST_F(WorkspaceMembersTest, AnEntryOutsideTheRootWithADoubleStarGivesOnlyTheFirstProblem) {
    expectProblem("../**", "member '../**' must be a relative path inside the workspace root");
}

// Patterns.

TEST_F(WorkspaceMembersTest, APatternGivesTheProjectFoldersSortedByPath) {
    addProject("libs/net");
    addProject("libs/core");
    addProject("libs/Zlib");
    addProject("app");

    expectFolders("libs/*", {"libs/Zlib", "libs/core", "libs/net"});
}

TEST_F(WorkspaceMembersTest, APatternIgnoresFoldersWithoutAProjectFileAndFiles) {
    addProject("libs/core");
    addProject("libs/deep/inner");
    temp_.write("libs/readme.md", "");

    expectFolders("libs/*", {"libs/core"});
}

TEST_F(WorkspaceMembersTest, APatternMayMatchNothing) {
    temp_.mkdir("empty");
    temp_.write("file", "");

    expectFolders("empty/*", {});
    expectFolders("missing/*", {});
    expectFolders("file/*", {});
    expectFolders("*/missing", {});
}

TEST_F(WorkspaceMembersTest, APatternMatchesPartOfAFolderName) {
    addProject("lib-a");
    addProject("lib-b");
    addProject("app");
    addProject("my-lib-c");

    expectFolders("lib-*", {"lib-a", "lib-b"});
    expectFolders("*-a", {"lib-a"});
}

TEST_F(WorkspaceMembersTest, AStarMayMatchNoCharacters) {
    addProject("lib");
    addProject("ab");

    expectFolders("lib*", {"lib"});
    expectFolders("a*b", {"ab"});
}

TEST_F(WorkspaceMembersTest, APartMayHoldSeveralStars) {
    addProject("a-x-b-x-c");
    addProject("a-x-c-b");
    addProject("a-b");

    expectFolders("a*x*c", {"a-x-b-x-c"});
    expectFolders("*x*", {"a-x-b-x-c", "a-x-c-b"});
}

TEST_F(WorkspaceMembersTest, AStarMayStandInAnyPart) {
    addProject("core/cpp");
    addProject("net/cpp");
    addProject("net/rust");
    addProject("cpp");

    expectFolders("*/cpp", {"core/cpp", "net/cpp"});
    expectFolders("n*/*", {"net/cpp", "net/rust"});
}

TEST_F(WorkspaceMembersTest, MatchesAreSortedFolderNameByFolderName) {
    // As plain text, "a-b/x" comes before "a/x", since '-' is before '/'.
    addProject("a-b/x");
    addProject("a/x");

    expectFolders("*/x", {"a/x", "a-b/x"});
}

TEST_F(WorkspaceMembersTest, APatternIsNormalized) {
    addProject("libs/core");

    expectFolders("./app/../libs//*/", {"libs/core"});
}

TEST_F(WorkspaceMembersTest, AStarDoesNotMatchALeadingDot) {
    addProject("libs/.hidden");
    addProject("libs/core");
    addProject(".cache/core");

    expectFolders("libs/*", {"libs/core"});
    expectFolders("libs/*hidden", {});
    expectFolders("*/core", {"libs/core"});
}

TEST_F(WorkspaceMembersTest, APartThatStartsWithADotMatchesDotFolders) {
    addProject(".tools-a");
    addProject(".tools-b/x");
    addProject("tools-a");

    expectFolders(".*", {".tools-a"});
    expectFolders(".tools-b/*", {".tools-b/x"});
}

TEST_F(WorkspaceMembersTest, MatchingIsCaseSensitive) {
    addProject("lib-a");

    expectFolders("Lib-*", {});
}

TEST_F(WorkspaceMembersTest, MatchesAFolderNameOutsideTheAnsiCodePage) {
    const std::filesystem::path folder = std::filesystem::path("libs") / u8"\u4e2d\u0416";
    addProject(folder);

    expectFolders("libs/*", {folder});
}

// Entries are UTF-8. They are spelled as bytes here, and folders as u8 text, so
// that neither depends on the code page the compiler or Windows uses.

TEST_F(WorkspaceMembersTest, APathIsReadAsUtf8) {
    const std::filesystem::path folder = std::filesystem::path("libs") / u8"gr\u00f6\u00df";
    addProject(folder);

    expectFolders("libs/gr\xC3\xB6\xC3\x9F", {folder});
}

TEST_F(WorkspaceMembersTest, TheTextOfAPatternIsReadAsUtf8) {
    const std::filesystem::path folder = std::filesystem::path(u8"b\u00fcro") / u8"gr\u00f6\u00df-a";
    addProject(folder);
    addProject(std::filesystem::path(u8"b\u00fcro") / "other");

    expectFolders("b\xC3\xBCro/gr\xC3\xB6*", {folder});
}

// Links and permissions.

TEST_F(WorkspaceMembersTest, FollowsASymlinkToAFolder) {
    addProject("shared/core");
    temp_.mkdir("libs");
    std::error_code error;
    std::filesystem::create_directory_symlink(root() / "shared" / "core", root() / "libs" / "link", error);
    if (error) GTEST_SKIP() << "cannot create a symlink: " << error.message();

    expectFolders("libs/link", {"libs/link"});
    expectFolders("libs/*", {"libs/link"});
}

TEST_F(WorkspaceMembersTest, CountsASymlinkToAProjectFile) {
    const auto target = temp_.write("shared/real.toml", "");
    const auto folder = temp_.mkdir("libs/core");
    std::error_code error;
    std::filesystem::create_symlink(target, folder / "notch.toml", error);
    if (error) GTEST_SKIP() << "cannot create a symlink: " << error.message();

    expectFolders("libs/core", {"libs/core"});
    expectFolders("libs/*", {"libs/core"});
}

TEST_F(WorkspaceMembersTest, AFolderThatCannotBeListedMatchesNothing) {
    addProject("open/core");
    addProject("closed/core");
    const std::filesystem::path closed = root() / "closed";
    std::filesystem::permissions(closed, std::filesystem::perms::none);

    // Windows and a superuser can still list it.
    std::error_code error;
    const std::filesystem::directory_iterator listing(closed, error);
    const bool listable = !error;
    const MemberFolders found = memberFolders(root(), "*/c*");
    std::filesystem::permissions(closed, std::filesystem::perms::owner_all);
    if (listable) GTEST_SKIP() << "cannot make a folder that can't be listed";

    EXPECT_EQ(found.folders, Folders{"open/core"});
    EXPECT_EQ(found.problem, "");
}

}  // namespace
}  // namespace notch
