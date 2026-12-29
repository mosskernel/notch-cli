#include "notch/entry_path.h"

#include <filesystem>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

namespace notch {
namespace {

// The absolute path of relative, UTF-8 with '/', below the root of the filesystem.
std::filesystem::path absolute(std::string_view relative) {
    const std::filesystem::path path = std::filesystem::current_path().root_path() / std::u8string(relative.begin(), relative.end());
    return std::filesystem::path(path).make_preferred();
}

// What entry gives in the Project folder work/api, compared as text, so that also the
// separators count.
void expectResolved(std::string_view entry, std::string_view expected) {
    EXPECT_EQ(resolveEntry(absolute("work/api"), entry).native(), absolute(expected).native()) << entry;
}

bool isInside(std::string_view path, std::string_view folder) {
    return isSameOrInside(absolute(path), absolute(folder));
}

std::string relative(std::string_view path, std::string_view root) {
    return relativeText(absolute(path), absolute(root));
}

TEST(EntryPathTest, AnEntryIsBelowTheRoot) {
    expectResolved("src/a.ts", "work/api/src/a.ts");
}

TEST(EntryPathTest, EmptyPartsAndDotsAreDropped) {
    expectResolved("./src/", "work/api/src");
    expectResolved("src//./a", "work/api/src/a");
    expectResolved("src/.", "work/api/src");
}

TEST(EntryPathTest, AnEntryWithoutPartsIsTheRoot) {
    expectResolved(".", "work/api");
    expectResolved("./", "work/api");
    expectResolved("", "work/api");
}

TEST(EntryPathTest, DotDotLeadsOutOfTheRoot) {
    expectResolved("../../package.json", "package.json");
    expectResolved("..", "work");
    expectResolved("./../web/", "work/web");
}

TEST(EntryPathTest, DotDotMayLeadBackIntoTheRoot) {
    expectResolved("../api/src/a", "work/api/src/a");
    expectResolved("../api", "work/api");
}

TEST(EntryPathTest, DotDotStopsAtTheRootOfTheFilesystem) {
    expectResolved("../..", "");
    expectResolved("../../../a", "a");
}

TEST(EntryPathTest, PartsOfAPatternAreKept) {
    expectResolved("../src/**/*.ts", "work/src/**/*.ts");
}

TEST(EntryPathTest, AnExclamationMarkIsPartOfTheName) {
    expectResolved("!a", "work/api/!a");
    expectResolved("./!a", "work/api/!a");
}

TEST(EntryPathTest, AnEntryIsUtf8) {
    expectResolved("caf\xC3\xA9/a", "work/api/caf\xC3\xA9/a");
}

TEST(EntryPathTest, ARootWithASeparatorAtTheEndGivesTheSame) {
    EXPECT_EQ(resolveEntry(absolute("work/api/"), "."), absolute("work/api"));
}

#ifdef _WIN32
TEST(EntryPathTest, ABackslashSeparatesPartsOnWindows) {
    expectResolved("src\\a", "work/api/src/a");
}
#else
TEST(EntryPathTest, ABackslashIsPartOfANameOnUnix) {
    expectResolved("src\\a", "work/api/src\\a");
}
#endif

TEST(EntryPathTest, APathIsInsideItself) {
    EXPECT_TRUE(isInside("work/dist", "work/dist"));
}

TEST(EntryPathTest, APathIsInsideEveryFolderAboveIt) {
    EXPECT_TRUE(isInside("work/dist/js/a.js", "work/dist/js"));
    EXPECT_TRUE(isInside("work/dist/js/a.js", "work"));
    EXPECT_TRUE(isInside("work/dist/js/a.js", ""));
}

TEST(EntryPathTest, AFolderIsNotInsideWhatItHolds) {
    EXPECT_FALSE(isInside("work", "work/dist"));
    EXPECT_FALSE(isInside("", "work"));
}

TEST(EntryPathTest, ANameThatStartsTheSameIsNotInside) {
    EXPECT_FALSE(isInside("work/dist2", "work/dist"));
    EXPECT_FALSE(isInside("work/dist", "work/dist2"));
}

TEST(EntryPathTest, ANameWithAnotherCaseIsNotInside) {
    EXPECT_FALSE(isInside("work/Dist", "work/dist"));
}

TEST(EntryPathTest, ASeparatorAtTheEndDoesNotMatterForInside) {
    EXPECT_TRUE(isInside("work/dist", "work/dist/"));
    EXPECT_TRUE(isInside("work/dist/", "work/dist"));
    EXPECT_TRUE(isInside("work/dist/a", "work/dist/"));
}

TEST(EntryPathTest, RelativeTextHasSlashes) {
    EXPECT_EQ(relative("work/api/src/a.ts", "work/api"), "src/a.ts");
}

TEST(EntryPathTest, RelativeTextOutsideTheRootStartsWithDotDot) {
    EXPECT_EQ(relative("work/libs/a.ts", "work/apps/api"), "../../libs/a.ts");
    EXPECT_EQ(relative("work", "work/api"), "..");
}

TEST(EntryPathTest, RelativeTextOfTheRootIsADot) {
    EXPECT_EQ(relative("work/api", "work/api"), ".");
}

TEST(EntryPathTest, RelativeTextIsUtf8) {
    EXPECT_EQ(relative("work/api/caf\xC3\xA9", "work/api"), "caf\xC3\xA9");
}

TEST(EntryPathTest, RelativeTextHasNoSeparatorAtTheEnd) {
    EXPECT_EQ(relative("work/api/src/", "work/api"), "src");
    EXPECT_EQ(relative("work/api/src", "work/api/"), "src");
}

}  // namespace
}  // namespace notch
