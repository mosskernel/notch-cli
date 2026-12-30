// Tests of what fingerprint_store.cc implements of notch/fingerprint.h.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "notch/files.h"
#include "notch/fingerprint.h"
#include "test_support.h"

namespace notch {
namespace {

// A Fingerprint whose bytes all differ, and that differs for each first.
Fingerprint fingerprintFrom(std::uint8_t first) {
    Fingerprint fingerprint{};
    for (std::size_t i = 0; i < fingerprint.size(); ++i) {
        fingerprint[i] = static_cast<std::uint8_t>(first + i * 7);
    }

    return fingerprint;
}

Target targetWith(std::string name, const std::vector<std::string> &outputs = {}) {
    Target target;
    target.name = std::move(name);
    for (const std::string &output : outputs) {
        target.outputs.push_back({.text = output});
    }

    return target;
}

// Takes the write permission of a folder away for as long as it lives.
class ScopedReadOnlyFolder {
public:
    explicit ScopedReadOnlyFolder(std::filesystem::path folder)
        : folder_(std::move(folder)) {
        std::filesystem::permissions(folder_, std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec);
    }

    ScopedReadOnlyFolder(const ScopedReadOnlyFolder &) = delete;
    ScopedReadOnlyFolder &operator=(const ScopedReadOnlyFolder &) = delete;

    ~ScopedReadOnlyFolder() {
        std::error_code ignored;
        std::filesystem::permissions(folder_, std::filesystem::perms::owner_all, ignored);
    }

    // Whether files can be made in it all the same, as on Windows and by a superuser.
    bool isWritable() const {
        std::error_code error;
        const std::filesystem::path probe = folder_ / "probe";
        const bool created = std::filesystem::create_directory(probe, error);
        std::filesystem::remove(probe, error);

        return created;
    }

private:
    std::filesystem::path folder_;
};

class FingerprintStoreTest : public testing::Test {
protected:
    const std::filesystem::path &root() const { return temp_.path(); }
    std::filesystem::path folder() const { return root() / ".notch"; }

    // Stores fingerprint for the Target called name, which must work.
    void store(std::string_view name, const Fingerprint &fingerprint) const {
        const std::optional<StoreProblem> problem = storeFingerprint(root(), name, fingerprint);

        ASSERT_FALSE(problem) << problem->path << ": " << problem->reason;
    }

    // The files in .notch, without the .gitignore, sorted.
    std::vector<std::filesystem::path> storedFiles() const {
        std::vector<std::filesystem::path> files;
        for (const auto &entry : std::filesystem::directory_iterator(folder())) {
            if (entry.path().filename() != ".gitignore") {
                files.push_back(entry.path());
            }
        }
        std::sort(files.begin(), files.end());

        return files;
    }

    // The one file in .notch that isn't the .gitignore.
    std::filesystem::path storedFile() const {
        const std::vector<std::filesystem::path> files = storedFiles();
        EXPECT_EQ(files.size(), 1u);

        return files.empty() ? folder() / "none" : files.front();
    }

    TempDir temp_;
    const Fingerprint fingerprint_ = fingerprintFrom(1);
};

// Storing and comparing.

TEST_F(FingerprintStoreTest, AStoredFingerprintMakesTheTargetUpToDate) {
    store("build", fingerprint_);

    EXPECT_TRUE(isUpToDate(root(), targetWith("build"), fingerprint_));
}

TEST_F(FingerprintStoreTest, WithoutAStoredFingerprintATargetIsNotUpToDateAndNothingIsCreated) {
    EXPECT_FALSE(isUpToDate(root(), targetWith("build"), fingerprint_));
    EXPECT_TRUE(std::filesystem::is_empty(root()));
}

TEST_F(FingerprintStoreTest, AFingerprintThatDiffersInAnyByteIsAnother) {
    store("build", fingerprint_);

    for (std::size_t i = 0; i < fingerprint_.size(); ++i) {
        Fingerprint other = fingerprint_;
        other[i] ^= 1;
        EXPECT_FALSE(isUpToDate(root(), targetWith("build"), other)) << "byte " << i;
    }
}

TEST_F(FingerprintStoreTest, StoringAgainReplacesTheEarlierOne) {
    store("build", fingerprint_);

    store("build", fingerprintFrom(2));

    EXPECT_TRUE(isUpToDate(root(), targetWith("build"), fingerprintFrom(2)));
    EXPECT_FALSE(isUpToDate(root(), targetWith("build"), fingerprint_));
    EXPECT_EQ(storedFiles().size(), 1u);
}

TEST_F(FingerprintStoreTest, EachTargetHasItsOwn) {
    const std::vector<std::string> names = {"test", "test:unit", "test-unit", "test_unit", "test::unit", "test:", "test-", "con", "nul", "com1", "0"};
    for (std::size_t i = 0; i < names.size(); ++i) {
        store(names[i], fingerprintFrom(static_cast<std::uint8_t>(i)));
    }

    for (std::size_t i = 0; i < names.size(); ++i) {
        EXPECT_TRUE(isUpToDate(root(), targetWith(names[i]), fingerprintFrom(static_cast<std::uint8_t>(i)))) << names[i];
    }
    EXPECT_EQ(storedFiles().size(), names.size());
}

TEST_F(FingerprintStoreTest, FileNamesWorkOnWindows) {
    store("test:unit", fingerprint_);
    store("con", fingerprint_);

    for (const std::filesystem::path &file : storedFiles()) {
        const std::string name = file.filename().string();
        EXPECT_EQ(name.find_first_of("<>:\"/\\|?*"), std::string::npos) << name;
        EXPECT_NE(file.stem(), "con");
    }
}

// The folder.

TEST_F(FingerprintStoreTest, StoringCreatesAFolderThatGitIgnores) {
    store("build", fingerprint_);

    EXPECT_EQ(readFile(folder() / ".gitignore"), "*\n");
}

TEST_F(FingerprintStoreTest, StoringAddsAMissingGitignoreToAnExistingFolder) {
    temp_.mkdir(".notch");

    store("build", fingerprint_);

    EXPECT_EQ(readFile(folder() / ".gitignore"), "*\n");
}

TEST_F(FingerprintStoreTest, StoringLeavesAnExistingGitignoreAlone) {
    temp_.write(".notch/.gitignore", "# mine\n");

    store("build", fingerprint_);

    EXPECT_EQ(readFile(folder() / ".gitignore"), "# mine\n");
}

TEST_F(FingerprintStoreTest, ADeletedFolderCountsAsNoneAndComesBack) {
    store("build", fingerprint_);
    std::filesystem::remove_all(folder());

    EXPECT_FALSE(isUpToDate(root(), targetWith("build"), fingerprint_));
    store("build", fingerprint_);
    EXPECT_TRUE(isUpToDate(root(), targetWith("build"), fingerprint_));
}

// Damage.

TEST_F(FingerprintStoreTest, ADamagedFingerprintCountsAsNone) {
    store("build", fingerprint_);
    const std::filesystem::path file = storedFile();
    const std::string content = readFile(file);
    std::string changed = content;
    changed.front() = '#';

    const std::vector<std::string> damaged = {"", content.substr(0, content.size() / 2), content.substr(0, content.size() - 1), content.substr(1), content + "x", content + content, changed, std::string("\0\xff\r\n random", 11)};
    for (const std::string &damage : damaged) {
        writeFileAtomically(file, damage);
        EXPECT_FALSE(isUpToDate(root(), targetWith("build"), fingerprint_)) << damage;
    }
}

TEST_F(FingerprintStoreTest, StoringReplacesADamagedFingerprint) {
    store("build", fingerprint_);
    writeFileAtomically(storedFile(), "damaged");

    store("build", fingerprint_);

    EXPECT_TRUE(isUpToDate(root(), targetWith("build"), fingerprint_));
}

TEST_F(FingerprintStoreTest, AFolderInPlaceOfTheFingerprintCountsAsNone) {
    store("build", fingerprint_);
    const std::filesystem::path file = storedFile();
    std::filesystem::remove(file);
    std::filesystem::create_directory(file);

    EXPECT_FALSE(isUpToDate(root(), targetWith("build"), fingerprint_));
}

TEST_F(FingerprintStoreTest, AnUnreadableFingerprintCountsAsNone) {
    store("build", fingerprint_);
    const std::filesystem::path file = storedFile();
    std::filesystem::permissions(file, std::filesystem::perms::none);

    // Windows and a superuser can still read it.
    bool readable = true;
    try {
        readFile(file);
    } catch (const std::system_error &) {
        readable = false;
    }
    if (readable) GTEST_SKIP() << "cannot make a file that can't be read";

    EXPECT_FALSE(isUpToDate(root(), targetWith("build"), fingerprint_));
}

// Outputs.

TEST_F(FingerprintStoreTest, AllOutputsHaveToExist) {
    store("build", fingerprint_);
    const Target target = targetWith("build", {"dist/app.js", "./types/"});

    EXPECT_FALSE(isUpToDate(root(), target, fingerprint_));
    temp_.write("dist/app.js", "");
    EXPECT_FALSE(isUpToDate(root(), target, fingerprint_));
    temp_.mkdir("types");
    EXPECT_TRUE(isUpToDate(root(), target, fingerprint_));
}

TEST_F(FingerprintStoreTest, OutputsDoNotMakeUpForAnotherFingerprint) {
    store("build", fingerprint_);
    temp_.mkdir("dist");

    EXPECT_FALSE(isUpToDate(root(), targetWith("build", {"dist"}), fingerprintFrom(2)));
}

TEST_F(FingerprintStoreTest, AnOutputBelowAFileDoesNotExist) {
    store("build", fingerprint_);
    temp_.write("dist", "");

    EXPECT_FALSE(isUpToDate(root(), targetWith("build", {"dist/app.js"}), fingerprint_));
}

TEST_F(FingerprintStoreTest, AnOutputNameIsUtf8) {
    store("build", fingerprint_);
    temp_.mkdir(std::filesystem::path(u8"\u00fcber"));

    EXPECT_TRUE(isUpToDate(root(), targetWith("build", {"\xc3\xbc"
                                                        "ber"}),
                           fingerprint_));
}

TEST_F(FingerprintStoreTest, ASymlinkOutputExistsWhenItLeadsSomewhere) {
    store("build", fingerprint_);
    temp_.mkdir("real");
    std::error_code error;
    std::filesystem::create_directory_symlink(root() / "real", root() / "dist", error);
    if (error) GTEST_SKIP() << "cannot create a symlink: " << error.message();

    EXPECT_TRUE(isUpToDate(root(), targetWith("build", {"dist"}), fingerprint_));
    std::filesystem::remove(root() / "real");
    EXPECT_FALSE(isUpToDate(root(), targetWith("build", {"dist"}), fingerprint_));
}

TEST_F(FingerprintStoreTest, AnOutputThatCannotBeLookedAtDoesNotExist) {
    store("build", fingerprint_);
    temp_.write("closed/app.js", "");
    std::filesystem::permissions(root() / "closed", std::filesystem::perms::none);

    // Windows and a superuser can still look into it.
    std::error_code error;
    const bool visible = std::filesystem::exists(root() / "closed" / "app.js", error);
    const bool up_to_date = isUpToDate(root(), targetWith("build", {"closed/app.js"}), fingerprint_);
    std::filesystem::permissions(root() / "closed", std::filesystem::perms::owner_all);
    if (visible) GTEST_SKIP() << "cannot make a folder that can't be entered";

    EXPECT_FALSE(up_to_date);
}

// Removing.

TEST_F(FingerprintStoreTest, RemovingTakesAwayOnlyTheOneOfThatTarget) {
    store("build", fingerprint_);
    store("test", fingerprint_);

    EXPECT_FALSE(removeFingerprint(root(), "build"));

    EXPECT_FALSE(isUpToDate(root(), targetWith("build"), fingerprint_));
    EXPECT_TRUE(isUpToDate(root(), targetWith("test"), fingerprint_));
}

TEST_F(FingerprintStoreTest, RemovingWithoutAFolderIsNoProblemAndCreatesNothing) {
    EXPECT_FALSE(removeFingerprint(root(), "build"));
    EXPECT_TRUE(std::filesystem::is_empty(root()));
}

TEST_F(FingerprintStoreTest, RemovingWhatIsNotStoredIsNoProblemAndCreatesNothing) {
    temp_.mkdir(".notch");

    EXPECT_FALSE(removeFingerprint(root(), "build"));
    EXPECT_TRUE(std::filesystem::is_empty(folder()));
}

TEST_F(FingerprintStoreTest, RemovingWithAFileInPlaceOfTheFolderIsNoProblem) {
    temp_.write(".notch", "mine");

    EXPECT_FALSE(removeFingerprint(root(), "build"));
    EXPECT_EQ(readFile(folder()), "mine");
}

// Problems.

TEST_F(FingerprintStoreTest, StoringReportsAFileInPlaceOfTheFolder) {
    temp_.write(".notch", "mine");

    const std::optional<StoreProblem> build = storeFingerprint(root(), "build", fingerprint_);
    const std::optional<StoreProblem> test = storeFingerprint(root(), "test", fingerprint_);

    ASSERT_TRUE(build);
    ASSERT_TRUE(test);
    EXPECT_EQ(build->path.parent_path(), folder());
    EXPECT_NE(build->path, test->path);
    EXPECT_NE(build->reason, "");
    EXPECT_EQ(readFile(folder()), "mine");
    EXPECT_FALSE(isUpToDate(root(), targetWith("build"), fingerprint_));
}

TEST_F(FingerprintStoreTest, StoringReportsAFolderInPlaceOfTheFingerprint) {
    store("build", fingerprint_);
    const std::filesystem::path file = storedFile();
    std::filesystem::remove(file);
    std::filesystem::create_directory(file);

    const std::optional<StoreProblem> problem = storeFingerprint(root(), "build", fingerprint_);

    ASSERT_TRUE(problem);
    EXPECT_EQ(problem->path, file);
    EXPECT_NE(problem->reason, "");
}

TEST_F(FingerprintStoreTest, RemovingReportsWhatCannotBeRemoved) {
    store("build", fingerprint_);
    const std::filesystem::path file = storedFile();
    std::filesystem::remove(file);
    std::filesystem::create_directories(file / "full");

    const std::optional<StoreProblem> problem = removeFingerprint(root(), "build");

    ASSERT_TRUE(problem);
    EXPECT_EQ(problem->path, file);
    EXPECT_NE(problem->reason, "");
}

TEST_F(FingerprintStoreTest, StoringReportsAProjectRootThatCannotBeWritten) {
    const ScopedReadOnlyFolder read_only(root());
    if (read_only.isWritable()) GTEST_SKIP() << "cannot make a folder that can't be written";

    const std::optional<StoreProblem> problem = storeFingerprint(root(), "build", fingerprint_);

    ASSERT_TRUE(problem);
    EXPECT_EQ(problem->path.parent_path(), folder());
    EXPECT_EQ(problem->reason, std::make_error_code(std::errc::permission_denied).message());
}

TEST_F(FingerprintStoreTest, AFolderThatCannotBeWrittenIsReportedWithTheFileOfTheTarget) {
    store("build", fingerprint_);
    const std::filesystem::path file = storedFile();
    const std::string reason = std::make_error_code(std::errc::permission_denied).message();
    const ScopedReadOnlyFolder read_only(folder());
    if (read_only.isWritable()) GTEST_SKIP() << "cannot make a folder that can't be written";

    const std::optional<StoreProblem> stored = storeFingerprint(root(), "build", fingerprintFrom(2));
    const std::optional<StoreProblem> removed = removeFingerprint(root(), "build");

    ASSERT_TRUE(stored);
    EXPECT_EQ(stored->path, file);
    EXPECT_EQ(stored->reason, reason);
    ASSERT_TRUE(removed);
    EXPECT_EQ(removed->path, file);
    EXPECT_EQ(removed->reason, reason);
    EXPECT_FALSE(removeFingerprint(root(), "test"));
}

TEST_F(FingerprintStoreTest, AFingerprintThatCannotBeRemovedCountsAsNoneAllTheSame) {
    store("build", fingerprint_);
    const ScopedReadOnlyFolder read_only(folder());
    if (read_only.isWritable()) GTEST_SKIP() << "cannot make a folder that can't be written";

    EXPECT_TRUE(removeFingerprint(root(), "build"));

    EXPECT_FALSE(isUpToDate(root(), targetWith("build"), fingerprint_));
}

TEST_F(FingerprintStoreTest, ASymlinkInPlaceOfAFingerprintThatCannotBeRemovedIsNotFollowed) {
    store("build", fingerprint_);
    const std::filesystem::path file = storedFile();
    const std::filesystem::path other = temp_.write("other", "mine");
    std::filesystem::remove(file);
    std::error_code error;
    std::filesystem::create_symlink(other, file, error);
    if (error) GTEST_SKIP() << "cannot create a symlink: " << error.message();
    const ScopedReadOnlyFolder read_only(folder());
    if (read_only.isWritable()) GTEST_SKIP() << "cannot make a folder that can't be written";

    const std::optional<StoreProblem> problem = removeFingerprint(root(), "build");

    ASSERT_TRUE(problem);
    EXPECT_EQ(problem->path, file);
    EXPECT_EQ(readFile(other), "mine");
}

TEST_F(FingerprintStoreTest, AGitignoreThatCannotBeWrittenIsReportedWithTheFileOfTheTarget) {
    temp_.mkdir(".notch");
    const ScopedReadOnlyFolder read_only(folder());
    if (read_only.isWritable()) GTEST_SKIP() << "cannot make a folder that can't be written";

    const std::optional<StoreProblem> problem = storeFingerprint(root(), "build", fingerprint_);

    ASSERT_TRUE(problem);
    EXPECT_EQ(problem->path.parent_path(), folder());
    EXPECT_NE(problem->path.filename(), ".gitignore");
}

}  // namespace
}  // namespace notch
