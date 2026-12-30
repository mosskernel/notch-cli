// Tests of findInputFiles, against real folders.

#include "notch/input_files.h"

#ifndef _WIN32
#include <sys/stat.h>
#endif

#include <cstddef>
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

    // Creates these files in work, next to the Project, with their folders.
    void addWorkFiles(const Texts &files) const {
        for (const std::string &file : files) {
            temp_.write("work/" + file, "x");
        }
    }

    // Adds a Project in work/<folder> with these Shared Inputs, which find then knows.
    void addProject(const std::string &name, const std::string &folder, const Texts &inputs) {
        Project project;
        project.root = temp_.mkdir("work/" + folder);
        project.file = project.root / kProjectFileName;
        project.name = name;
        project.inputs = entriesOf(inputs);
        projects_.push_back(std::move(project));
    }

    // Adds the Project of the Target, "app" in work/api, with these Shared Inputs.
    void addApp(const Texts &inputs) { addProject("app", "api", inputs); }

    InputFiles find(const Texts &inputs, const Texts &outputs = {}) const {
        return findInputFiles(projects_, root(), entriesOf(inputs), entriesOf(outputs));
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
    std::vector<Project> projects_;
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

// Shared Inputs of the Target's own Project.

TEST_F(InputFilesTest, AProjectEntryStandsForItsSharedInputs) {
    addFiles({"src/a", "src/b", "extra", "other"});
    addApp({"src", "!src/b"});

    expectNames({"@app"}, {"src/a"});
    expectNames({"@app", "extra"}, {"extra", "src/a"});
}

TEST_F(InputFilesTest, SharedInputsThatNoEntryNamesDoNothing) {
    addFiles({"a", "b"});
    addApp({"a", "missing"});

    expectNames({"b"}, {"b"});
    expectNames({}, {});
}

TEST_F(InputFilesTest, AnExclusionLeavesOutWhatAProjectEntryBringsInWhateverTheOrder) {
    addFiles({"a.ts", "a.spec.ts", "src/b.ts", "src/b.spec.ts"});
    addApp({"**"});

    expectNames({"@app", "!**/*.spec.ts"}, {"a.ts", "src/b.ts"});
    expectNames({"!**/*.spec.ts", "@app"}, {"a.ts", "src/b.ts"});
}

TEST_F(InputFilesTest, AListCanAddBackWhatOneItIncludesLeavesOut) {
    addFiles({"a", "gen/b", "gen/c"});
    addApp({"**", "!gen"});

    expectNames({"@app", "gen/b"}, {"a", "gen/b"});
    expectNames({"gen/b", "@app"}, {"a", "gen/b"});
}

TEST_F(InputFilesTest, OwnOutputsAreNoInputsThroughSharedInputs) {
    addFiles({"a", "dist/b", "other/c"});
    addApp({"**"});

    expectNames({"@app"}, {"a", "other/c"}, {"dist"});
}

TEST_F(InputFilesTest, MovingEntriesToSharedInputsGivesTheSameFiles) {
    addFiles({"a.ts", "a.spec.ts", "lib/b.ts", "lib/b.spec.ts", "node_modules/c.ts"});
    const Texts inputs{"**/*.ts", "!node_modules", "!lib/*.spec.ts"};
    const Texts before = namesOf(find(inputs));
    addApp(inputs);

    expectNames({"@app"}, before);
}

TEST_F(InputFilesTest, ADotBeforeAnAtSignMakesItAPath) {
    addFiles({"@app", "@scope/a", "b"});
    addApp({"b"});

    expectNames({"./@app"}, {"@app"});
    expectNames({"./@scope/*"}, {"@scope/a"});
    expectNames({"**", "!./@app"}, {"@scope/a", "b"});
    expectNames({"@app", "./@app"}, {"@app", "b"});
}

// Shared Inputs of other Projects.

TEST_F(InputFilesTest, EntriesAreRelativeToTheProjectWhoseListTheyAreIn) {
    addFiles({"src/a", "src/only-api"});
    addWorkFiles({"libs/contracts/src/a", "libs/contracts/b", "lock"});
    addProject("contracts", "libs/contracts", {"src", "../../lock"});

    const InputFiles found = find({"@contracts"});

    EXPECT_EQ(namesOf(found), (Texts{"../libs/contracts/src/a", "../lock"}));
    ASSERT_EQ(found.files.size(), 2u);
    EXPECT_EQ(found.files[0].file, temp_.path() / "work" / "libs" / "contracts" / "src" / "a");
    EXPECT_TRUE(found.unmatched.empty());
}

TEST_F(InputFilesTest, SharedInputsIncludeOthersThroughSeveralProjects) {
    addFiles({"a"});
    addWorkFiles({"one/b", "two/c"});
    addApp({"a", "@one"});
    addProject("one", "one", {"@two"});
    addProject("two", "two", {"c"});

    expectNames({"@app"}, {"../two/c", "a"});
}

TEST_F(InputFilesTest, AnExclusionIsRelativeToItsOwnProject) {
    addFiles({"a.ts", "a.spec.ts"});
    addWorkFiles({"libs/contracts/b.ts", "libs/contracts/b.spec.ts", "libs/contracts/sub/c.spec.ts"});
    addProject("contracts", "libs/contracts", {"**"});
    addApp({"**", "@contracts", "!../libs/**/*.spec.ts"});

    expectNames({"@app"}, {"../libs/contracts/b.ts", "a.spec.ts", "a.ts"});
    expectNames({"@contracts", "!**/*.spec.ts"},
                {"../libs/contracts/b.spec.ts", "../libs/contracts/b.ts", "../libs/contracts/sub/c.spec.ts"});
    expectNames({"@app", "!../libs"}, {"a.spec.ts", "a.ts"});
}

TEST_F(InputFilesTest, AnExclusionMayStartBelowOrAboveWhereAnEntryStarts) {
    addFiles({"a"});
    addWorkFiles({"libs/one/b", "libs/one/gen/c", "libs/two/d"});
    addProject("one", "libs/one", {"../**", "@two"});
    addProject("two", "libs/two", {"../../libs/*/*"});

    expectNames({"@one", "!../libs/one/gen"}, {"../libs/one/b", "../libs/two/d"});
    expectNames({"@one", "!../*/one"}, {"../libs/two/d"});
    expectNames({"@one", "!../**/gen/**", "!../libs/*/d"}, {"../libs/one/b"});
    expectNames({"@two", "!../libs/two/."}, {"../libs/one/b"});
}

TEST_F(InputFilesTest, AFileFoundThroughSeveralProjectsIsGivenOnce) {
    addWorkFiles({"base/a", "lock"});
    addProject("left", "left", {"@base", "../lock"});
    addProject("right", "right", {"@base", "../lock"});
    addProject("base", "base", {"**"});

    expectNames({"@left", "@right", "../base/a"}, {"../base/a", "../lock"});
}

TEST_F(InputFilesTest, AnExclusionOnOneWayLeavesTheOtherWayAlone) {
    addWorkFiles({"base/a", "base/b", "base/gen/c"});
    addProject("left", "left", {"@base", "!../base/b", "!../base/gen"});
    addProject("right", "right", {"@base"});
    addProject("half", "half", {"@base", "!../base/gen"});
    addProject("base", "base", {"**"});

    expectNames({"@left", "@right"}, {"../base/a", "../base/b", "../base/gen/c"});
    expectNames({"@right", "@left"}, {"../base/a", "../base/b", "../base/gen/c"});
    expectNames({"@left", "@half"}, {"../base/a", "../base/b"});
    expectNames({"@left"}, {"../base/a"});
}

TEST_F(InputFilesTest, GitAndNotchFoldersCountFromTheProjectOfTheEntry) {
    addWorkFiles({".git/lib/a", ".git/lib/.git/b", ".git/lib/.notch/c", ".git/lib/sub/.git"});
    addProject("lib", ".git/lib", {"**"});

    expectNames({"@lib"}, {"../.git/lib/a"});
    expectFound({"../.git/lib/a"}, {}, {"../.git/lib/a"});
}

TEST_F(InputFilesTest, SymlinksInSharedInputsFollowTheSameRules) {
    addFiles({"real/a"});
    if (!link("gone", "broken") || !link("real", "folder", true)) GTEST_SKIP() << "cannot create a symlink";
    addApp({"*", "folder/a"});

    expectNames({"@app"}, {"broken", "folder", "folder/a"});
    expectNames({"@app", "!broken"}, {"folder", "folder/a"});
    expectNames({"@app", "!folder"}, {"broken"});
    expectNames({"@app", "!b*", "!f*"}, {"folder/a"});
}

TEST_F(InputFilesTest, StackedDiamondsAreFollowedOnce) {
    constexpr int kLayers = 20;
    for (int layer = 0; layer < kLayers; ++layer) {
        const std::string number = std::to_string(layer);
        const std::string next = "@top" + std::to_string(layer + 1);
        addProject("top" + number, "top" + number, {"@left" + number, "@right" + number});
        addProject("left" + number, "left" + number, {next, "missing"});
        addProject("right" + number, "right" + number, {next});
    }
    addProject("top" + std::to_string(kLayers), "base", {"**"});
    addWorkFiles({"base/a", "base/b"});

    const InputFiles found = find({"@top0", "!../base/b"});

    EXPECT_EQ(namesOf(found), Texts{"../base/a"});
    EXPECT_EQ(found.unmatched.size(), static_cast<std::size_t>(kLayers));
}

// Entries of Shared Inputs without a match.

TEST_F(InputFilesTest, UnmatchedEntriesNameTheProjectWhoseListTheyAreIn) {
    addFiles({"a"});
    addWorkFiles({"lib/b"});
    addApp({"gone", "@lib", "a"});
    addProject("lib", "lib", {"b", "gone", "*.ts"});

    expectFound({"missing", "@app", "last"}, {"../lib/b", "a"}, {"missing", "app: gone", "lib: gone", "lib: *.ts", "last"});
}

TEST_F(InputFilesTest, AnEntryThatItsOwnListLeavesOutHasNoMatch) {
    addFiles({"a", "gen/b"});
    addApp({"a", "gen/*", "!gen"});

    expectFound({"@app"}, {"a"}, {"app: gen/*"});
    expectFound({"@app", "gen/b"}, {"a", "gen/b"}, {"app: gen/*"});
    expectFound({"@app", "!gen"}, {"a"}, {"app: gen/*"});
}

TEST_F(InputFilesTest, UnmatchedEntriesOfAListReachedTwiceComeOnceAtItsFirstPlace) {
    addProject("left", "left", {"@base", "x"});
    addProject("right", "right", {"y", "@base"});
    addProject("base", "base", {"gone"});

    expectFound({"@left", "@right", "z"}, {},
                {"base: gone", "left: @base", "left: x", "@left", "right: y", "right: @base", "@right", "z"});
}

TEST_F(InputFilesTest, AProjectEntryIsUnmatchedWhenItsOwnListLeavesNothingOfIt) {
    addFiles({"a"});
    addWorkFiles({"lib/b"});
    addApp({"a", "@lib", "!../lib"});
    addProject("lib", "lib", {"**"});

    expectFound({"@app"}, {"a"}, {"app: @lib"});
    expectFound({"@app", "!**"}, {}, {"app: @lib", "@app"});
    expectFound({"@lib", "a"}, {"a"}, {"@lib"}, {"../lib"});
    // The other way does bring it in, which changes nothing for the entry.
    expectFound({"@app", "@lib"}, {"../lib/b", "a"}, {"app: @lib"});
}

TEST_F(InputFilesTest, WhatOnlyTheTargetLeavesOutIsAMatchOfTheSharedEntry) {
    addFiles({"a", "b.ts", "src/c.ts", "src/d.ts"});
    addApp({"a", "b.ts", "src/*.ts"});

    expectNames({"@app", "!b.ts"}, {"a", "src/c.ts", "src/d.ts"});
    expectNames({"@app", "!*.ts"}, {"a", "src/c.ts", "src/d.ts"});
    expectNames({"@app", "!src"}, {"a", "b.ts"});
    expectNames({"@app", "!src/**"}, {"a", "b.ts"});
    expectNames({"@app", "!**/*.ts"}, {"a"});
    expectNames({"@app"}, {"a"}, {"b.ts", "src"});
}

TEST_F(InputFilesTest, AnEntryThatLeadsToWhatTheTargetLeavesOutNeedsNoFileThere) {
    addFiles({"a", "e2e/readme"});
    addApp({"a", "e2e/**/*.spec.ts"});

    expectFound({"@app"}, {"a"}, {"app: e2e/**/*.spec.ts"});
    expectNames({"@app", "!e2e"}, {"a"});
    expectNames({"@app", "!e2e/**"}, {"a"});
    expectNames({"@app"}, {"a"}, {"e2e"});
    // Files are left out here, but not the folder, so that is looked at.
    expectFound({"@app", "!e2e/*.spec.ts"}, {"a"}, {"app: e2e/**/*.spec.ts"});
}

TEST_F(InputFilesTest, WhatTheTargetLeavesOutNeedNotExist) {
    addFiles({"a", "file"});
    addApp({"a", "e2e/*.ts", "deep/er/e2e/x", "gone.ts", "file/sub/x"});
    const Texts all{"app: e2e/*.ts", "app: deep/er/e2e/x", "app: gone.ts", "app: file/sub/x"};

    expectFound({"@app"}, {"a"}, all);
    expectNames({"@app", "!e2e", "!deep/er/e2e", "!gone.ts", "!file/sub"}, {"a"});
    expectNames({"@app", "!e2e/**", "!deep/**/x", "!*.ts", "!file/*/x"}, {"a"});
    expectNames({"@app", "!**/e2e/**", "!**/*.ts", "!file"}, {"a"});
    expectFound({"@app", "!other", "!deep/*.ts"}, {"a"}, all);
}

TEST_F(InputFilesTest, AFolderEntryThatDoesNotExistCountsWhenTheTargetLeavesOutAllInIt) {
    addFiles({"a"});
    addApp({"a", "e2e"});

    expectNames({"@app", "!e2e/**"}, {"a"});
}

TEST_F(InputFilesTest, APartWithAStarOnlyLeadsToNamesThatAreThere) {
    addFiles({"a", "one/x"});
    addApp({"a", "*/e2e/x", "t*"});

    expectFound({"@app", "!one/e2e"}, {"a"}, {"app: t*"});
    expectFound({"@app", "!two", "!two/e2e"}, {"a"}, {"app: */e2e/x", "app: t*"});
}

TEST_F(InputFilesTest, AnExcludedFileIsNoMatchForAnEntryThatNeedsAFolderThere) {
    addFiles({"a", "readme.md", "e2e/x"});
    addApp({"a", "**/*.spec.ts", "*/gone"});
    const Texts both{"app: **/*.spec.ts", "app: */gone"};

    expectFound({"@app"}, {"a"}, both);
    expectFound({"@app", "!readme.md"}, {"a"}, both);
    expectFound({"@app"}, {"a"}, both, {"readme.md"});
    expectFound({"@app", "!gone.spec.ts"}, {"a"}, both);
    expectNames({"@app", "!e2e"}, {"a"});
}

TEST_F(InputFilesTest, AnExcludedFolderIsNoMatchForAnEntryThatOnlyMatchesFilesThere) {
    addFiles({"b", "ab/x"});
    addApp({"b", "a*", "**/a*"});
    const Texts both{"app: a*", "app: **/a*"};

    expectFound({"@app"}, {"b"}, both);
    expectFound({"@app", "!a*"}, {"b"}, both);
    // The second entry could match a file in the folder.
    expectFound({"@app", "!ab"}, {"b"}, {"app: a*"});

    addFiles({"ac"});
    expectNames({"@app", "!a*", "!**/a*"}, {"b"});
}

TEST_F(InputFilesTest, AnExcludedSymlinkIsAMatchWhateverItLeadsTo) {
    addFiles({"b", "file", "folder/x"});
    if (!link("file", "to_file") || !link("folder", "to_folder", true)) GTEST_SKIP() << "cannot create a symlink";

    addApp({"b", "to_*", "to_*/gone"});

    expectFound({"@app"}, {"b", "to_file", "to_folder"}, {"app: to_*/gone"});
    expectNames({"@app", "!to_file", "!to_folder"}, {"b"});
    expectNames({"@app", "!to_file"}, {"b", "to_folder"});
    expectNames({"@app", "!to_folder"}, {"b", "to_file"});
}

TEST_F(InputFilesTest, AProjectWhoseFolderTheTargetLeavesOutGivesOnlyTheWarningOfItsEntry) {
    addFiles({"a"});
    addApp({"a", "@lib"});
    addProject("lib", "lib", {"gone", "../lock"});
    addWorkFiles({"lock"});

    expectNames({"@app", "!../lib"}, {"../lock", "a"});
    expectNames({"@app", "!../lib", "!../lock"}, {"a"});
    expectFound({"@lib", "!../lib", "!../lock"}, {}, {"@lib"});
}

TEST_F(InputFilesTest, AnEntryIsCheckedWhenOneWayLeadsToIt) {
    addProject("left", "left", {"@base", "!../base/e2e"});
    addProject("right", "right", {"@base"});
    addProject("base", "base", {"a", "e2e/x"});
    addWorkFiles({"base/a"});

    expectNames({"@left"}, {"../base/a"});
    expectFound({"@left", "@right"}, {"../base/a"}, {"base: e2e/x"});
    expectNames({"@left", "@right", "!../base/e2e"}, {"../base/a"});
}

// Shared Inputs that can't be read.

TEST_F(InputFilesTest, AFolderThatEveryWayLeavesOutIsNotOpened) {
    addFiles({"a"});
    addWorkFiles({"base/b", "base/secret/x"});
    const std::filesystem::path secret = temp_.path() / "work" / "base" / "secret";
    if (!ScopedPermissions::canCloseFolder(secret)) GTEST_SKIP() << "every folder can be read";
    const ScopedPermissions closed(secret);
    addProject("own", "base", {"**", "!secret"});
    addProject("base", "base", {"**", "secret/x"});
    addProject("left", "left", {"@base", "!../base/secret"});
    addProject("right", "right", {"@base"});

    expectNames({"@own"}, {"../base/b"});
    expectNames({"@base", "!../base/secret"}, {"../base/b"});
    expectNames({"@base"}, {"../base/b"}, {"../base/secret"});
    expectNames({"@left"}, {"../base/b"});
    expectNames({"@left", "@right", "!../base/secret/**"}, {"../base/b"});
    expectUnreadable(find({"@left", "@right"}), "../base/secret");
    expectUnreadable(find({"@right", "@left"}), "../base/secret");
    expectUnreadable(find({"missing", "@base"}), "../base/secret");
}

TEST_F(InputFilesTest, AProjectRootThatTheTargetLeavesOutIsNotOpened) {
    addFiles({"a"});
    addWorkFiles({"lib/b"});
    const std::filesystem::path lib = temp_.path() / "work" / "lib";
    if (!ScopedPermissions::canCloseFolder(lib)) GTEST_SKIP() << "every folder can be read";
    addApp({"a", "@lib"});
    addProject("lib", "lib", {"**", "b"});
    const ScopedPermissions closed(lib);

    expectNames({"@app", "!../lib"}, {"a"});
    expectUnreadable(find({"@app"}), "../lib");
}

TEST_F(InputFilesTest, TheFirstUnreadableFolderFollowsTheOrderOfTheLists) {
    addFiles({"z/x"});
    addWorkFiles({"lib/y/x"});
    const std::filesystem::path inner = temp_.path() / "work" / "lib" / "y";
    if (!ScopedPermissions::canCloseFolder(inner)) GTEST_SKIP() << "every folder can be read";
    addProject("lib", "lib", {"**"});
    const ScopedPermissions closed_inner(inner);
    const ScopedPermissions closed_own(root() / "z");

    expectUnreadable(find({"@lib", "z"}), "../lib/y");
    expectUnreadable(find({"z", "@lib"}), "z");
}

}  // namespace
}  // namespace notch
