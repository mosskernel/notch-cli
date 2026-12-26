// Tests of findWorkspaceFile, against real folders.

#include <filesystem>
#include <optional>
#include <system_error>

#include <gtest/gtest.h>

#include "notch/workspace.h"
#include "test_support.h"

namespace notch {
namespace {

TEST(WorkspaceDiscoveryTest, FindsTheFileInTheStartFolder) {
    const TempDir temp;
    const auto file = temp.write("notch-workspace.toml", "");

    const std::optional<std::filesystem::path> found = findWorkspaceFile(temp.path());

    EXPECT_EQ(found, file);
}

TEST(WorkspaceDiscoveryTest, FindsTheFileFromAMemberThatIsAGitRepository) {
    const TempDir temp;
    const auto file = temp.write("notch-workspace.toml", "");
    temp.write("app/notch.toml", "");
    temp.mkdir("app/.git");

    const std::optional<std::filesystem::path> found = findWorkspaceFile(temp.path() / "app");

    EXPECT_EQ(found, file);
}

TEST(WorkspaceDiscoveryTest, FindsTheFileFromASubfolderOfAGitRepository) {
    const TempDir temp;
    const auto file = temp.write("notch-workspace.toml", "");
    temp.mkdir("app/.git");
    const auto start = temp.mkdir("app/src/lib");

    const std::optional<std::filesystem::path> found = findWorkspaceFile(start);

    EXPECT_EQ(found, file);
}

TEST(WorkspaceDiscoveryTest, FindsTheFileFromASubfolderOfAGitWorktree) {
    const TempDir temp;
    const auto file = temp.write("notch-workspace.toml", "");
    temp.write("app/.git", "gitdir: ../.git/worktrees/app\n");
    const auto start = temp.mkdir("app/src");

    const std::optional<std::filesystem::path> found = findWorkspaceFile(start);

    EXPECT_EQ(found, file);
}

TEST(WorkspaceDiscoveryTest, TheNearestOfTwoFilesWins) {
    const TempDir temp;
    temp.write("notch-workspace.toml", "");
    const auto nearest = temp.write("inner/notch-workspace.toml", "");
    const auto start = temp.mkdir("inner/app");

    const std::optional<std::filesystem::path> found = findWorkspaceFile(start);

    EXPECT_EQ(found, nearest);
}

TEST(WorkspaceDiscoveryTest, SkipsAFolderNamedLikeTheWorkspaceFile) {
    const TempDir temp;
    const auto file = temp.write("notch-workspace.toml", "");
    temp.mkdir("app/notch-workspace.toml");

    const std::optional<std::filesystem::path> found = findWorkspaceFile(temp.path() / "app");

    EXPECT_EQ(found, file);
}

TEST(WorkspaceDiscoveryTest, FindsASymlinkToAWorkspaceFile) {
    const TempDir temp;
    const auto target = temp.write("shared/real.toml", "");
    const auto start = temp.mkdir("work");
    std::error_code error;
    std::filesystem::create_symlink(target, start / "notch-workspace.toml", error);
    if (error) GTEST_SKIP() << "cannot create a symlink: " << error.message();

    const std::optional<std::filesystem::path> found = findWorkspaceFile(start);

    EXPECT_EQ(found, start / "notch-workspace.toml");
}

TEST(WorkspaceDiscoveryTest, FindsTheFileFromAFolderThatDoesNotExist) {
    const TempDir temp;
    const auto file = temp.write("notch-workspace.toml", "");

    const std::optional<std::filesystem::path> found = findWorkspaceFile(temp.path() / "missing" / "folder");

    EXPECT_EQ(found, file);
}

TEST(WorkspaceDiscoveryTest, ReturnsNothingWhenNoFolderUpToTheRootHoldsTheFile) {
    const TempDir temp;
    for (auto folder = temp.path().parent_path();; folder = folder.parent_path()) {
        std::error_code error;
        if (std::filesystem::exists(folder / kWorkspaceFileName, error)) GTEST_SKIP() << folder << " holds a notch-workspace.toml";
        if (folder == folder.parent_path()) break;
    }

    // A Project file is no Workspace file.
    temp.write("a/notch.toml", "");
    const auto start = temp.mkdir("a/b");

    const std::optional<std::filesystem::path> found = findWorkspaceFile(start);

    EXPECT_EQ(found, std::nullopt);
}

}  // namespace
}  // namespace notch
