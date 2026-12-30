// Tests of findInputFiles, against real folders.

#include "notch/input_files.h"

#ifndef _WIN32
#include <sys/stat.h>
#endif

#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "notch/project.h"
#include "test_support.h"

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

// Takes all permissions from a file or folder for as long as it lives, or leaves it only
// those given.
class ScopedPermissions {
public:
    explicit ScopedPermissions(std::filesystem::path path, std::filesystem::perms left = std::filesystem::perms::none)
        : path_(std::move(path)) {
        std::filesystem::permissions(path_, left);
    }

    ScopedPermissions(const ScopedPermissions &) = delete;
    ScopedPermissions &operator=(const ScopedPermissions &) = delete;

    ~ScopedPermissions() {
        std::error_code error;
        std::filesystem::permissions(path_, std::filesystem::perms::owner_all, error);
    }

    // Whether folder can't be listed now. It still can as root, and on Windows.
    static bool canCloseFolder(const std::filesystem::path &folder) {
        const ScopedPermissions closed(folder);
        std::error_code error;
        const std::filesystem::directory_iterator entry(folder, error);

        return static_cast<bool>(error);
    }

private:
    std::filesystem::path path_;
};

// A Project in work/api, so that there is room next to it and above it.
class InputFilesTest : public testing::Test {
protected:
    InputFilesTest() { temp_.mkdir("work/api"); }

    // Creates these files in the Project, with their folders.
    void addFiles(const Texts &files) const {
        for (const std::string &file : files) {
            temp_.write("work/api/" + file, "x");
        }
    }

    // Creates a symlink in the Project that holds target. Returns whether that worked.
    bool link(std::filesystem::path target, const std::filesystem::path &name, bool to_folder = false) const {
        target.make_preferred();  // Windows doesn't follow a symlink that holds '/'
        std::error_code error;
        if (to_folder) {
            std::filesystem::create_directory_symlink(target, root() / name, error);
        } else {
            std::filesystem::create_symlink(target, root() / name, error);
        }

        return !error;
    }

    InputFiles find(const Texts &inputs, const Texts &outputs = {}) const {
        return findInputFiles({}, root(), entriesOf(inputs), entriesOf(outputs));
    }

    static Texts namesOf(const InputFiles &found) {
        Texts names;
        for (const InputFile &file : found.files) {
            names.push_back(file.name);
        }

        return names;
    }

    // The unmatched entries: "<entry>", or "<project>: <entry>" for one of Shared Inputs.
    static Texts unmatchedOf(const InputFiles &found) {
        Texts entries;
        for (const UnmatchedInput &unmatched : found.unmatched) {
            entries.push_back(unmatched.project.empty() ? unmatched.entry : unmatched.project + ": " + unmatched.entry);
        }

        return entries;
    }

    // Expects inputs to stand for exactly these names, with a match for every entry.
    void expectNames(const Texts &inputs, const Texts &expected, const Texts &outputs = {}) const {
        expectFound(inputs, expected, {}, outputs);
    }

    void expectFound(const Texts &inputs, const Texts &expected, const Texts &unmatched, const Texts &outputs = {}) const {
        const InputFiles found = find(inputs, outputs);
        const std::string shown = testing::PrintToString(inputs);

        EXPECT_EQ(namesOf(found), expected) << shown;
        EXPECT_EQ(unmatchedOf(found), unmatched) << shown;
        EXPECT_FALSE(found.unreadable) << shown << ": " << found.unreadable->path << ": " << found.unreadable->reason;
    }

    // Expects path to be what can't be read, and nothing else in the result.
    static void expectUnreadable(const InputFiles &found, const std::string &path) {
        ASSERT_TRUE(found.unreadable);
        EXPECT_EQ(found.unreadable->path, path);
        EXPECT_EQ(found.unreadable->reason, std::make_error_code(std::errc::permission_denied).message());
        EXPECT_TRUE(found.files.empty());
        EXPECT_TRUE(found.unmatched.empty());
    }

    std::filesystem::path root() const { return temp_.path() / "work" / "api"; }

    const TempDir temp_;
};

// Patterns.

TEST_F(InputFilesTest, NoEntriesGiveNothing) {
    addFiles({"a"});

    expectNames({}, {});
}

TEST_F(InputFilesTest, APathGivesThatFile) {
    addFiles({"src/a", "src/b"});

    const InputFiles found = find({"src/a"});

    ASSERT_EQ(found.files.size(), 1u);
    EXPECT_EQ(found.files[0].file, root() / "src" / "a");
    EXPECT_EQ(found.files[0].name, "src/a");
    EXPECT_EQ(found.files[0].link, std::nullopt);
}

TEST_F(InputFilesTest, AStarStaysWithinOneName) {
    addFiles({"src/a", "src/b/c", "top.ts", "src/a.ts"});

    expectNames({"src/*"}, {"src/a", "src/a.ts"});
    expectNames({"*.ts"}, {"top.ts"});
    expectNames({"s*c/*"}, {"src/a", "src/a.ts"});
    expectNames({"*/b/*"}, {"src/b/c"});
}

TEST_F(InputFilesTest, AStarMatchesAnyRunOfCharacters) {
    addFiles({"a.spec.ts", "ab", "a", "b"});

    expectNames({"a*"}, {"a", "a.spec.ts", "ab"});
    expectNames({"*a*s*"}, {"a.spec.ts"});
}

TEST_F(InputFilesTest, AFolderStandsForEveryFileInIt) {
    addFiles({"src/a", "src/b/c", "src2"});

    for (const std::string entry : {"src/**", "src", "src/", "./src//", "src/**/*", "src/**/**"}) {
        expectNames({entry}, {"src/a", "src/b/c"});
    }
}

TEST_F(InputFilesTest, AFolderBehindAStarStandsForEveryFileInIt) {
    addFiles({"a/src/x/y", "b/src/z", "b/lib/z"});

    expectNames({"*/src"}, {"a/src/x/y", "b/src/z"});
    expectNames({"**/x"}, {"a/src/x/y"});
}

TEST_F(InputFilesTest, ADoubleStarMatchesAnyNumberOfFolders) {
    addFiles({"src/c", "src/b/c", "src/b/d/c", "src/b/d/e", "c"});

    expectNames({"src/**/c"}, {"src/b/c", "src/b/d/c", "src/c"});
    expectNames({"**/b/**/c"}, {"src/b/c", "src/b/d/c"});
    expectNames({"**/**/e"}, {"src/b/d/e"});
}

TEST_F(InputFilesTest, ADoubleStarAtTheEndNeedsAFolder) {
    addFiles({"a"});

    expectFound({"a/**"}, {}, {"a/**"});
}

TEST_F(InputFilesTest, ADotStandsForTheWholeProject) {
    addFiles({"a", "b/c"});

    expectNames({"."}, {"a", "b/c"});
}

TEST_F(InputFilesTest, HiddenFilesMatch) {
    addFiles({".env", ".config/x", "a"});

    expectNames({"*"}, {".env", "a"});
    expectNames({"**"}, {".config/x", ".env", "a"});
}

TEST_F(InputFilesTest, OtherCharactersAreNotSpecial) {
    addFiles({"[ab]", "a", "b", "{a,b}"});

    expectNames({"[ab]"}, {"[ab]"});
    expectNames({"{a,b}*"}, {"{a,b}"});
}

TEST_F(InputFilesTest, NamesAreUtf8) {
    temp_.write(std::filesystem::path(u8"work/api/caf\u00E9/a"), "x");

    expectNames({"caf\xC3\xA9/*"}, {"caf\xC3\xA9/a"});
    expectNames({"**"}, {"caf\xC3\xA9/a"});
}

TEST_F(InputFilesTest, MatchingIsCaseSensitive) {
    addFiles({"src/a.ts"});

    expectFound({"SRC", "src/A.ts", "src/*.TS", "Src/**"}, {}, {"SRC", "src/A.ts", "src/*.TS", "Src/**"});
}

TEST_F(InputFilesTest, FilesAreSortedByNameAndGivenOnce) {
    addFiles({"b/x", "b.x", "C", "a"});

    expectNames({"b", "b/x", "**", "a"}, {"C", "a", "b.x", "b/x"});
}

#ifndef _WIN32
TEST_F(InputFilesTest, WhatIsNotARegularFileIsNoInput) {
    addFiles({"a"});
    ASSERT_EQ(mkfifo((root() / "pipe").c_str(), 0600), 0);
    ASSERT_TRUE(link("pipe", "link"));

    expectNames({"*"}, {"a"});
    expectFound({"pipe", "link"}, {}, {"pipe", "link"});
}

TEST_F(InputFilesTest, AStarInTheNameOfAFolderAboveIsLiteral) {
    temp_.write("w*/a*i/src/a", "x");
    temp_.write("w*/abi/src/b", "x");
    temp_.write("w*/lib/c", "x");
    const std::filesystem::path starred = temp_.path() / "w*" / "a*i";

    const InputFiles found = findInputFiles({}, starred, entriesOf({"src/*", "../lib/*", "!../lib/x"}), {});

    EXPECT_EQ(namesOf(found), (Texts{"../lib/c", "src/a"}));
    EXPECT_TRUE(found.unmatched.empty());
}
#endif

// Entries without a match.

TEST_F(InputFilesTest, EntriesWithoutAMatchAreNamedAsWrittenAndInOrder) {
    addFiles({"a", "src/b"});
    temp_.mkdir("work/api/empty");

    expectFound({"./z/", "a", "a/b", "empty", "*.ts", "src/b/**/c"}, {"a"}, {"./z/", "a/b", "empty", "*.ts", "src/b/**/c"});
}

TEST_F(InputFilesTest, AnEntryWhoseMatchesAreAllLeftOutHasNoMatch) {
    addFiles({"a", "dist/b", "src/c"});

    expectFound({"dist", "a"}, {"a"}, {"dist"}, {"dist"});
    expectFound({"src", "a", "!src/*"}, {"a"}, {"src"});
}

TEST_F(InputFilesTest, AnEntryWhoseMatchesAnotherAlsoFindsHasAMatch) {
    addFiles({"src/a"});

    expectNames({"src", "src/a", "**"}, {"src/a"});
}

// Exclusions.

TEST_F(InputFilesTest, ExcludingWinsWhateverTheOrder) {
    addFiles({"src/a.ts", "src/b/a.spec.ts", "src/a.spec.ts"});

    expectNames({"src/**", "!src/**/*.spec.ts"}, {"src/a.ts"});
    expectNames({"!src/**/*.spec.ts", "src/**"}, {"src/a.ts"});
}

TEST_F(InputFilesTest, AnExclusionFollowsTheRulesOfAnEntry) {
    addFiles({"src/a", "src/b/c", "src/b/d"});

    expectNames({"**", "!src/*"}, {"src/b/c", "src/b/d"});
    expectNames({"**", "!src/b"}, {"src/a"});
    expectNames({"**", "!./src/b/"}, {"src/a"});
    expectNames({"**", "!**/c"}, {"src/a", "src/b/d"});
    expectNames({"**", "!SRC"}, {"src/a", "src/b/c", "src/b/d"});
    expectNames({"src/a", "!src/a/**"}, {"src/a"});
}

TEST_F(InputFilesTest, AnExclusionOfEverythingLeavesNothing) {
    addFiles({"a"});

    expectFound({"a", "!."}, {}, {"a"});
    expectFound({"a", "!.."}, {}, {"a"});
    expectFound({"a", "!**"}, {}, {"a"});
}

TEST_F(InputFilesTest, AnExclusionMayMatchNothing) {
    addFiles({"a"});

    expectNames({"a", "!missing", "!*.md"}, {"a"});
}

TEST_F(InputFilesTest, AFileThatStartsWithAnExclamationMark) {
    addFiles({"!a", "b"});

    expectNames({"./!a"}, {"!a"});
    expectNames({"*", "!!a"}, {"b"});
}

// The Target's own Outputs.

TEST_F(InputFilesTest, OwnOutputsAreNoInputs) {
    addFiles({"dist/a", "dist2/b", "out.txt", "src/c", "src/gen/d"});

    expectNames({"**"}, {"dist2/b", "src/c"}, {"dist", "./out.txt", "src/gen/"});
}

TEST_F(InputFilesTest, AnExclamationMarkInAnOutputIsPartOfTheName) {
    addFiles({"!a", "a"});

    expectNames({"*"}, {"a"}, {"!a"});
}

// .git and .notch.

TEST_F(InputFilesTest, GitAndNotchFoldersAreNeverInputs) {
    addFiles({".git/a", ".notch/b", "sub/.git/c", "sub/.notch/d", "sub/e", "mod/.git", ".gitignore"});

    expectNames({"**"}, {".gitignore", "sub/e"});
    expectFound({".git", ".git/a", ".notch/*", "mod/.git", "sub/.notch/d"}, {}, {".git", ".git/a", ".notch/*", "mod/.git", "sub/.notch/d"});
}

TEST_F(InputFilesTest, AFileNamedNotchIsAnInput) {
    addFiles({".notch"});

    expectNames({"*"}, {".notch"});
}

TEST_F(InputFilesTest, AProjectInAFolderNamedGitWorks) {
    temp_.write("x/.git/.notch/src/a", "x");
    temp_.write("x/.git/b", "x");
    const std::filesystem::path inside = temp_.path() / "x" / ".git" / ".notch";

    const InputFiles found = findInputFiles({}, inside, entriesOf({"src", "../b", "../../.git/.notch/src/a"}), {});

    EXPECT_EQ(namesOf(found), (Texts{"../b", "src/a"}));
    EXPECT_TRUE(found.unmatched.empty());
}

// Outside the Project.

TEST_F(InputFilesTest, AnEntryMayLeadOutOfTheProject) {
    temp_.write("work/libs/src/a", "x");
    temp_.write("work/libs/.git/b", "x");
    temp_.write("lock.json", "x");

    expectNames({"../libs/**", "../../lock.json"}, {"../../lock.json", "../libs/src/a"});
}

TEST_F(InputFilesTest, APathThroughTheParentIsTheSameFile) {
    addFiles({"src/a", "src/b", "dist/c"});

    expectNames({"../api/src/a", "src/a"}, {"src/a"});
    expectNames({"../api/**", "!src/b"}, {"src/a"}, {"dist"});
    expectNames({"**", "!../*/src/b"}, {"src/a"}, {"../api/dist"});
    expectNames({"../**", "!src"}, {"dist/c"});
}

// Symlinks.

TEST_F(InputFilesTest, ASymlinkToAFileCountsWithItsContents) {
    addFiles({"real/a"});
    if (!link("real/a", "link")) GTEST_SKIP() << "cannot create a symlink";

    for (const std::string entry : {"link", "*"}) {
        const InputFiles found = find({entry});

        ASSERT_EQ(namesOf(found), Texts{"link"});
        EXPECT_EQ(found.files[0].file, root() / "link");
        EXPECT_EQ(found.files[0].link, std::nullopt);
    }
}

TEST_F(InputFilesTest, AStarDoesNotEnterASymlinkToAFolder) {
    addFiles({"real/package.json", "src/a"});
    if (!link("../real", "src/link", true)) GTEST_SKIP() << "cannot create a symlink";

    for (const std::string entry : {"src/*", "src/**", "src"}) {
        const InputFiles found = find({entry});

        ASSERT_EQ(namesOf(found), (Texts{"src/a", "src/link"})) << entry;
        EXPECT_EQ(found.files[1].link, "../real") << entry;
    }

    expectFound({"src/*/package.json"}, {}, {"src/*/package.json"});
}

TEST_F(InputFilesTest, APartWithoutAStarFollowsSymlinks) {
    addFiles({"real/a", "real/b/c"});
    if (!link("real", "link", true)) GTEST_SKIP() << "cannot create a symlink";

    expectNames({"link"}, {"link/a", "link/b/c"});
    expectNames({"link/*"}, {"link/a"});
    expectNames({"link/b/c"}, {"link/b/c"});
    expectNames({"**/link"}, {"link/a", "link/b/c"});
}

TEST_F(InputFilesTest, AnExclusionLeavesOutASymlinkToAFolder) {
    addFiles({"real/a"});
    if (!link("real", "link", true)) GTEST_SKIP() << "cannot create a symlink";

    expectNames({"**", "!link"}, {"real/a"});
    expectNames({"**", "!real"}, {"link"});
    expectNames({"**"}, {"real/a"}, {"link"});
}

TEST_F(InputFilesTest, AnExclusionMatchesTheTextOfAPathBehindASymlink) {
    addFiles({"real/a", "real/b"});
    if (!link("real", "link", true)) GTEST_SKIP() << "cannot create a symlink";

    // As an entry that includes, "*/a" doesn't enter link.
    expectNames({"link", "!*/a"}, {"link/b"});
    expectFound({"link/a", "!*/a"}, {}, {"link/a"});
    expectNames({"link", "!real/a"}, {"link/a", "link/b"});
}

TEST_F(InputFilesTest, ABrokenSymlinkCountsAsThePathItHolds) {
    if (!link("gone/x", "link")) GTEST_SKIP() << "cannot create a symlink";

    for (const std::string entry : {"link", "*"}) {
        const InputFiles found = find({entry});

        ASSERT_EQ(namesOf(found), Texts{"link"});
        EXPECT_EQ(found.files[0].link, "gone/x");
    }

    expectFound({"link/x"}, {}, {"link/x"});
}

TEST_F(InputFilesTest, ASymlinkInALoopCountsAsThePathItHolds) {
    if (!link("b", "a") || !link("a", "b")) GTEST_SKIP() << "cannot create a symlink";

    const InputFiles found = find({"*"});

    ASSERT_EQ(namesOf(found), (Texts{"a", "b"}));
    EXPECT_EQ(found.files[0].link, "b");
    EXPECT_EQ(found.files[1].link, "a");
}

TEST_F(InputFilesTest, ASymlinkToItsOwnParentFolderEnds) {
    addFiles({"src/a"});
    if (!link("..", "src/up", true)) GTEST_SKIP() << "cannot create a symlink";

    expectNames({"**"}, {"src/a", "src/up"});
    expectNames({"**/up/**/a"}, {"src/up/src/a"});
}

// What can't be read.

TEST_F(InputFilesTest, AFolderThatCannotBeListedIsUnreadable) {
    addFiles({"a", "sub/secret/x"});
    const std::filesystem::path secret = root() / "sub" / "secret";
    if (!ScopedPermissions::canCloseFolder(secret)) GTEST_SKIP() << "every folder can be read";
    const ScopedPermissions closed(secret);

    expectUnreadable(find({"missing", "a", "**"}), "sub/secret");
    expectUnreadable(find({"sub/secret"}), "sub/secret");
    expectUnreadable(find({"sub/secret/x"}), "sub/secret/x");
}

TEST_F(InputFilesTest, TheProjectRootItselfCanBeUnreadable) {
    addFiles({"a"});
    if (!ScopedPermissions::canCloseFolder(root())) GTEST_SKIP() << "every folder can be read";
    const ScopedPermissions closed(root());

    expectUnreadable(find({"*"}), ".");
}

TEST_F(InputFilesTest, TheFirstUnreadableFolderIsNamed) {
    addFiles({"b/x", "c/x", "a/z/x"});
    if (!ScopedPermissions::canCloseFolder(root() / "b")) GTEST_SKIP() << "every folder can be read";
    const ScopedPermissions closed_b(root() / "b");
    const ScopedPermissions closed_c(root() / "c");
    const ScopedPermissions closed_z(root() / "a" / "z");

    expectUnreadable(find({"**"}), "a/z");
    expectUnreadable(find({"c", "**"}), "c");
    expectUnreadable(find({"**/x", "!a"}), "b");
}

TEST_F(InputFilesTest, AFolderThatIsLeftOutIsNotOpened) {
    addFiles({"a", "secret/x", ".git/x", ".notch/x"});
    if (!ScopedPermissions::canCloseFolder(root() / "secret")) GTEST_SKIP() << "every folder can be read";
    const ScopedPermissions closed(root() / "secret");
    const ScopedPermissions closed_git(root() / ".git");
    const ScopedPermissions closed_notch(root() / ".notch");

    expectNames({"**", "!secret"}, {"a"});
    expectNames({"**", "!secret/**"}, {"a"});
    expectNames({"**", "!secret/**/*"}, {"a"});
    expectNames({"**", "!**/secret/**"}, {"a"});
    expectNames({"**"}, {"a"}, {"secret"});
    expectFound({"a", "secret/x", "!secret"}, {"a"}, {"secret/x"});
    expectFound({"a", "secret/x"}, {"a"}, {"secret/x"}, {"secret"});
}

TEST_F(InputFilesTest, AFolderThatNoEntryNeedsIsNotOpened) {
    addFiles({"a", "secret/x"});
    if (!ScopedPermissions::canCloseFolder(root() / "secret")) GTEST_SKIP() << "every folder can be read";
    const ScopedPermissions closed(root() / "secret");

    expectNames({"*"}, {"a"});
}

TEST_F(InputFilesTest, APathInAFolderThatCanOnlyBeEnteredIsTakenAsWritten) {
    addFiles({"hall/a", "hall/sub/b"});
    const std::filesystem::path hall = root() / "hall";
    if (!ScopedPermissions::canCloseFolder(hall)) GTEST_SKIP() << "every folder can be read";
    const ScopedPermissions closed(hall, std::filesystem::perms::owner_exec);

    expectNames({"hall/a", "hall/sub"}, {"hall/a", "hall/sub/b"});
    expectFound({"hall/missing"}, {}, {"hall/missing"});
    expectUnreadable(find({"hall/*"}), "hall");
}

TEST_F(InputFilesTest, ASymlinkIntoAClosedFolderIsUnreadable) {
    addFiles({"src/a"});
    temp_.write("work/secret/x", "x");
    const std::filesystem::path secret = temp_.path() / "work" / "secret";
    if (!ScopedPermissions::canCloseFolder(secret)) GTEST_SKIP() << "every folder can be read";
    if (!link("../../secret/x", "src/link")) GTEST_SKIP() << "cannot create a symlink";
    const ScopedPermissions closed(secret);

    expectUnreadable(find({"src"}), "src/link");
    expectNames({"src", "!src/link"}, {"src/a"});
}

TEST_F(InputFilesTest, AFileWithoutReadPermissionIsStillFound) {
    addFiles({"a"});
    const ScopedPermissions closed(root() / "a");

    expectNames({"*"}, {"a"});
}

}  // namespace
}  // namespace notch
