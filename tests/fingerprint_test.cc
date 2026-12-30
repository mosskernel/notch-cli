// Tests of fingerprintOf, on real files. What is stored of a Fingerprint is in
// fingerprint_store_test.cc.

#include "notch/fingerprint.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <stdlib.h>
#endif

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "notch/input_files.h"
#include "notch/process.h"
#include "notch/project.h"
#include "test_support.h"

namespace notch {
namespace {

using Texts = std::vector<std::string>;

constexpr const char *kVariable = "NOTCH_FINGERPRINT_TEST";
constexpr const char *kOtherVariable = "NOTCH_FINGERPRINT_TEST_2";

// Takes all permissions from a file for as long as it lives.
class ClosedFile {
public:
    explicit ClosedFile(std::filesystem::path path)
        : path_(std::move(path)) {
        std::filesystem::permissions(path_, std::filesystem::perms::none);
    }

    ClosedFile(const ClosedFile &) = delete;
    ClosedFile &operator=(const ClosedFile &) = delete;

    ~ClosedFile() {
        std::error_code error;
        std::filesystem::permissions(path_, std::filesystem::perms::owner_all, error);
    }

    // Whether the file can still be read, as root can, and anyone on Windows.
    bool canBeRead() const { return std::ifstream(path_).is_open(); }

private:
    std::filesystem::path path_;
};

// Makes the variable called name set but empty. ScopedEnvironmentVariable can't on
// Windows, but it does restore the variable.
void setEmpty(const char *name) {
#ifdef _WIN32
    if (SetEnvironmentVariableA(name, "") == 0) throw std::runtime_error("cannot empty the variable");
#else
    if (setenv(name, "", 1) != 0) throw std::runtime_error("cannot empty the variable");
#endif
}

// The unmatched entries: "<entry>", or "<project>: <entry>" for one of Shared Inputs.
Texts unmatchedOf(const FingerprintResult &result) {
    Texts entries;
    for (const UnmatchedInput &unmatched : result.unmatched) {
        entries.push_back(unmatched.project.empty() ? unmatched.entry : unmatched.project + ": " + unmatched.entry);
    }

    return entries;
}

Fingerprint filledWith(std::uint8_t byte) {
    Fingerprint fingerprint;
    fingerprint.fill(byte);

    return fingerprint;
}

// A Project with the files src/a and src/b, and a Target that reads all of src.
class FingerprintTest : public testing::Test {
protected:
    FingerprintTest() {
        temp_.write("api/src/a", "one");
        temp_.write("api/src/b", "two");

        target_.name = "build";
        target_.steps = {"make"};
        target_.inputs = {PathEntry{"src"}};
    }

    std::filesystem::path root() const { return temp_.path() / "api"; }

    void write(const std::string &file, const std::string &content) const { temp_.write("api/" + file, content); }

    // Creates a symlink in the Project that holds target. Returns whether that worked.
    bool link(std::filesystem::path target, const std::string &name) const {
        target.make_preferred();  // Windows doesn't follow a symlink that holds '/'
        std::error_code error;
        std::filesystem::create_symlink(target, root() / name, error);

        return !error;
    }

    FingerprintResult work() const { return fingerprintOf(projects_, root(), target_, args_, shell_, dependencies_); }

    // The Fingerprint now. Throws std::bad_optional_access when there is none.
    Fingerprint now() const { return work().fingerprint.value(); }

    // Adds a Project whose root is the folder called name, with these Shared Inputs.
    void addProject(const std::string &name, const Texts &inputs) {
        Project project;
        project.name = name;
        project.root = temp_.path() / name;
        for (const std::string &input : inputs) {
            project.inputs.push_back(PathEntry{input});
        }
        projects_.push_back(project);
    }

    TempDir temp_;
    std::vector<Project> projects_;  // where the inputs of target_ are looked up
    Target target_;
    Texts args_;
    ShellKind shell_ = ShellKind::kSh;
    std::vector<DependencyFingerprint> dependencies_;
};

TEST_F(FingerprintTest, IsTheSameWhenNothingChanged) {
    const FingerprintResult first = work();

    ASSERT_TRUE(first.fingerprint.has_value());
    EXPECT_TRUE(first.unmatched.empty());
    EXPECT_FALSE(first.unreadable.has_value());
    EXPECT_EQ(now(), first.fingerprint);
}

// Inputs.

TEST_F(FingerprintTest, ChangesWithTheContentsOfAnInput) {
    const Fingerprint before = now();

    write("src/b", "TWO");
    const Fingerprint changed = now();
    write("src/b", "two");

    EXPECT_NE(changed, before);
    EXPECT_EQ(now(), before);
}

TEST_F(FingerprintTest, ChangesWhenAnInputIsAddedRemovedOrRenamed) {
    const Fingerprint before = now();

    write("src/c", "");
    const Fingerprint added = now();
    std::filesystem::remove(root() / "src/c");
    std::filesystem::rename(root() / "src/b", root() / "src/c");
    const Fingerprint renamed = now();
    std::filesystem::remove(root() / "src/c");
    const Fingerprint removed = now();

    EXPECT_NE(added, before);
    EXPECT_NE(renamed, before);
    EXPECT_NE(removed, before);
}

TEST_F(FingerprintTest, ChangesWhenInputsSwapTheirContents) {
    const Fingerprint before = now();

    write("src/a", "two");
    write("src/b", "one");

    EXPECT_NE(now(), before);
}

TEST_F(FingerprintTest, ChangesWithAnyByteOfALargeInput) {
    const std::string content(300'000, 'x');
    write("src/a", content);
    const Fingerprint before = now();

    for (const std::size_t place : {std::size_t{0}, content.size() / 2, content.size() - 1}) {
        std::string other = content;
        other[place] = '\0';
        write("src/a", other);
        EXPECT_NE(now(), before) << place;
    }

    write("src/a", content + "x");
    EXPECT_NE(now(), before);
}

TEST_F(FingerprintTest, CoversTheBytesOfAnInputWithoutTranslation) {
    write("src/a", "x\ny");
    const Fingerprint before = now();

    write("src/a", "x\r\ny");
    const Fingerprint with_return = now();
    write("src/a", "x\ny\x1a z");  // where a text file ends on Windows
    const Fingerprint first_tail = now();
    write("src/a", "x\ny\x1a w");

    EXPECT_NE(with_return, before);
    EXPECT_NE(now(), first_tail);
}

TEST_F(FingerprintTest, ReadsAnInputWithANameOutsideAscii) {
    const std::filesystem::path name(u8"api/src/\u00e9\u4e16");
    temp_.write(name, "x");
    const Fingerprint before = now();

    temp_.write(name, "y");

    EXPECT_NE(now(), before);
}

TEST_F(FingerprintTest, CoversAnInputOutsideTheProject) {
    temp_.write("lib/x", "x");
    target_.inputs = {PathEntry{"../lib"}};
    const Fingerprint before = now();

    temp_.write("lib/x", "y");

    EXPECT_NE(now(), before);
}

TEST_F(FingerprintTest, ChangesWithTheFileBehindASymlink) {
    write("real", "x");
    if (!link("../real", "src/link")) GTEST_SKIP() << "cannot create a symlink";
    const Fingerprint before = now();
    write("real", "y");

    EXPECT_NE(now(), before);
}

TEST_F(FingerprintTest, ChangesWithThePathInABrokenSymlink) {
    if (!link("gone", "src/link")) GTEST_SKIP() << "cannot create a symlink";
    const Fingerprint before = now();

    std::filesystem::remove(root() / "src/link");
    ASSERT_TRUE(link("lost", "src/link"));

    EXPECT_NE(now(), before);
}

TEST_F(FingerprintTest, TellsASymlinkFromAFileThatHoldsItsPath) {
    if (!link("gone", "src/link")) GTEST_SKIP() << "cannot create a symlink";
    const Fingerprint as_link = now();

    std::filesystem::remove(root() / "src/link");
    write("src/link", "gone");

    EXPECT_NE(now(), as_link);
}

// The Target.

TEST_F(FingerprintTest, ChangesWithTheSteps) {
    target_.steps = {"ab", "c"};
    const Fingerprint before = now();

    for (const Texts &steps : {Texts{"ab"}, Texts{"c", "ab"}, Texts{"a", "bc"}, Texts{"abc"}, Texts{"ab", "c", ""}}) {
        target_.steps = steps;
        EXPECT_NE(now(), before) << testing::PrintToString(steps);
    }
}

TEST_F(FingerprintTest, ChangesWithTheTargetArguments) {
    args_ = {"a b", "c"};
    const Fingerprint before = now();

    for (const Texts &args : {Texts{}, Texts{"a b"}, Texts{"c", "a b"}, Texts{"a", "b", "c"}, Texts{"a b c"}, Texts{"a b", "c", ""}}) {
        args_ = args;
        EXPECT_NE(now(), before) << testing::PrintToString(args);
    }
}

TEST_F(FingerprintTest, TellsTargetArgumentsFromSteps) {
    args_ = {"x"};
    const Fingerprint as_argument = now();

    args_ = {};
    target_.steps = {"make", "x"};
    const Fingerprint as_step = now();
    target_.steps = {"make x"};

    EXPECT_NE(as_step, as_argument);
    EXPECT_NE(now(), as_argument);
}

// Without the number of Steps and of arguments, both would be the texts "make", "x" and
// nothing: an empty cwd in the one, an empty argument in the other.
TEST_F(FingerprintTest, TellsWhereTheStepsEndAndTheArgumentsStart) {
    target_.steps = {"make", "x"};
    const Fingerprint as_step = now();

    target_.steps = {"make"};
    target_.cwd = "x";
    args_ = {""};

    EXPECT_NE(now(), as_step);
}

TEST_F(FingerprintTest, ChangesWithCwd) {
    const Fingerprint before = now();

    target_.cwd = "src";
    const Fingerprint in_src = now();
    target_.cwd = "src/a";

    EXPECT_NE(in_src, before);
    EXPECT_NE(now(), in_src);
}

TEST_F(FingerprintTest, IsTheSameForCwdWithNativeSeparators) {
    target_.cwd = "src/sub";
    const Fingerprint before = now();

    target_.cwd.make_preferred();

    EXPECT_EQ(now(), before);
}

TEST_F(FingerprintTest, ChangesWithEnv) {
    target_.env = {{"A", "1"}, {"B", ""}};
    const Fingerprint before = now();

    using Env = std::map<std::string, std::string>;
    for (const Env &env : {Env{}, Env{{"A", "1"}}, Env{{"A", "2"}, {"B", ""}}, Env{{"A", ""}, {"B", "1"}}, Env{{"A1", ""}, {"B", ""}}}) {
        target_.env = env;
        EXPECT_NE(now(), before) << testing::PrintToString(env);
    }
}

TEST_F(FingerprintTest, ChangesWithTheKindOfShell) {
    const Fingerprint before = now();

    shell_ = ShellKind::kCmd;

    EXPECT_NE(now(), before);
}

// notch's environment.

TEST_F(FingerprintTest, TellsWhetherAListedVariableIsUnsetEmptyOrSet) {
    target_.inputs_env = {kVariable};
    const ScopedEnvironmentVariable restored(kVariable, std::nullopt);
    const Fingerprint unset = now();

    setEmpty(kVariable);
    const Fingerprint empty = now();
    const ScopedEnvironmentVariable one(kVariable, "1");
    const Fingerprint set = now();
    const ScopedEnvironmentVariable two(kVariable, "2");

    EXPECT_NE(empty, unset);
    EXPECT_NE(set, unset);
    EXPECT_NE(set, empty);
    EXPECT_NE(now(), set);
}

TEST_F(FingerprintTest, TellsWhichListedVariableHasTheValue) {
    target_.inputs_env = {kVariable, kOtherVariable};
    const ScopedEnvironmentVariable first(kVariable, "x");
    const ScopedEnvironmentVariable second(kOtherVariable, std::nullopt);
    const Fingerprint before = now();

    const ScopedEnvironmentVariable first_unset(kVariable, std::nullopt);
    const ScopedEnvironmentVariable second_set(kOtherVariable, "x");

    EXPECT_NE(now(), before);
}

// Without a mark for what is unset, both would be the first name and twice the second one.
TEST_F(FingerprintTest, TellsAValueFromTheNameOfTheNextVariable) {
    target_.inputs_env = {kVariable, kOtherVariable};
    const ScopedEnvironmentVariable first(kVariable, kOtherVariable);
    const ScopedEnvironmentVariable second(kOtherVariable, std::nullopt);
    const Fingerprint before = now();

    const ScopedEnvironmentVariable first_unset(kVariable, std::nullopt);
    const ScopedEnvironmentVariable second_set(kOtherVariable, kOtherVariable);

    EXPECT_NE(now(), before);
}

TEST_F(FingerprintTest, IgnoresAVariableThatIsNotListed) {
    target_.inputs_env = {kVariable};
    const ScopedEnvironmentVariable unset(kOtherVariable, std::nullopt);
    const Fingerprint before = now();

    const ScopedEnvironmentVariable set(kOtherVariable, "1");

    EXPECT_EQ(now(), before);
}

// Dependencies.

TEST_F(FingerprintTest, ChangesWithTheDependencies) {
    dependencies_ = {{{"api", "gen"}, filledWith(1)}};
    const Fingerprint before = now();

    using Dependencies = std::vector<DependencyFingerprint>;
    const std::vector<Dependencies> others = {
            {},
            {{{"api", "gen"}, filledWith(2)}},
            {{{"api", "lib"}, filledWith(1)}},
            {{{"web", "gen"}, filledWith(1)}},
            {{{"api", "gen"}, filledWith(1)}, {{"api", "lib"}, filledWith(1)}},
    };

    for (std::size_t i = 0; i < others.size(); ++i) {
        dependencies_ = others[i];
        EXPECT_NE(now(), before) << i;
    }
}

TEST_F(FingerprintTest, TellsWhichDependencyHasWhichFingerprint) {
    dependencies_ = {{{"api", "gen"}, filledWith(1)}, {{"api", "lib"}, filledWith(2)}};
    const Fingerprint before = now();

    dependencies_ = {{{"api", "gen"}, filledWith(2)}, {{"api", "lib"}, filledWith(1)}};

    EXPECT_NE(now(), before);
}

// What it doesn't cover.

TEST_F(FingerprintTest, IgnoresTheOrderOfDependenciesAndVariables) {
    const ScopedEnvironmentVariable first(kVariable, "1");
    const ScopedEnvironmentVariable second(kOtherVariable, "2");
    target_.inputs_env = {kVariable, kOtherVariable};
    dependencies_ = {{{"api", "gen"}, filledWith(1)}, {{"lib", "build"}, filledWith(2)}};
    const Fingerprint before = now();

    target_.inputs_env = {kOtherVariable, kVariable};
    dependencies_ = {{{"lib", "build"}, filledWith(2)}, {{"api", "gen"}, filledWith(1)}};

    EXPECT_EQ(now(), before);
}

TEST_F(FingerprintTest, IgnoresTheTimeAndPermissionsOfAnInput) {
    const Fingerprint before = now();

    const std::filesystem::path file = root() / "src/a";
    std::filesystem::last_write_time(file, std::filesystem::last_write_time(file) - std::chrono::hours(48));
    std::filesystem::permissions(file, std::filesystem::perms::owner_exec, std::filesystem::perm_options::add);
    std::filesystem::permissions(file, std::filesystem::perms::owner_write, std::filesystem::perm_options::remove);
    const Fingerprint after = now();
    std::filesystem::permissions(file, std::filesystem::perms::owner_all);  // Windows can't remove a read-only file

    EXPECT_EQ(after, before);
}

TEST_F(FingerprintTest, IgnoresTheDescriptionAndTheTextOfInputsAndOutputs) {
    const Fingerprint before = now();

    target_.description = "Build it";
    target_.inputs = {PathEntry{"src/b", 7, 3}, PathEntry{"src/*", 8, 3}, PathEntry{"!none", 9, 3}};
    target_.outputs = {PathEntry{"dist"}};

    EXPECT_EQ(now(), before);
}

TEST_F(FingerprintTest, IgnoresTheLocationOfTheProject) {
    const std::filesystem::path copy = temp_.path() / "elsewhere" / "copy";
    std::filesystem::create_directories(copy.parent_path());
    std::filesystem::copy(root(), copy, std::filesystem::copy_options::recursive);

    EXPECT_EQ(fingerprintOf({}, copy, target_, args_, shell_, dependencies_).fingerprint, now());
}

// Shared Inputs.

TEST_F(FingerprintTest, IsTheSameWhenEntriesMoveToTheProject) {
    write("src/a.spec", "test");
    write("extra", "more");
    target_.inputs = {PathEntry{"src"}, PathEntry{"extra"}, PathEntry{"!**/*.spec"}};
    const Fingerprint before = now();

    addProject("api", {"src", "!**/*.spec"});
    target_.inputs = {PathEntry{"@api"}, PathEntry{"extra"}};
    const Fingerprint some_moved = now();
    projects_.clear();
    addProject("api", {"src", "extra", "!**/*.spec"});
    target_.inputs = {PathEntry{"@api"}};
    const Fingerprint all_moved = now();

    EXPECT_EQ(some_moved, before);
    EXPECT_EQ(all_moved, before);
}

TEST_F(FingerprintTest, IsTheSameWhenEntriesMoveToAnotherProject) {
    temp_.write("lib/src/a", "three");
    target_.inputs = {PathEntry{"src"}, PathEntry{"../lib/src"}};
    const Fingerprint before = now();

    addProject("lib", {"src"});
    target_.inputs = {PathEntry{"src"}, PathEntry{"@lib"}};

    EXPECT_EQ(now(), before);
}

TEST_F(FingerprintTest, ChangesWithAFileOfAnIncludedProject) {
    temp_.write("lib/src/a", "three");
    addProject("api", {"src", "@lib"});
    addProject("lib", {"src"});
    target_.inputs = {PathEntry{"@api"}};
    const Fingerprint before = now();

    temp_.write("lib/src/a", "THREE");
    const Fingerprint changed = now();
    temp_.write("lib/src/a", "three");
    const Fingerprint restored = now();
    temp_.write("lib/src/b", "");

    EXPECT_NE(changed, before);
    EXPECT_EQ(restored, before);
    EXPECT_NE(now(), before);
}

// No Fingerprint.

TEST_F(FingerprintTest, PassesOnTheEntriesWithoutAMatch) {
    target_.inputs = {PathEntry{"none"}, PathEntry{"src"}, PathEntry{"*.ts"}};

    const FingerprintResult result = work();

    EXPECT_FALSE(result.fingerprint.has_value());
    EXPECT_EQ(unmatchedOf(result), (Texts{"none", "*.ts"}));
    EXPECT_FALSE(result.unreadable.has_value());
}

TEST_F(FingerprintTest, NamesTheFirstInputThatCannotBeRead) {
    write("src/c", "three");
    const ClosedFile last(root() / "src/c");
    const ClosedFile first(root() / "src/b");
    if (first.canBeRead()) GTEST_SKIP() << "every file can be read";

    const FingerprintResult result = work();

    EXPECT_FALSE(result.fingerprint.has_value());
    EXPECT_TRUE(result.unmatched.empty());
    ASSERT_TRUE(result.unreadable.has_value());
    EXPECT_EQ(result.unreadable->path, "src/b");
    EXPECT_EQ(result.unreadable->reason, "Permission denied");
}

TEST_F(FingerprintTest, DoesNotReadContentsWhenAnEntryHasNoMatch) {
    target_.inputs.push_back(PathEntry{"none"});
    const ClosedFile closed(root() / "src/a");
    if (closed.canBeRead()) GTEST_SKIP() << "every file can be read";

    const FingerprintResult result = work();

    EXPECT_EQ(unmatchedOf(result), Texts{"none"});
    EXPECT_FALSE(result.unreadable.has_value());
}

TEST_F(FingerprintTest, PassesOnAFolderThatCannotBeRead) {
    write("src/sub/x", "x");
    const ClosedFile closed(root() / "src/sub");
    std::error_code error;
    const std::filesystem::directory_iterator entry(root() / "src/sub", error);
    if (!error) GTEST_SKIP() << "every folder can be read";

    const FingerprintResult result = work();

    EXPECT_FALSE(result.fingerprint.has_value());
    ASSERT_TRUE(result.unreadable.has_value());
    EXPECT_EQ(result.unreadable->path, "src/sub");
}

}  // namespace
}  // namespace notch
