// Tests of runVersion with a fixed date, against real repositories and files.
// Only the file writer is sometimes a fake, for writes that fail.

#include "notch/version_command.h"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "git_test_support.h"
#include "notch/cli.h"
#include "notch/files.h"
#include "notch/git.h"
#include "notch/project.h"
#include "notch/version_steps.h"
#include "notch/versioning.h"
#include "notch/workspace.h"
#include "test_support.h"

namespace notch {
namespace {

constexpr std::string_view kDate = "2026-12-24";

struct Result {
    int exit_code;
    std::string out;
    std::string err;
};

Result runWith(const Project &project, const VersionOptions &options, const FileWriter &write_file) {
    std::ostringstream out;
    std::ostringstream err;
    const int exit_code = runVersion(project, nullptr, options, kDate, write_file, out, err);

    return {exit_code, out.str(), err.str()};
}

std::string hash7(const std::string &hash) {
    return hash.substr(0, 7);
}

std::string projectFileText(std::string_view version) {
    return "[project]\nname = \"demo\"\nversion = \"" + std::string(version) + "\"\n";
}

// "<text><path>", as notch prints a path.
std::string withPath(std::string_view text, const std::filesystem::path &path) {
    return std::string(text) + path.string();
}

// A repository with a Project at Version 0.1.0 in its top folder.
class VersionCommandTest : public testing::Test {
protected:
    VersionCommandTest() { setVersion("0.1.0"); }

    void setVersion(std::string_view version) { repository_.dir().write("notch.toml", projectFileText(version)); }

    // Commits something and puts the Version tag of 0.1.0 on it.
    void tagCurrentVersion() {
        repository_.commit("feat: first");
        repository_.tag("v0.1.0");
    }

    std::filesystem::path projectFile() const { return repository_.dir().path() / "notch.toml"; }

    std::filesystem::path changelogFile() const { return repository_.dir().path() / "CHANGELOG.md"; }

    Result runVersionCommand(const FileWriter &write_file = writeFileAtomically) const {
        return runWith(loadProject(projectFile()), VersionOptions{}, write_file);
    }

    Result dryRun() const { return runWith(loadProject(projectFile()), VersionOptions{.dry_run = true}, writeFileAtomically); }

    // The writer that fails for the file called name and really writes others.
    static FileWriter failingFor(std::string_view name) {
        return [name = std::string(name)](const std::filesystem::path &file, std::string_view content) {
            if (file.filename() == name) throw std::system_error(std::make_error_code(std::errc::no_space_on_device));

            writeFileAtomically(file, content);
        };
    }

    // The writer that really writes every file once, and then fails for the
    // file called name: its first write is the new Version, the second restores.
    static FileWriter failingToRestore(std::string_view name) {
        return [name = std::string(name), written = false](const std::filesystem::path &file, std::string_view content) mutable {
            if (file.filename() == name) {
                if (written) throw std::system_error(std::make_error_code(std::errc::no_space_on_device));

                written = true;
            }

            writeFileAtomically(file, content);
        };
    }

    // Commits the Project file at 0.1.0 with its Version tag, then "feat: a".
    // Returns that last commit's hash.
    std::string prepareRelease() {
        repository_.git({"add", "--", "notch.toml"});
        tagCurrentVersion();
        return repository_.commit("feat: a");
    }

    // Commits a Changelog with content, so prepareRelease comes after it.
    void trackChangelog(std::string_view content) {
        repository_.dir().write("CHANGELOG.md", content);
        repository_.git({"add", "--", "CHANGELOG.md"});
    }

    Result release(const FileWriter &write_file = writeFileAtomically) const {
        return runWith(loadProject(projectFile()), VersionOptions{.release = true}, write_file);
    }

    // Checks that a Release of the Project in project_file is refused with
    // message, in a real run and in a dry run, and that nothing is written.
    static void expectRefused(const std::filesystem::path &project_file, const std::string &message) {
        const std::string before = readFile(project_file);

        for (const bool dry_run : {false, true}) {
            SCOPED_TRACE(dry_run ? "dry run" : "real run");

            const Result result = runWith(loadProject(project_file), VersionOptions{.dry_run = dry_run, .release = true}, writeFileAtomically);

            EXPECT_EQ(result.exit_code, kExitReleaseRefused);
            EXPECT_EQ(result.out, "");
            EXPECT_EQ(result.err, "notch: cannot release: " + message + "\n");
            EXPECT_EQ(readFile(project_file), before);
            EXPECT_FALSE(std::filesystem::exists(project_file.parent_path() / "CHANGELOG.md"));
        }
    }

    static std::string noSpace() { return std::make_error_code(std::errc::no_space_on_device).message(); }

    TestRepository repository_;
};

// Repository

TEST_F(VersionCommandTest, WithoutGitOnThePathFails) {
    repository_.commit("feat: a");
    const TempDir empty;
    const ScopedEnvironmentVariable path("PATH", empty.path().string());

    const Result result = runVersionCommand();

    EXPECT_EQ(result.exit_code, kExitGit);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, "notch: git not found on PATH\n");
}

TEST_F(VersionCommandTest, OutsideARepositoryFails) {
    const TempDir elsewhere;
    const Project project = loadProject(elsewhere.write("notch.toml", projectFileText("0.1.0")));

    const Result result = runWith(project, VersionOptions{}, writeFileAtomically);

    EXPECT_EQ(result.exit_code, kExitGit);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, withPath("notch: ", elsewhere.path()) + " is not in a git repository\n");
}

TEST_F(VersionCommandTest, WithoutCommitsFails) {
    const Result result = runVersionCommand();

    EXPECT_EQ(result.exit_code, kExitGit);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, "notch: the repository has no commits\n");
}

// Commits and Bump

TEST_F(VersionCommandTest, WritesTheNextVersionAndItsChangelogSection) {
    tagCurrentVersion();
    const std::string feature = repository_.commit("feat(run): stream step output");
    const std::string fix = repository_.commit("fix: report a missing folder");
    const std::string docs = repository_.commit("docs: explain Discovery");

    const Result result = runVersionCommand();

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "0.1.0 -> 0.2.0\n");
    EXPECT_EQ(result.err, "");
    EXPECT_EQ(readFile(projectFile()), projectFileText("0.2.0"));
    EXPECT_EQ(readFile(changelogFile()),
              "# Changelog\n\n"
              "## 0.2.0 (2026-12-24)\n\n"
              "### Features\n\n- **run:** stream step output (" +
                      hash7(feature) +
                      ")\n\n"
                      "### Bug fixes\n\n- report a missing folder (" +
                      hash7(fix) +
                      ")\n\n"
                      "### Documentation\n\n- explain Discovery (" +
                      hash7(docs) + ")\n\n");
}

TEST_F(VersionCommandTest, TheHighestLevelWinsWhateverTheOrder) {
    tagCurrentVersion();
    repository_.commit("fix: a");
    repository_.commit("feat: b");
    repository_.commit("docs: c");
    repository_.commit("fix: d");

    EXPECT_EQ(runVersionCommand().out, "0.1.0 -> 0.2.0\n");
}

TEST_F(VersionCommandTest, CommitsFromBeforeTheVersionTagDoNotCount) {
    repository_.commit("feat!: x");
    repository_.tag("v0.1.0");
    repository_.commit("fix: y");

    EXPECT_EQ(runVersionCommand().out, "0.1.0 -> 0.1.1\n");
}

TEST_F(VersionCommandTest, WithoutAVersionTagEveryCommitCounts) {
    repository_.commit("feat: a");
    repository_.tag("v0.0.9");
    repository_.commit("fix: b");

    EXPECT_EQ(runVersionCommand().out, "0.1.0 -> 0.2.0\n");
}

TEST_F(VersionCommandTest, OnlyCommitsUnderTheProjectRootCount) {
    const Project project = loadProject(repository_.dir().write("app/notch.toml", projectFileText("0.1.0")));
    repository_.commit("feat: a", "lib/x");
    repository_.commit("fix: b", "app/y");

    const Result result = runWith(project, VersionOptions{}, writeFileAtomically);

    EXPECT_EQ(result.out, "0.1.0 -> 0.1.1\n");
    EXPECT_EQ(readFile(project.root / "notch.toml"), projectFileText("0.1.1"));
    EXPECT_TRUE(std::filesystem::exists(project.root / "CHANGELOG.md"));
    EXPECT_FALSE(std::filesystem::exists(changelogFile()));
}

// Nothing to release

TEST_F(VersionCommandTest, OnlyNonReleasableCommitsChangeNothing) {
    repository_.dir().write("CHANGELOG.md", "# Changelog\r\n");
    tagCurrentVersion();
    repository_.commit("docs: a");
    repository_.commit("chore: b");

    const Result result = runVersionCommand();

    EXPECT_EQ(result.exit_code, kExitNothingToRelease);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, "notch: no releasable commits since v0.1.0\n");
    EXPECT_EQ(readFile(projectFile()), projectFileText("0.1.0"));
    EXPECT_EQ(readFile(changelogFile()), "# Changelog\r\n");
}

TEST_F(VersionCommandTest, NoCommitsSinceTheVersionTagChangeNothing) {
    tagCurrentVersion();

    const Result result = runVersionCommand();

    EXPECT_EQ(result.exit_code, kExitNothingToRelease);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, "notch: no releasable commits since v0.1.0\n");
    EXPECT_EQ(readFile(projectFile()), projectFileText("0.1.0"));
    EXPECT_FALSE(std::filesystem::exists(changelogFile()));
}

TEST_F(VersionCommandTest, NothingToReleaseWithoutAVersionTagNamesTheFirstCommit) {
    repository_.commit("docs: a");

    const Result result = runVersionCommand();

    EXPECT_EQ(result.exit_code, kExitNothingToRelease);
    EXPECT_EQ(result.err, "notch: no releasable commits since the first commit\n");
}

TEST_F(VersionCommandTest, DryRunWithNothingToReleaseNamesSkippedCommitsFirst) {
    tagCurrentVersion();
    const std::string skipped = repository_.commit("wip");

    const Result result = dryRun();

    EXPECT_EQ(result.exit_code, kExitNothingToRelease);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, "notch: skipping " + hash7(skipped) +
                                  ": not a Conventional Commit: wip\n"
                                  "notch: no releasable commits since v0.1.0\n");
}

// Parsing

TEST_F(VersionCommandTest, SkippedCommitsAreLeftOutSilently) {
    tagCurrentVersion();
    repository_.commit("Merge branch 'x'");
    repository_.commit("feat:a");
    const std::string fix = repository_.commit("fix: b");

    const Result result = runVersionCommand();

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "0.1.0 -> 0.1.1\n");
    EXPECT_EQ(result.err, "");
    EXPECT_EQ(readFile(changelogFile()), "# Changelog\n\n## 0.1.1 (2026-12-24)\n\n### Bug fixes\n\n- b (" + hash7(fix) + ")\n\n");
}

TEST_F(VersionCommandTest, DryRunNamesEachSkippedCommitByItsFirstLine) {
    tagCurrentVersion();
    const std::string older = repository_.commit("caf\xC3\xA9 first\r\n\r\nfeat: not the first line\r\n");
    repository_.commit("fix: b");
    const std::string newer = repository_.commit("feat(): a\n");

    const Result result = dryRun();

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.err, "notch: skipping " + hash7(newer) +
                                  ": not a Conventional Commit: feat(): a\n"
                                  "notch: skipping " +
                                  hash7(older) + ": not a Conventional Commit: caf\xC3\xA9 first\n");
}

// Dry run

TEST_F(VersionCommandTest, DryRunPrintsTheSectionAndWritesNothing) {
    repository_.dir().write("CHANGELOG.md", "# Changelog\r\n");
    tagCurrentVersion();
    const std::string feature = repository_.commit("feat: a");

    const Result result = dryRun();

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "0.1.0 -> 0.2.0\n\n## 0.2.0 (2026-12-24)\n\n### Features\n\n- a (" + hash7(feature) + ")\n\n");
    EXPECT_EQ(result.err, "");
    EXPECT_EQ(readFile(projectFile()), projectFileText("0.1.0"));
    EXPECT_EQ(readFile(changelogFile()), "# Changelog\r\n");
}

TEST_F(VersionCommandTest, DryRunDoesNotOpenTheChangelog) {
    repository_.dir().mkdir("CHANGELOG.md");
    repository_.commit("feat: a");

    const Result result = dryRun();

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.err, "");
}

// Changelog and Project file

TEST_F(VersionCommandTest, NewSectionGoesBeforeThePreviousOne) {
    const std::string before = "# Changelog\r\n\r\nAll changes.\r\n\r\n";
    const std::string after = "## 0.1.0\r\n\r\n- first\r\n";
    repository_.dir().write("CHANGELOG.md", before + after);
    tagCurrentVersion();
    const std::string older = repository_.commit("fix: older");
    const std::string newer = repository_.commit("fix: newer");

    const Result result = runVersionCommand();

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(readFile(changelogFile()), before +
                                                 "## 0.1.1 (2026-12-24)\n\n### Bug fixes\n\n- newer (" + hash7(newer) +
                                                 ")\n- older (" + hash7(older) + ")\n\n" + after);
}

TEST_F(VersionCommandTest, OnlyTheVersionTokenOfTheProjectFileChanges) {
    const std::string before = "# caf\xC3\xA9\r\n[project]\r\nname   = 'demo'\r\n  version =  ";
    const std::string after = "   # keep\r\n\r\n[targets.a]\r\ncommand = \"echo 0.1.0\"";
    repository_.dir().write("notch.toml", before + "'0.1.0'" + after);
    repository_.commit("feat: a");

    const Result result = runVersionCommand();

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(readFile(projectFile()), before + "\"0.2.0\"" + after);
    EXPECT_EQ(loadProject(projectFile()).version, "0.2.0");
}

TEST_F(VersionCommandTest, AProjectFileThatLostItsVersionPrintsItsDiagnosticsAndWritesNothing) {
    repository_.commit("feat: a");
    const Project project = loadProject(projectFile());
    const std::string changed = "[project]\nname = \"demo\"\n";
    repository_.dir().write("notch.toml", changed);

    const Result result = runWith(project, VersionOptions{}, writeFileAtomically);

    EXPECT_EQ(result.exit_code, kExitProject);
    EXPECT_EQ(result.out, "0.1.0 -> 0.2.0\n");
    EXPECT_EQ(result.err, "notch: cannot set the version: the Project file has no project.version string\n");
    EXPECT_EQ(readFile(projectFile()), changed);
    EXPECT_FALSE(std::filesystem::exists(changelogFile()));
}

// Write failures

TEST_F(VersionCommandTest, AChangelogThatIsAFolderCannotBeWritten) {
    repository_.dir().mkdir("CHANGELOG.md");
    repository_.commit("feat: a");

    const Result result = runVersionCommand();

    const std::string prefix = withPath("notch: cannot write ", changelogFile()) + ": ";
    EXPECT_EQ(result.exit_code, kExitWrite);
    EXPECT_EQ(result.out, "0.1.0 -> 0.2.0\n");
    EXPECT_TRUE(result.err.starts_with(prefix)) << result.err;
    EXPECT_GT(result.err.size(), prefix.size() + 1);
    EXPECT_EQ(result.err.find('\n'), result.err.size() - 1);
    EXPECT_EQ(readFile(projectFile()), projectFileText("0.1.0"));
}

TEST_F(VersionCommandTest, AFailedChangelogWriteLeavesTheProjectFileAlone) {
    repository_.commit("feat: a");

    const Result result = runVersionCommand(failingFor("CHANGELOG.md"));

    EXPECT_EQ(result.exit_code, kExitWrite);
    EXPECT_EQ(result.out, "0.1.0 -> 0.2.0\n");
    EXPECT_EQ(result.err, withPath("notch: cannot write ", changelogFile()) + ": " + noSpace() + "\n");
    EXPECT_EQ(readFile(projectFile()), projectFileText("0.1.0"));
}

TEST_F(VersionCommandTest, AFailedProjectFileWriteNamesTheChangelogAlreadyWritten) {
    const std::string feature = repository_.commit("feat: a");

    const Result result = runVersionCommand(failingFor("notch.toml"));

    EXPECT_EQ(result.exit_code, kExitWrite);
    EXPECT_EQ(result.out, "0.1.0 -> 0.2.0\n");
    EXPECT_EQ(result.err, withPath("notch: cannot write ", projectFile()) + ": " + noSpace() + "\n" +
                                  withPath("notch: ", changelogFile()) + " was already written\n");
    EXPECT_EQ(readFile(projectFile()), projectFileText("0.1.0"));
    EXPECT_EQ(readFile(changelogFile()), "# Changelog\n\n## 0.2.0 (2026-12-24)\n\n### Features\n\n- a (" + hash7(feature) + ")\n\n");
}

TEST_F(VersionCommandTest, AnUnreadableProjectFileFailsBeforeAnythingIsWritten) {
    repository_.commit("feat: a");
    const Project project = loadProject(projectFile());
    std::filesystem::remove(projectFile());

    const Result result = runWith(project, VersionOptions{}, writeFileAtomically);

    EXPECT_EQ(result.exit_code, kExitWrite);
    EXPECT_TRUE(result.err.starts_with(withPath("notch: cannot write ", projectFile()) + ": ")) << result.err;
    EXPECT_EQ(result.err.find("already written"), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(projectFile()));
    EXPECT_FALSE(std::filesystem::exists(changelogFile()));
}

// Order of output

TEST_F(VersionCommandTest, TheVersionLineIsPrintedBeforeTheFirstWrite) {
    repository_.commit("feat: a");
    std::ostringstream output;
    std::optional<std::string> printed;
    const FileWriter write_file = [&](const std::filesystem::path &, std::string_view) {
        if (!printed) {
            printed = output.str();
        }
    };

    runVersion(loadProject(projectFile()), nullptr, VersionOptions{}, kDate, write_file, output, output);

    EXPECT_EQ(printed, "0.1.0 -> 0.2.0\n");
}

TEST_F(VersionCommandTest, DryRunNamesSkippedCommitsBeforeTheVersionLine) {
    const std::string skipped = repository_.commit("wip");
    repository_.commit("feat: a");
    std::ostringstream output;

    runVersion(loadProject(projectFile()), nullptr, VersionOptions{.dry_run = true}, kDate, writeFileAtomically, output, output);

    EXPECT_TRUE(output.str().starts_with("notch: skipping " + hash7(skipped) + ": not a Conventional Commit: wip\n0.1.0 -> 0.2.0\n")) << output.str();
}

// Release

TEST_F(VersionCommandTest, ReleasePrintsTheVersionThenTheCommitThenTheTag) {
    prepareRelease();
    std::ostringstream output;

    const int exit_code = runVersion(loadProject(projectFile()), nullptr, VersionOptions{.release = true}, kDate, writeFileAtomically, output, output);

    const std::string head = repository_.git({"rev-parse", "HEAD"});
    EXPECT_EQ(exit_code, kExitOk);
    EXPECT_EQ(output.str(), "0.1.0 -> 0.2.0\ncommitted " + hash7(head) + " chore(release): v0.2.0\ntagged v0.2.0\n");
    EXPECT_EQ(repository_.git({"rev-parse", "v0.2.0^{commit}"}), head);
    EXPECT_EQ(repository_.git({"status", "--porcelain"}), "");
}

TEST_F(VersionCommandTest, ReleaseDryRunEndsWithTheCommitAndTheTag) {
    const std::string feature = prepareRelease();
    const std::string before = repository_.state();

    const Result result = runWith(loadProject(projectFile()), VersionOptions{.dry_run = true, .release = true}, writeFileAtomically);

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "0.1.0 -> 0.2.0\n\n## 0.2.0 (2026-12-24)\n\n### Features\n\n- a (" + hash7(feature) +
                                  ")\n\nwould commit chore(release): v0.2.0\nwould tag v0.2.0\n");
    EXPECT_EQ(result.err, "");
    EXPECT_EQ(repository_.state(), before);
    EXPECT_EQ(readFile(projectFile()), projectFileText("0.1.0"));
    EXPECT_FALSE(std::filesystem::exists(changelogFile()));
}

// Release checks

TEST_F(VersionCommandTest, AShallowCloneIsRefused) {
    prepareRelease();
    const TempDir clone;
    repository_.shallowCloneTo(clone.path());

    expectRefused(clone.path() / "notch.toml", "this is a shallow clone; fetch the full history and tags first");
}

TEST_F(VersionCommandTest, ADetachedHeadIsRefused) {
    prepareRelease();
    repository_.git({"checkout", "--quiet", "--detach"});

    expectRefused(projectFile(), "HEAD is not on a branch");
}

TEST_F(VersionCommandTest, UncommittedChangesAreRefused) {
    prepareRelease();
    repository_.dir().write("file.txt", "changed\n");

    expectRefused(projectFile(), "tracked files have uncommitted changes");
}

TEST_F(VersionCommandTest, AnExistingTagForTheNewVersionIsRefused) {
    prepareRelease();
    repository_.tag("v0.2.0");

    expectRefused(projectFile(), "tag v0.2.0 already exists");
}

TEST_F(VersionCommandTest, TheFirstReleaseCheckThatFailsIsNamed) {
    prepareRelease();
    const TempDir clone;
    repository_.shallowCloneTo(clone.path());
    repository_.git({"-C", clone.path().string(), "checkout", "--quiet", "--detach"});
    clone.write("file.txt", "changed\n");

    expectRefused(clone.path() / "notch.toml", "this is a shallow clone; fetch the full history and tags first");
}

TEST_F(VersionCommandTest, ReleaseChecksComeBeforeSkippedCommitsAreNamed) {
    prepareRelease();
    repository_.commit("wip");
    repository_.dir().write("file.txt", "changed\n");

    expectRefused(projectFile(), "tracked files have uncommitted changes");
}

TEST_F(VersionCommandTest, AReleaseCheckThatGitCannotAnswerIsAGitFailure) {
    prepareRelease();
    repository_.dir().write(".git/index", "not an index, but long enough to be read as one");

    const Result result = release();

    EXPECT_EQ(result.exit_code, kExitGit);
    EXPECT_EQ(result.out, "");
    EXPECT_TRUE(result.err.starts_with("notch: git status failed: ")) << result.err;
    EXPECT_EQ(readFile(projectFile()), projectFileText("0.1.0"));
    EXPECT_FALSE(std::filesystem::exists(changelogFile()));
}

// Release write failures

TEST_F(VersionCommandTest, ReleaseRestoresTheChangelogWhenTheProjectFileCannotBeWritten) {
    trackChangelog("# Changelog\r\n");
    prepareRelease();
    const std::string before = repository_.state();

    const Result result = release(failingFor("notch.toml"));

    EXPECT_EQ(result.exit_code, kExitWrite);
    EXPECT_EQ(result.out, "0.1.0 -> 0.2.0\n");
    EXPECT_EQ(result.err, withPath("notch: cannot write ", projectFile()) + ": " + noSpace() + "\n");
    EXPECT_EQ(readFile(changelogFile()), "# Changelog\r\n");
    EXPECT_EQ(readFile(projectFile()), projectFileText("0.1.0"));
    EXPECT_EQ(repository_.state(), before);
}

TEST_F(VersionCommandTest, ReleaseRemovesANewChangelogWhenTheProjectFileCannotBeWritten) {
    prepareRelease();
    const std::string before = repository_.state();

    const Result result = release(failingFor("notch.toml"));

    EXPECT_EQ(result.exit_code, kExitWrite);
    EXPECT_EQ(result.err, withPath("notch: cannot write ", projectFile()) + ": " + noSpace() + "\n");
    EXPECT_FALSE(std::filesystem::exists(changelogFile()));
    EXPECT_EQ(repository_.state(), before);
}

TEST_F(VersionCommandTest, ReleaseKeepsAnEmptyChangelogWhenTheProjectFileCannotBeWritten) {
    trackChangelog("");
    prepareRelease();

    const Result result = release(failingFor("notch.toml"));

    EXPECT_EQ(result.exit_code, kExitWrite);
    ASSERT_TRUE(std::filesystem::exists(changelogFile()));
    EXPECT_EQ(readFile(changelogFile()), "");
}

TEST_F(VersionCommandTest, ReleaseLeavesFilesAloneWhenTheChangelogCannotBeWritten) {
    trackChangelog("# Changelog\n");
    prepareRelease();
    const std::string before = repository_.state();

    const Result result = release(failingFor("CHANGELOG.md"));

    EXPECT_EQ(result.exit_code, kExitWrite);
    EXPECT_EQ(result.err, withPath("notch: cannot write ", changelogFile()) + ": " + noSpace() + "\n");
    EXPECT_EQ(readFile(changelogFile()), "# Changelog\n");
    EXPECT_EQ(readFile(projectFile()), projectFileText("0.1.0"));
    EXPECT_EQ(repository_.state(), before);
}

TEST_F(VersionCommandTest, AChangelogThatCannotBeRestoredKeepsTheWriteExitCode) {
    trackChangelog("# Changelog\n");
    prepareRelease();
    const FileWriter restoring = failingToRestore("CHANGELOG.md");
    const FileWriter write_file = [&](const std::filesystem::path &file, std::string_view content) {
        if (file.filename() == "notch.toml") throw std::system_error(std::make_error_code(std::errc::permission_denied));

        restoring(file, content);
    };

    const Result result = release(write_file);

    EXPECT_EQ(result.exit_code, kExitWrite);
    EXPECT_EQ(result.err, withPath("notch: cannot write ", projectFile()) + ": " +
                                  std::make_error_code(std::errc::permission_denied).message() + "\n" +
                                  withPath("notch: cannot restore ", changelogFile()) + ": " + noSpace() + "\n");
}

// Release commit and tag failures

TEST_F(VersionCommandTest, AFailedCommitPrintsGitsOutputAfterTheVersionAndRestoresEverything) {
    trackChangelog("# Changelog\r\n");
    prepareRelease();
    repository_.addHook("pre-commit", "echo one >&2\necho two >&2\nexit 1\n");
    const std::string before = repository_.state();
    std::ostringstream output;

    const int exit_code = runVersion(loadProject(projectFile()), nullptr, VersionOptions{.release = true}, kDate, writeFileAtomically, output, output);

    EXPECT_EQ(exit_code, kExitGit);
    EXPECT_EQ(output.str(), "0.1.0 -> 0.2.0\none\ntwo\nnotch: git commit failed: exit code 1\n");
    EXPECT_EQ(readFile(changelogFile()), "# Changelog\r\n");
    EXPECT_EQ(readFile(projectFile()), projectFileText("0.1.0"));
    EXPECT_EQ(repository_.state(), before);
}

TEST_F(VersionCommandTest, OutputOfAFailedCommitWithoutAFinalNewlineGetsOne) {
    prepareRelease();
    repository_.addHook("pre-commit", "printf 'no newline' >&2\nexit 1\n");

    EXPECT_EQ(release().err, "no newline\nnotch: git commit failed: exit code 1\n");
}

TEST_F(VersionCommandTest, AFailedCommitWithoutOutputPrintsOnlyTheFailure) {
    prepareRelease();
    repository_.addHook("pre-commit", "exit 1\n");

    EXPECT_EQ(release().err, "notch: git commit failed: exit code 1\n");
}

TEST_F(VersionCommandTest, UntrackedFilesAreUntrackedAgainAfterAFailedCommit) {
    repository_.dir().write("CHANGELOG.md", "# Mine\n");
    repository_.commit("feat: a");
    repository_.addHook("pre-commit", "exit 1\n");
    const std::string before = repository_.state();

    const Result result = release();

    EXPECT_EQ(result.exit_code, kExitGit);
    EXPECT_EQ(readFile(changelogFile()), "# Mine\n");
    EXPECT_EQ(readFile(projectFile()), projectFileText("0.1.0"));
    EXPECT_EQ(repository_.state(), before);
}

TEST_F(VersionCommandTest, AChangelogThatCannotBeRestoredLeavesTheProjectFileRestored) {
    trackChangelog("# Changelog\n");
    prepareRelease();
    repository_.addHook("pre-commit", "exit 1\n");
    const std::string before = repository_.state();

    const Result result = release(failingToRestore("CHANGELOG.md"));

    EXPECT_EQ(result.exit_code, kExitGit);
    EXPECT_EQ(result.err, "notch: git commit failed: exit code 1\n" +
                                  withPath("notch: cannot restore ", changelogFile()) + ": " + noSpace() + "\n");
    EXPECT_EQ(readFile(projectFile()), projectFileText("0.1.0"));
    EXPECT_EQ(repository_.state(), before);
}

TEST_F(VersionCommandTest, AProjectFileThatCannotBeRestoredLeavesTheChangelogRestored) {
    trackChangelog("# Changelog\n");
    prepareRelease();
    repository_.addHook("pre-commit", "exit 1\n");
    const std::string before = repository_.state();

    const Result result = release(failingToRestore("notch.toml"));

    EXPECT_EQ(result.exit_code, kExitGit);
    EXPECT_EQ(result.err, "notch: git commit failed: exit code 1\n" +
                                  withPath("notch: cannot restore ", projectFile()) + ": " + noSpace() + "\n");
    EXPECT_EQ(readFile(changelogFile()), "# Changelog\n");
    EXPECT_EQ(repository_.state(), before);
}

TEST_F(VersionCommandTest, ANewChangelogThatCannotBeRemovedLeavesTheProjectFileRestored) {
    prepareRelease();
    repository_.addHook("pre-commit", "rm CHANGELOG.md\nmkdir -p CHANGELOG.md/folder\nexit 1\n");

    const Result result = release();

    EXPECT_EQ(result.exit_code, kExitGit);
    EXPECT_TRUE(result.err.starts_with("notch: git commit failed: exit code 1\n" +
                                       withPath("notch: cannot restore ", changelogFile()) + ": "))
            << result.err;
    EXPECT_EQ(readFile(projectFile()), projectFileText("0.1.0"));
}

TEST_F(VersionCommandTest, IndexEntriesThatCannotBeRestoredAreNamedAndTheContentsRestored) {
    trackChangelog("# Changelog\n");
    prepareRelease();
    repository_.addHook("pre-commit", "echo 'not an index, but long enough to be read as one' > .git/index\nexit 1\n");

    const Result result = release();

    EXPECT_EQ(result.exit_code, kExitGit);
    EXPECT_NE(result.err.find(withPath("notch: cannot restore ", changelogFile()) + ": git reset failed: "), std::string::npos) << result.err;
    EXPECT_NE(result.err.find(withPath("notch: cannot restore ", projectFile()) + ": git reset failed: "), std::string::npos) << result.err;
    EXPECT_EQ(readFile(changelogFile()), "# Changelog\n");
    EXPECT_EQ(readFile(projectFile()), projectFileText("0.1.0"));
}

#ifndef _WIN32
TEST_F(VersionCommandTest, AFailedCommitRemovesTheFileADanglingChangelogLinkLeadsTo) {
    repository_.dir().mkdir("docs");
    std::filesystem::create_symlink("docs/log.md", changelogFile());
    repository_.git({"add", "--", "CHANGELOG.md"});
    prepareRelease();
    repository_.addHook("pre-commit", "exit 1\n");
    const std::string before = repository_.state();

    const Result result = release();

    EXPECT_EQ(result.exit_code, kExitGit);
    EXPECT_EQ(result.err, "notch: git commit failed: exit code 1\n");
    ASSERT_TRUE(std::filesystem::is_symlink(changelogFile()));
    EXPECT_EQ(std::filesystem::read_symlink(changelogFile()), "docs/log.md");
    EXPECT_FALSE(std::filesystem::exists(repository_.dir().path() / "docs/log.md"));
    EXPECT_EQ(repository_.state(), before);
}
#endif

TEST_F(VersionCommandTest, AFailedTagKeepsTheCommitAndEndsWithTheCommandThatFinishes) {
    prepareRelease();
    repository_.git({"config", "tag.gpgSign", "true"});
    repository_.git({"config", "gpg.program", (repository_.dir().path() / "missing-gpg").string()});
    std::ostringstream output;

    const int exit_code = runVersion(loadProject(projectFile()), nullptr, VersionOptions{.release = true}, kDate, writeFileAtomically, output, output);

    std::string head = repository_.git({"rev-parse", "HEAD"});
    head.pop_back();
    const std::string text = output.str();
    EXPECT_EQ(exit_code, kExitGit);
    EXPECT_TRUE(text.starts_with("0.1.0 -> 0.2.0\ncommitted " + hash7(head) + " chore(release): v0.2.0\n")) << text;
    EXPECT_TRUE(text.ends_with(
            "\nnotch: git tag failed: exit code 128\n"
            "notch: v0.2.0 is committed but not tagged; finish with: git tag -a v0.2.0 -m v0.2.0 " +
            head + "\n"))
            << text;
    EXPECT_EQ(repository_.git({"log", "-1", "--format=%s"}), "chore(release): v0.2.0\n");
    EXPECT_EQ(repository_.git({"tag", "--list", "v0.2.0"}), "");
    EXPECT_EQ(readFile(projectFile()), projectFileText("0.2.0"));
    EXPECT_EQ(repository_.git({"status", "--porcelain"}), "");
}

// Tag pattern

// A repository with a Project at Version 1.2.0 in its top folder, whose Tag
// pattern is core@{version}.
class VersionCommandTagPatternTest : public VersionCommandTest {
protected:
    VersionCommandTagPatternTest() {
        setVersion("1.2.0");
        repository_.git({"add", "--", "notch.toml"});
    }

    Project project() const {
        Project project = loadProject(projectFile());
        project.tag_pattern = "core@{version}";

        return project;
    }

    Result runVersionCommand(const VersionOptions &options = {}) const { return runWith(project(), options, writeFileAtomically); }

    // Commits "feat!: first", tagged as Version 1.2.0, then "fix: b". Returns
    // that last commit's hash.
    std::string prepareTaggedRelease() {
        repository_.commit("feat!: first");
        repository_.tag("core@1.2.0");
        return repository_.commit("fix: b");
    }

    // The hash of HEAD, without a newline.
    std::string head() const {
        std::string hash = repository_.git({"rev-parse", "HEAD"});
        hash.pop_back();

        return hash;
    }

    static constexpr std::string_view kMissingTagWarning =
            "notch: warning: no tag core@1.2.0, but v1.2.0 exists; counting every commit\n"
            "notch: if v1.2.0 is this project's tag, create the missing one first: git tag core@1.2.0 \"v1.2.0^{commit}\"\n";
};

TEST_F(VersionCommandTagPatternTest, OnlyCommitsSinceTheTagOfThePatternCount) {
    prepareTaggedRelease();

    const Result result = runVersionCommand();

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "1.2.0 -> 1.2.1\n");
    EXPECT_EQ(result.err, "");
    EXPECT_EQ(readFile(projectFile()), projectFileText("1.2.1"));
}

TEST_F(VersionCommandTagPatternTest, NothingToReleaseNamesTheTagOfThePattern) {
    repository_.commit("feat: first");
    repository_.tag("core@1.2.0");

    const Result result = runVersionCommand();

    EXPECT_EQ(result.exit_code, kExitNothingToRelease);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, "notch: no releasable commits since core@1.2.0\n");
}

TEST_F(VersionCommandTagPatternTest, ReleaseCommitsAndCreatesTheAnnotatedTagOfThePattern) {
    prepareTaggedRelease();

    const Result result = runVersionCommand({.release = true});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "1.2.0 -> 1.2.1\ncommitted " + hash7(head()) + " chore(release): core@1.2.1\ntagged core@1.2.1\n");
    EXPECT_EQ(result.err, "");
    EXPECT_EQ(repository_.git({"log", "-1", "--format=%s"}), "chore(release): core@1.2.1\n");
    EXPECT_EQ(repository_.git({"rev-parse", "core@1.2.1^{commit}"}), head() + "\n");
    EXPECT_EQ(repository_.git({"for-each-ref", "--format=%(objecttype) %(contents:subject)", "refs/tags/core@1.2.1"}), "tag core@1.2.1\n");
    EXPECT_EQ(repository_.git({"tag", "--list", "v*"}), "");
}

TEST_F(VersionCommandTagPatternTest, ReleaseDryRunNamesTheTagOfThePatternAndChangesNothing) {
    const std::string fix = prepareTaggedRelease();
    const std::string before = repository_.state();

    const Result result = runVersionCommand({.dry_run = true, .release = true});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "1.2.0 -> 1.2.1\n\n## 1.2.1 (2026-12-24)\n\n### Bug fixes\n\n- b (" + hash7(fix) +
                                  ")\n\nwould commit chore(release): core@1.2.1\nwould tag core@1.2.1\n");
    EXPECT_EQ(result.err, "");
    EXPECT_EQ(repository_.state(), before);
    EXPECT_EQ(readFile(projectFile()), projectFileText("1.2.0"));
    EXPECT_FALSE(std::filesystem::exists(changelogFile()));
}

TEST_F(VersionCommandTagPatternTest, AnExistingTagOfThePatternForTheNewVersionIsRefused) {
    prepareTaggedRelease();
    repository_.tag("core@1.2.1");

    const Result result = runVersionCommand({.release = true});

    EXPECT_EQ(result.exit_code, kExitReleaseRefused);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, "notch: cannot release: tag core@1.2.1 already exists\n");
    EXPECT_EQ(readFile(projectFile()), projectFileText("1.2.0"));
}

TEST_F(VersionCommandTagPatternTest, ADefaultTagForTheNewVersionDoesNotRefuseTheRelease) {
    prepareTaggedRelease();
    repository_.tag("v1.2.1");

    const Result result = runVersionCommand({.release = true});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.err, "");
}

TEST_F(VersionCommandTagPatternTest, AFailedTagEndsWithTheCommandThatCreatesTheTagOfThePattern) {
    prepareTaggedRelease();
    repository_.git({"config", "tag.gpgSign", "true"});
    repository_.git({"config", "gpg.program", (repository_.dir().path() / "missing-gpg").string()});

    const Result result = runVersionCommand({.release = true});

    EXPECT_EQ(result.exit_code, kExitGit);
    EXPECT_TRUE(result.err.ends_with(
            "notch: git tag failed: exit code 128\n"
            "notch: core@1.2.1 is committed but not tagged; finish with: git tag -a core@1.2.1 -m core@1.2.1 " +
            head() + "\n"))
            << result.err;
}

// Missing tag warning

TEST_F(VersionCommandTagPatternTest, AMissingTagWithADefaultOneWarnsAndCountsEveryCommit) {
    repository_.commit("feat: first");
    repository_.tag("v1.2.0");
    repository_.commit("fix: b");

    const Result result = runVersionCommand();

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "1.2.0 -> 1.3.0\n");
    EXPECT_EQ(result.err, kMissingTagWarning);
}

TEST_F(VersionCommandTagPatternTest, DryRunWarnsAboutTheMissingTagBeforeSkippedCommits) {
    repository_.commit("feat: first");
    repository_.tag("v1.2.0");
    const std::string skipped = repository_.commit("wip");

    const Result result = runVersionCommand({.dry_run = true});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_TRUE(result.out.starts_with("1.2.0 -> 1.3.0\n")) << result.out;
    EXPECT_EQ(result.err, std::string(kMissingTagWarning) + "notch: skipping " + hash7(skipped) + ": not a Conventional Commit: wip\n");
}

TEST_F(VersionCommandTagPatternTest, TheMissingTagWarningKeepsTheNothingToReleaseExitCode) {
    repository_.commit("docs: a");
    repository_.tag("v1.2.0");

    const Result result = runVersionCommand();

    EXPECT_EQ(result.exit_code, kExitNothingToRelease);
    EXPECT_EQ(result.err, std::string(kMissingTagWarning) + "notch: no releasable commits since the first commit\n");
}

TEST_F(VersionCommandTagPatternTest, TheCommandInTheWarningMakesOnlyLaterCommitsCount) {
    repository_.commit("feat: first");
    repository_.git({"tag", "-a", "v1.2.0", "-m", "v1.2.0"});
    repository_.commit("fix: b");
    ASSERT_EQ(runVersionCommand({.dry_run = true}).err, kMissingTagWarning);

    // The command as the warning prints it, without the shell's quotes.
    repository_.git({"tag", "core@1.2.0", "v1.2.0^{commit}"});
    const Result result = runVersionCommand();

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "1.2.0 -> 1.2.1\n");
    EXPECT_EQ(result.err, "");
}

TEST_F(VersionCommandTagPatternTest, WithNeitherTagEveryCommitCountsWithoutAWarning) {
    repository_.commit("feat: first");
    repository_.commit("fix: b");

    const Result result = runVersionCommand();

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "1.2.0 -> 1.3.0\n");
    EXPECT_EQ(result.err, "");
}

TEST_F(VersionCommandTagPatternTest, WithBothTagsThePatternsOneCountsWithoutAWarning) {
    prepareTaggedRelease();
    repository_.tag("v1.2.0");

    const Result result = runVersionCommand();

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "1.2.0 -> 1.2.1\n");
    EXPECT_EQ(result.err, "");
}

TEST_F(VersionCommandTagPatternTest, ADefaultTagOnATreeGivesNoWarning) {
    repository_.commit("feat: first");
    repository_.git({"tag", "v1.2.0", "HEAD^{tree}"});

    const Result result = runVersionCommand();

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "1.2.0 -> 1.3.0\n");
    EXPECT_EQ(result.err, "");
}

TEST_F(VersionCommandTagPatternTest, BothLinesOfTheWarningStartWithThePrefix) {
    repository_.commit("feat: first");
    repository_.tag("v1.2.0");
    std::ostringstream err;

    workOutVersion(findGit(), project(), {}, kDate, false, "notch: core: ", err);

    EXPECT_EQ(err.str(),
              "notch: core: warning: no tag core@1.2.0, but v1.2.0 exists; counting every commit\n"
              "notch: core: if v1.2.0 is this project's tag, create the missing one first: git tag core@1.2.0 \"v1.2.0^{commit}\"\n");
}

// Bundled Projects

// Runs workOutVersion on the Project at Version 0.1.0.
class VersionCommandBundledTest : public VersionCommandTest {
protected:
    struct WorkedOut {
        std::optional<PendingVersion> pending;
        std::string err;
    };

    WorkedOut workOut(const std::vector<BundledVersion> &bundled, bool report_skipped = false) const {
        std::ostringstream err;
        std::optional<PendingVersion> pending =
                workOutVersion(findGit(), loadProject(projectFile()), bundled, kDate, report_skipped, "notch: demo: ", err);

        return {std::move(pending), err.str()};
    }

    // The names of raised, in order.
    static std::vector<std::string> names(const std::vector<BundledVersion> &raised) {
        std::vector<std::string> names;
        for (const BundledVersion &version : raised) {
            names.push_back(version.name);
        }

        return names;
    }
};

TEST_F(VersionCommandBundledTest, ARaisedBundledProjectAsksForItsLevelWithoutCommits) {
    tagCurrentVersion();

    const WorkedOut result = workOut({{"types", "1.2.0", "1.3.0"}});

    ASSERT_TRUE(result.pending);
    EXPECT_EQ(result.pending->version, "0.2.0");
    EXPECT_EQ(result.pending->tag, "v0.2.0");
    ASSERT_EQ(names(result.pending->raised), std::vector<std::string>{"types"});
    EXPECT_EQ(result.pending->raised[0].recorded, "1.2.0");
    EXPECT_EQ(result.pending->raised[0].current, "1.3.0");
    EXPECT_EQ(result.err, "notch: demo: bundles types 1.2.0 -> 1.3.0\n");
}

TEST_F(VersionCommandBundledTest, TheHighestLevelOfCommitsAndBundledProjectsWins) {
    tagCurrentVersion();
    repository_.commit("fix: a");

    EXPECT_EQ(workOut({{"a", "1.0.0", "1.0.1"}, {"b", "1.0.0", "1.1.0"}, {"c", "1.0.0", "1.0.1"}}).pending->version, "0.2.0");

    repository_.commit("feat!: b");

    EXPECT_EQ(workOut({{"a", "1.0.0", "1.0.1"}}).pending->version, "1.0.0");
}

TEST_F(VersionCommandBundledTest, OnlyRaisedOnesAreKeptNextToEqualAndAheadOnes) {
    tagCurrentVersion();

    const WorkedOut result = workOut({{"ahead", "2.0.0", "1.9.0"}, {"build", "1.0.0+a", "1.0.0+b"}, {"equal", "1.0.0", "1.0.0"}, {"raised", "1.0.0-rc.1", "1.0.0"}});

    ASSERT_TRUE(result.pending);
    EXPECT_EQ(result.pending->version, "0.1.1");
    EXPECT_EQ(names(result.pending->raised), std::vector<std::string>{"raised"});
    EXPECT_EQ(result.err,
              "notch: demo: warning: records ahead 2.0.0, but ahead is at 1.9.0\n"
              "notch: demo: bundles raised 1.0.0-rc.1 -> 1.0.0\n");
}

TEST_F(VersionCommandBundledTest, AnAheadOneAsksForNothing) {
    tagCurrentVersion();

    const WorkedOut result = workOut({{"types", "2.0.0", "1.9.0"}});

    EXPECT_FALSE(result.pending);
    EXPECT_EQ(result.err,
              "notch: demo: warning: records types 2.0.0, but types is at 1.9.0\n"
              "notch: demo: no releasable commits since v0.1.0\n");
}

TEST_F(VersionCommandBundledTest, SkippedCommitsAreNamedBeforeBundledProjects) {
    tagCurrentVersion();
    const std::string skipped = repository_.commit("wip");

    const WorkedOut result = workOut({{"types", "1.2.0", "1.2.1"}}, true);

    EXPECT_EQ(result.err, "notch: demo: skipping " + hash7(skipped) +
                                  ": not a Conventional Commit: wip\n"
                                  "notch: demo: bundles types 1.2.0 -> 1.2.1\n");
}

TEST_F(VersionCommandBundledTest, WorkingOutAVersionOutsideARepositoryThrows) {
    const TempDir elsewhere;
    const Project project = loadProject(elsewhere.write("notch.toml", projectFileText("0.1.0")));
    std::ostringstream err;

    EXPECT_THROW(workOutVersion(findGit(), project, {}, kDate, false, "notch: ", err), GitError);
}

TEST_F(VersionCommandBundledTest, WorkingOutAVersionWithoutCommitsThrowsAlsoWithRaisedOnes) {
    EXPECT_THROW(workOut({}), GitError);
    EXPECT_THROW(workOut({{"types", "1.2.0", "1.3.0"}}), GitError);
}

// With a Workspace

// A repository with the Projects types at 1.2.0, api at 1.4.0, which bundles
// types 1.2.0, and web at 2.0.0, which uses api 1. Each has its Version tag.
class VersionCommandWorkspaceTest : public testing::Test {
protected:
    VersionCommandWorkspaceTest() {
        repository_.commit("chore: start");
        add("types", "1.2.0", "");
        add("api", "1.4.0", "[project.bundles]\ntypes = \"1.2.0\"\n");
        add("web", "2.0.0", "[project.uses]\napi = \"1\"\n");
    }

    void add(const std::string &name, const std::string &version, const std::string &relationships) {
        const std::string text = "[project]\nname = \"" + name + "\"\nversion = \"" + version + "\"\ntag = \"" + name + "@{version}\"\n" + relationships;
        workspace_.projects.push_back(loadProject(repository_.dir().write(name + "/notch.toml", text)));
        repository_.tag(name + "@" + version);
    }

    Project &member(std::string_view name) { return *std::ranges::find(workspace_.projects, name, &Project::name); }

    Result run(std::string_view name, const VersionOptions &options = {}) {
        std::ostringstream out;
        std::ostringstream err;
        const int exit_code = runVersion(member(name), &workspace_, options, kDate, writeFileAtomically, out, err);

        return {exit_code, out.str(), err.str()};
    }

    TestRepository repository_;
    Workspace workspace_;
};

TEST_F(VersionCommandWorkspaceTest, ARaisedBundledProjectGivesTheBundlerAVersion) {
    member("types").version = "1.3.0";
    repository_.tag("types@1.3.0");

    const Result result = run("api");

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "1.4.0 -> 1.5.0\n");
    EXPECT_EQ(result.err, "notch: bundles types 1.2.0 -> 1.3.0\n");
    EXPECT_EQ(loadProject(member("api").file).version, "1.5.0");
    EXPECT_TRUE(std::filesystem::exists(member("api").root / "CHANGELOG.md"));
    EXPECT_FALSE(std::filesystem::exists(member("types").root / "CHANGELOG.md"));
}

TEST_F(VersionCommandWorkspaceTest, AProjectFileThatLostARecordedVersionPrintsItsDiagnosticsAndWritesNothing) {
    member("types").version = "1.3.0";
    const std::string changed = "[project]\nname = \"api\"\nversion = \"1.4.0\"\ntag = \"api@{version}\"\n";
    repository_.dir().write("api/notch.toml", changed);

    const Result result = run("api");

    EXPECT_EQ(result.exit_code, kExitProject);
    EXPECT_EQ(result.out, "1.4.0 -> 1.5.0\n");
    EXPECT_EQ(result.err,
              "notch: bundles types 1.2.0 -> 1.3.0\n"
              "notch: cannot set the version: the Project file has no project.bundles.types string\n");
    EXPECT_EQ(readFile(member("api").file), changed);
    EXPECT_FALSE(std::filesystem::exists(member("api").root / "CHANGELOG.md"));
}

TEST_F(VersionCommandWorkspaceTest, LinesAboutTheProjectLeaveItsNameOutAndNoticesFollow) {
    repository_.commit("feat: a", "types/file.txt");
    const std::string skipped = repository_.commit("wip", "api/file.txt");
    const std::string before = readFile(member("api").file);

    const Result result = run("api", {.dry_run = true});

    EXPECT_EQ(result.exit_code, kExitNothingToRelease);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, "notch: skipping " + hash7(skipped) +
                                  ": not a Conventional Commit: wip\n"
                                  "notch: no releasable commits since api@1.4.0\n"
                                  "notch: types is bundled by api and has something to release; run: notch version types\n");
    EXPECT_EQ(readFile(member("api").file), before);
}

TEST_F(VersionCommandWorkspaceTest, AUsedProjectWithAnotherMajorVersionWarnsAndExitsWithNothingToRelease) {
    member("api").version = "2.0.0";

    const Result result = run("web");

    EXPECT_EQ(result.exit_code, kExitNothingToRelease);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err,
              "notch: no releasable commits since web@2.0.0\n"
              "notch: warning: web uses api 1, but api is at 2.0.0; once web works with it, set api = \"2\" in its [project.uses]\n");
}

TEST_F(VersionCommandWorkspaceTest, ABundlerLeftBehindIsNamed) {
    repository_.commit("feat: a", "types/file.txt");

    const Result result = run("types");

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "1.2.0 -> 1.3.0\n");
    EXPECT_EQ(result.err, "notch: api still bundles types 1.2.0; run: notch version api\n");
}

// JSON

// text as the document holds it, for text whose only special character is "\n".
std::string escapedLines(std::string_view text) {
    std::string escaped;
    for (const char character : text) {
        if (character == '\n') {
            escaped += "\\n";
        } else {
            escaped += character;
        }
    }

    return escaped;
}

// The object of a commit without a scope that isn't breaking.
std::string commitObject(const std::string &hash, const std::string &type, const std::string &subject) {
    return R"({"hash":")" + hash + R"(","type":")" + type + R"(","scope":null,"subject":")" + subject +
           R"(","breaking":false,"breaking_note":null})";
}

// What the document says about its only Project. The default is demo going from
// 0.1.0 to 0.2.0, not released, seen from its own Project root.
struct ExpectedProject {
    std::string name = "demo";
    std::string folder = ".";
    std::string previous_version = "0.1.0";
    std::string version = "0.2.0";
    std::string bump = "minor";
    std::string tag = "v0.2.0";
    std::string changelog = "";       // as the Changelog holds it
    std::string commits = "";         // the inside of the array
    std::string bundles = "";         // the inside of the array
    std::string release_commit = "";  // null when empty
    bool tagged = false;
};

std::string documentOf(const ExpectedProject &project) {
    const std::string release_commit = project.release_commit.empty() ? "null" : '"' + project.release_commit + '"';

    return R"({"projects":[{"name":")" + project.name +
           R"(","folder":")" + project.folder +
           R"(","previous_version":")" + project.previous_version +
           R"(","version":")" + project.version +
           R"(","bump":")" + project.bump +
           R"(","tag":")" + project.tag +
           R"(","main":false)" +
           R"(,"changelog":")" + escapedLines(project.changelog) +
           R"(","commits":[)" + project.commits +
           R"(],"bundles":[)" + project.bundles +
           R"(],"release_commit":)" + release_commit +
           R"(,"tagged":)" + (project.tagged ? "true" : "false") + "}]}\n";
}

constexpr std::string_view kEmptyDocument = "{\"projects\":[]}\n";

// Runs with json in the Project root. Commits and tags get a fixed date, so that
// the same Release made twice has the same hash.
class VersionCommandJsonTest : public VersionCommandTest {
protected:
    VersionCommandJsonTest()
        : author_date_("GIT_AUTHOR_DATE", "2026-12-24T12:00:00Z"),
          committer_date_("GIT_COMMITTER_DATE", "2026-12-24T12:00:00Z"),
          current_(repository_.dir().path()) {}

    Result runJson(VersionOptions options = {}, const FileWriter &write_file = writeFileAtomically) const {
        options.json = true;
        return runWith(loadProject(projectFile()), options, write_file);
    }

    // The section in a Changelog that notch created.
    std::string writtenSection() const {
        const std::string title = "# Changelog\n\n";
        const std::string content = readFile(changelogFile());
        EXPECT_TRUE(content.starts_with(title)) << content;

        return content.substr(title.size());
    }

    // The document of the Project after prepareRelease, whose last commit is feature.
    static ExpectedProject preparedProject(const std::string &feature) {
        return {.changelog = "## 0.2.0 (2026-12-24)\n\n### Features\n\n- a (" + hash7(feature) + ")\n\n",
                .commits = commitObject(feature, "feat", "a")};
    }

    // The hash of HEAD, without a newline.
    std::string head() const {
        std::string hash = repository_.git({"rev-parse", "HEAD"});
        hash.pop_back();

        return hash;
    }

    void makeTagsFail() const {
        repository_.git({"config", "tag.gpgSign", "true"});
        repository_.git({"config", "gpg.program", (repository_.dir().path() / "missing-gpg").string()});
    }

private:
    ScopedEnvironmentVariable author_date_;
    ScopedEnvironmentVariable committer_date_;
    ScopedCurrentPath current_;
};

TEST_F(VersionCommandJsonTest, PrintsTheDocumentAndWritesTheSameFilesAsWithoutJson) {
    const std::string feature = prepareRelease();
    ASSERT_EQ(runVersionCommand().exit_code, kExitOk);
    const std::string project_file = readFile(projectFile());
    const std::string changelog = readFile(changelogFile());
    setVersion("0.1.0");
    std::filesystem::remove(changelogFile());

    const Result result = runJson();

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, documentOf(preparedProject(feature)));
    EXPECT_EQ(result.err, "");
    EXPECT_EQ(readFile(projectFile()), project_file);
    EXPECT_EQ(readFile(changelogFile()), changelog);
}

TEST_F(VersionCommandJsonTest, ChangelogIsExactlyTheTextAddedToTheChangelog) {
    const std::string before = "# Changelog\n\nAll changes.\n\n";
    const std::string after = "## 0.1.0\n\n- first\n";
    trackChangelog(before + after);
    const std::string feature = prepareRelease();

    const Result result = runJson();

    const std::string content = readFile(changelogFile());
    ASSERT_TRUE(content.starts_with(before)) << content;
    ASSERT_TRUE(content.ends_with(after)) << content;
    ExpectedProject expected = preparedProject(feature);
    expected.changelog = content.substr(before.size(), content.size() - before.size() - after.size());
    EXPECT_EQ(result.out, documentOf(expected));
}

TEST_F(VersionCommandJsonTest, AFixGivesPatch) {
    tagCurrentVersion();
    const std::string fix = repository_.commit("fix: a");

    const Result result = runJson();

    EXPECT_EQ(result.out, documentOf({.version = "0.1.1",
                                      .bump = "patch",
                                      .tag = "v0.1.1",
                                      .changelog = writtenSection(),
                                      .commits = commitObject(fix, "fix", "a")}));
}

TEST_F(VersionCommandJsonTest, ABreakingCommitGivesMajorAndItsNote) {
    tagCurrentVersion();
    const std::string breaking = repository_.commit("fix(io)!: a\n\nBREAKING CHANGE: use b\n");

    const Result result = runJson();

    EXPECT_EQ(result.out, documentOf({.version = "1.0.0",
                                      .bump = "major",
                                      .tag = "v1.0.0",
                                      .changelog = writtenSection(),
                                      .commits = R"({"hash":")" + breaking +
                                                 R"(","type":"fix","scope":"io","subject":"a","breaking":true,"breaking_note":"use b"})"}));
}

TEST_F(VersionCommandJsonTest, AFixAfterAPrereleaseGivesPatch) {
    setVersion("1.0.0-rc.1");
    const std::string fix = repository_.commit("fix: a");

    const Result result = runJson();

    EXPECT_EQ(result.out, documentOf({.previous_version = "1.0.0-rc.1",
                                      .version = "1.0.0",
                                      .bump = "patch",
                                      .tag = "v1.0.0",
                                      .changelog = writtenSection(),
                                      .commits = commitObject(fix, "fix", "a")}));
}

TEST_F(VersionCommandJsonTest, CommitsAreAllConventionalOnesNewestFirst) {
    tagCurrentVersion();
    const std::string docs = repository_.commit("docs: a");
    const std::string feature = repository_.commit("feat: b");
    repository_.commit("not a conventional commit");
    const std::string chore = repository_.commit("chore: c");

    const Result result = runJson();

    EXPECT_EQ(result.err, "");
    EXPECT_EQ(result.out, documentOf({.changelog = writtenSection(),
                                      .commits = commitObject(chore, "chore", "c") + ',' + commitObject(feature, "feat", "b") + ',' +
                                                 commitObject(docs, "docs", "a")}));
}

TEST_F(VersionCommandJsonTest, TagFollowsTheTagPattern) {
    ExpectedProject expected = preparedProject(prepareRelease());
    expected.tag = "core@0.2.0";
    repository_.git({"tag", "--no-sign", "core@0.1.0", "v0.1.0"});
    Project project = loadProject(projectFile());
    project.tag_pattern = "core@{version}";

    const Result result = runWith(project, {.json = true}, writeFileAtomically);

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, documentOf(expected));
}

TEST_F(VersionCommandJsonTest, NothingToReleasePrintsAnEmptyDocument) {
    prepareRelease();
    repository_.tag("v0.2.0");
    setVersion("0.2.0");
    repository_.git({"add", "--", "notch.toml"});
    repository_.commit("docs: a");

    for (const bool dry_run : {false, true}) {
        for (const bool release : {false, true}) {
            const Result result = runJson({.dry_run = dry_run, .release = release});

            EXPECT_EQ(result.exit_code, kExitNothingToRelease);
            EXPECT_EQ(result.out, kEmptyDocument);
            EXPECT_EQ(result.err, "notch: no releasable commits since v0.2.0\n");
        }
    }
}

TEST_F(VersionCommandJsonTest, ADryRunPrintsTheDocumentAndChangesNothing) {
    const std::string feature = prepareRelease();
    const std::string before = repository_.state();

    for (const bool release : {false, true}) {
        SCOPED_TRACE(release ? "with release" : "without release");

        const Result result = runJson({.dry_run = true, .release = release});

        EXPECT_EQ(result.exit_code, kExitOk);
        EXPECT_EQ(result.out, documentOf(preparedProject(feature)));
        EXPECT_EQ(result.err, "");
        EXPECT_EQ(repository_.state(), before);
        EXPECT_EQ(readFile(projectFile()), projectFileText("0.1.0"));
        EXPECT_FALSE(std::filesystem::exists(changelogFile()));
    }
}

TEST_F(VersionCommandJsonTest, ADryRunPrintsTheSameProblemsAsWithoutJson) {
    prepareRelease();
    const std::string skipped = repository_.commit("wip");

    const Result text = dryRun();
    const Result json = runJson({.dry_run = true});

    EXPECT_EQ(text.err, "notch: skipping " + hash7(skipped) + ": not a Conventional Commit: wip\n");
    EXPECT_EQ(json.err, text.err);
    EXPECT_EQ(json.exit_code, text.exit_code);
}

TEST_F(VersionCommandJsonTest, AReleaseHasTheCommitThatTheTagPointsTo) {
    ExpectedProject expected = preparedProject(prepareRelease());

    const Result result = runJson({.release = true});

    expected.release_commit = head();
    expected.tagged = true;
    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, documentOf(expected));
    EXPECT_EQ(result.err, "");
    EXPECT_EQ(repository_.git({"rev-parse", "v0.2.0^{commit}"}), head() + "\n");
    EXPECT_EQ(repository_.git({"log", "-1", "--format=%s"}), "chore(release): v0.2.0\n");
}

TEST_F(VersionCommandJsonTest, ARejectedCommitGivesNoReleaseCommit) {
    const std::string feature = prepareRelease();
    repository_.addHook("pre-commit", "echo rejected >&2\nexit 1\n");
    const std::string before = repository_.state();

    const Result result = runJson({.release = true});

    EXPECT_EQ(result.exit_code, kExitGit);
    EXPECT_EQ(result.out, documentOf(preparedProject(feature)));
    EXPECT_EQ(result.err, "rejected\nnotch: git commit failed: exit code 1\n");
    EXPECT_EQ(repository_.state(), before);
}

TEST_F(VersionCommandJsonTest, AFailedTagGivesTheReleaseCommitAndTheSameProblemsAsWithoutJson) {
    const std::string feature = prepareRelease();
    makeTagsFail();
    const Result text = release();
    const std::string text_head = head();
    repository_.git({"reset", "--quiet", "--hard", feature});

    const Result json = runJson({.release = true});

    ExpectedProject expected = preparedProject(feature);
    expected.release_commit = head();
    EXPECT_NE(head(), feature);
    EXPECT_EQ(json.exit_code, kExitGit);
    EXPECT_EQ(json.out, documentOf(expected));
    EXPECT_EQ(repository_.git({"tag", "--list", "v0.2.0"}), "");
    EXPECT_TRUE(json.err.ends_with("finish with: git tag -a v0.2.0 -m v0.2.0 " + head() + "\n")) << json.err;
    ASSERT_EQ(head(), text_head);
    EXPECT_EQ(json.err, text.err);
}

TEST_F(VersionCommandJsonTest, AReleaseThatCannotWriteTheChangelogPrintsTheDocument) {
    const std::string feature = prepareRelease();

    const Result result = runJson({.release = true}, failingFor("CHANGELOG.md"));

    EXPECT_EQ(result.exit_code, kExitWrite);
    EXPECT_EQ(result.out, documentOf(preparedProject(feature)));
    EXPECT_EQ(result.err, withPath("notch: cannot write ", changelogFile()) + ": " + noSpace() + "\n");
}

TEST_F(VersionCommandJsonTest, AProjectFileThatLostItsVersionPrintsTheDocumentOnlyWithRelease) {
    const std::string feature = prepareRelease();
    const Project project = loadProject(projectFile());
    repository_.dir().write("notch.toml", "[project]\nname = \"demo\"\n");
    repository_.git({"add", "--", "notch.toml"});
    const std::string chore = repository_.commit("chore: drop the version");
    ExpectedProject expected = preparedProject(feature);
    expected.commits = commitObject(chore, "chore", "drop the version") + ',' + expected.commits;
    std::ostringstream ignored;
    expected.changelog = workOutVersion(findGit(), project, {}, kDate, false, "", ignored).value().section;

    for (const bool release : {false, true}) {
        SCOPED_TRACE(release ? "with release" : "without release");

        const Result result = runWith(project, {.release = release, .json = true}, writeFileAtomically);

        EXPECT_EQ(result.exit_code, kExitProject);
        EXPECT_EQ(result.out, release ? documentOf(expected) : "");
        EXPECT_EQ(result.err, "notch: cannot set the version: the Project file has no project.version string\n");
        EXPECT_FALSE(std::filesystem::exists(changelogFile()));
    }
}

TEST_F(VersionCommandJsonTest, OutsideARepositoryPrintsNoDocument) {
    const TempDir elsewhere;
    const Project project = loadProject(elsewhere.write("notch.toml", projectFileText("0.1.0")));

    for (const bool release : {false, true}) {
        const Result result = runWith(project, {.release = release, .json = true}, writeFileAtomically);

        EXPECT_EQ(result.exit_code, kExitGit);
        EXPECT_EQ(result.out, "");
        EXPECT_EQ(result.err, withPath("notch: ", elsewhere.path()) + " is not in a git repository\n");
    }
}

TEST_F(VersionCommandJsonTest, ARefusedReleasePrintsNoDocument) {
    prepareRelease();
    repository_.tag("v0.2.0");

    const Result existing_tag = runJson({.release = true});

    EXPECT_EQ(existing_tag.exit_code, kExitReleaseRefused);
    EXPECT_EQ(existing_tag.out, "");
    EXPECT_EQ(existing_tag.err, "notch: cannot release: tag v0.2.0 already exists\n");

    repository_.dir().write("file.txt", "changed\n");

    const Result uncommitted = runJson({.release = true});

    EXPECT_EQ(uncommitted.exit_code, kExitReleaseRefused);
    EXPECT_EQ(uncommitted.out, "");
    EXPECT_EQ(uncommitted.err, "notch: cannot release: tracked files have uncommitted changes\n");
}

TEST_F(VersionCommandJsonTest, AFailedWriteWithoutReleasePrintsNoDocument) {
    prepareRelease();

    const Result result = runJson({}, failingFor("notch.toml"));

    EXPECT_EQ(result.exit_code, kExitWrite);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, withPath("notch: cannot write ", projectFile()) + ": " + noSpace() + "\n" +
                                  withPath("notch: ", changelogFile()) + " was already written\n");
}

TEST_F(VersionCommandWorkspaceTest, JsonGivesABundlerWithoutCommitsItsBundles) {
    member("types").version = "1.3.0";
    repository_.tag("types@1.3.0");
    const ScopedCurrentPath current(repository_.dir().path());

    const Result result = run("api", {.json = true});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, documentOf({.name = "api",
                                      .folder = "api",
                                      .previous_version = "1.4.0",
                                      .version = "1.5.0",
                                      .tag = "api@1.5.0",
                                      .changelog = "## 1.5.0 (2026-12-24)\n\n### Bundled projects\n\n- types 1.2.0 -> 1.3.0\n\n",
                                      .bundles = R"({"name":"types","previous_version":"1.2.0","version":"1.3.0"})"}));
    EXPECT_EQ(result.err, "notch: bundles types 1.2.0 -> 1.3.0\n");
}

// Date

TEST(VersionCommandDateTest, LocalDateIsWrittenAsYearMonthDay) {
    const std::string date = localDate();

    ASSERT_EQ(date.size(), 10U);
    for (std::size_t i = 0; i < date.size(); ++i) {
        if (i == 4 || i == 7) {
            EXPECT_EQ(date[i], '-') << date;
        } else {
            EXPECT_TRUE(date[i] >= '0' && date[i] <= '9') << date;
        }
    }
}

#ifndef _WIN32
TEST(VersionCommandDateTest, LocalDateFollowsTheTimeZone) {
    // POSIX offsets are west of UTC: these zones are 26 hours apart, so their
    // dates always differ.
    const auto date_in = [](const std::string &zone) {
        const ScopedEnvironmentVariable time_zone("TZ", zone);
        return localDate();
    };

    EXPECT_GT(date_in("EAST-14"), date_in("WEST12"));
}
#endif

}  // namespace
}  // namespace notch
