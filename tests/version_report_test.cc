// Tests of the JSON document of `notch version --json` and of when it is printed,
// as exact text, and of the parts of it that workOutVersion finds in a real
// repository.

#include "notch/version_report.h"

#include <cstddef>
#include <filesystem>
#include <optional>
#include <ostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "git_test_support.h"
#include "notch/cli.h"
#include "notch/git.h"
#include "notch/project.h"
#include "notch/version_command.h"
#include "notch/version_steps.h"
#include "notch/versioning.h"
#include "test_support.h"

namespace notch {
namespace {

constexpr std::string_view kEmptyDocument = "{\"projects\":[]}\n";

// U+FFFD in UTF-8.
const std::string kReplacement = "\xEF\xBF\xBD";

std::string printed(const VersionReport &report) {
    std::ostringstream out;
    printVersionReport(report, out);

    return out.str();
}

// A Project without commits and bundles.
ReportedProject coreProject() {
    ReportedProject project;
    project.name = "core";
    project.folder = ".";
    project.previous_version = "1.2.0";
    project.pending.version = "1.2.1";
    project.pending.bump = Bump::kPatch;
    project.pending.tag = "v1.2.1";
    project.pending.section = "text";

    return project;
}

// How coreProject is printed, without the brackets around it.
constexpr std::string_view kCoreObject =
        R"({"name":"core","folder":".","previous_version":"1.2.0","version":"1.2.1","bump":"patch","tag":"v1.2.1","main":false,)"
        R"("changelog":"text","commits":[],"bundles":[],"release_commit":null,"tagged":false})";

std::string documentWith(std::string_view objects) {
    return "{\"projects\":[" + std::string(objects) + "]}\n";
}

// text with its only from replaced by to.
std::string replaced(std::string_view text, std::string_view from, std::string_view to) {
    std::string result(text);
    return result.replace(result.find(from), from.size(), to);
}

// What the string of a Changelog section with text holds in the document.
std::string printedText(const std::string &text) {
    ReportedProject project = coreProject();
    project.pending.section = text;
    const std::string document = printed({{project}});

    const std::string whole = documentWith(kCoreObject);
    const std::size_t start = whole.find("text");
    const std::size_t end = whole.size() - start - 4;
    EXPECT_EQ(document.substr(0, start), whole.substr(0, start));
    EXPECT_EQ(document.substr(document.size() - end), whole.substr(start + 4));

    return document.substr(start, document.size() - start - end);
}

TEST(VersionReportTest, WithoutProjectsPrintsAnEmptyArray) {
    EXPECT_EQ(printed({}), kEmptyDocument);
}

TEST(VersionReportTest, PrintsEveryKeyOnOneLine) {
    ReportedProject project;
    project.name = "api";
    project.folder = "services/api";
    project.previous_version = "1.4.0";
    project.pending.version = "1.5.0";
    project.pending.bump = Bump::kMinor;
    project.pending.tag = "api@1.5.0";
    project.pending.section =
            "## 1.5.0 (2026-12-27)\n\n### Features\n\n- **auth:** add tokens (1a2b3c4)\n\n"
            "### Bundled projects\n\n- types 1.2.0 -> 1.3.0\n\n";
    project.pending.commits = {{"1a2b3c4d5e6f708192a3b4c5d6e7f8091a2b3c4d", "feat", "auth", "add tokens", false, ""}};
    project.pending.raised = {{"types", "1.2.0", "1.3.0"}};

    EXPECT_EQ(printed({{project}}),
              R"({"projects":[{"name":"api","folder":"services/api","previous_version":"1.4.0","version":"1.5.0",)"
              R"("bump":"minor","tag":"api@1.5.0","main":false,)"
              R"("changelog":"## 1.5.0 (2026-12-27)\n\n### Features\n\n- **auth:** add tokens (1a2b3c4)\n\n)"
              R"(### Bundled projects\n\n- types 1.2.0 -> 1.3.0\n\n",)"
              R"("commits":[{"hash":"1a2b3c4d5e6f708192a3b4c5d6e7f8091a2b3c4d","type":"feat","scope":"auth",)"
              R"("subject":"add tokens","breaking":false,"breaking_note":null}],)"
              R"("bundles":[{"name":"types","previous_version":"1.2.0","version":"1.3.0"}],)"
              R"("release_commit":null,"tagged":false}]})"
              "\n");
}

TEST(VersionReportTest, PrintsAMarkedProjectAsMain) {
    ReportedProject project = coreProject();
    project.is_main = true;

    EXPECT_EQ(printed({{project}}), documentWith(replaced(kCoreObject, R"("main":false)", R"("main":true)")));
}

TEST(VersionReportTest, AbsentScopeAndNoteAreNullAndPresentOnesStrings) {
    ReportedProject project = coreProject();
    project.pending.commits = {{"bbb", "feat", "", "drop it", true, "use the other one"}, {"aaa", "fix", "io", "close it", false, ""}};

    EXPECT_EQ(printed({{project}}),
              documentWith(replaced(kCoreObject, R"("commits":[])",
                                    R"("commits":[{"hash":"bbb","type":"feat","scope":null,"subject":"drop it","breaking":true,)"
                                    R"("breaking_note":"use the other one"},{"hash":"aaa","type":"fix","scope":"io",)"
                                    R"("subject":"close it","breaking":false,"breaking_note":null}])")));
}

TEST(VersionReportTest, SeparatesSeveralBundles) {
    ReportedProject project = coreProject();
    project.pending.raised = {{"a", "1.0.0", "1.0.1"}, {"b", "2.0.0", "2.1.0"}};

    EXPECT_EQ(printed({{project}}),
              documentWith(replaced(kCoreObject, R"("bundles":[])",
                                    R"("bundles":[{"name":"a","previous_version":"1.0.0","version":"1.0.1"},)"
                                    R"({"name":"b","previous_version":"2.0.0","version":"2.1.0"}])")));
}

TEST(VersionReportTest, AReleasedProjectHasItsCommitAndIsTagged) {
    ReportedProject project = coreProject();
    project.release_commit = "0123456789abcdef0123456789abcdef01234567";
    project.tagged = true;

    EXPECT_EQ(printed({{project}}),
              documentWith(replaced(kCoreObject, R"("release_commit":null,"tagged":false)",
                                    R"("release_commit":"0123456789abcdef0123456789abcdef01234567","tagged":true)")));
}

TEST(VersionReportTest, ACommittedProjectWithoutItsTagIsNotTagged) {
    ReportedProject project = coreProject();
    project.release_commit = "0123";

    EXPECT_EQ(printed({{project}}), documentWith(replaced(kCoreObject, R"("release_commit":null)", R"("release_commit":"0123")")));
}

TEST(VersionReportTest, NamesEachBump) {
    ReportedProject major = coreProject();
    major.pending.bump = Bump::kMajor;
    ReportedProject minor = coreProject();
    minor.pending.bump = Bump::kMinor;

    EXPECT_EQ(printed({{major}}), documentWith(replaced(kCoreObject, "patch", "major")));
    EXPECT_EQ(printed({{minor}}), documentWith(replaced(kCoreObject, "patch", "minor")));
    EXPECT_EQ(printed({{coreProject()}}), documentWith(kCoreObject));
}

TEST(VersionReportTest, WithoutABumpThrowsAndPrintsNothing) {
    ReportedProject project = coreProject();
    project.pending.bump = Bump::kNone;
    std::ostringstream out;

    EXPECT_THROW(printVersionReport({{coreProject(), project}}, out), std::invalid_argument);
    EXPECT_EQ(out.str(), "");
}

TEST(VersionReportTest, KeepsTheOrderOfProjects) {
    ReportedProject first = coreProject();
    first.name = "zebra";

    EXPECT_EQ(printed({{first, coreProject()}}),
              documentWith(replaced(kCoreObject, "core", "zebra") + "," + std::string(kCoreObject)));
}

TEST(VersionReportTest, EscapesEveryText) {
    ReportedProject project;
    project.name = "\"1";
    project.folder = "\"2";
    project.previous_version = "\"3";
    project.pending.version = "\"4";
    project.pending.bump = Bump::kPatch;
    project.pending.tag = "\"5";
    project.pending.section = "\"6";
    project.pending.commits = {{"\"7", "\"8", "\"9", "\"10", true, "\"11"}};
    project.pending.raised = {{"\"12", "\"13", "\"14"}};
    project.release_commit = "\"15";

    EXPECT_EQ(printed({{project}}),
              R"({"projects":[{"name":"\"1","folder":"\"2","previous_version":"\"3","version":"\"4","bump":"patch",)"
              R"("tag":"\"5","main":false,"changelog":"\"6","commits":[{"hash":"\"7","type":"\"8","scope":"\"9","subject":"\"10",)"
              R"("breaking":true,"breaking_note":"\"11"}],)"
              R"("bundles":[{"name":"\"12","previous_version":"\"13","version":"\"14"}],)"
              R"("release_commit":"\"15","tagged":false}]})"
              "\n");
}

TEST(VersionReportTest, EscapesQuotesAndBackslashes) {
    EXPECT_EQ(printedText(R"(a "b" \c)"), R"(a \"b\" \\c)");
}

TEST(VersionReportTest, EscapesEveryControlCharacterBelowSpace) {
    std::string text;
    for (char character = 0; character < 0x20; ++character) {
        text += character;
    }

    EXPECT_EQ(printedText(text),
              R"(\u0000\u0001\u0002\u0003\u0004\u0005\u0006\u0007\b\t\n\u000b\f\r\u000e\u000f)"
              R"(\u0010\u0011\u0012\u0013\u0014\u0015\u0016\u0017\u0018\u0019\u001a\u001b\u001c\u001d\u001e\u001f)");
}

TEST(VersionReportTest, KeepsOtherCharacters) {
    // DEL, then the first and last character of each length of UTF-8, those around
    // the surrogates, e with an acute accent, and an emoji.
    const std::vector<std::string> texts{" /'<>&~", "\x7F", "\xC2\x80", "\xDF\xBF", "\xE0\xA0\x80", "\xEF\xBF\xBF",
                                         "\xED\x9F\xBF", "\xEE\x80\x80", "\xF0\x90\x80\x80", "\xF4\x8F\xBF\xBF",
                                         "caf\xC3\xA9", "\xF0\x9F\x9A\x80 go"};
    for (const std::string &text : texts) {
        EXPECT_EQ(printedText(text), text);
    }
}

TEST(VersionReportTest, ReplacesEachInvalidByte) {
    const std::string &bad = kReplacement;

    EXPECT_EQ(printedText("a\x80z"), "a" + bad + "z") << "a lone continuation byte";
    EXPECT_EQ(printedText("a\xFFz"), "a" + bad + "z") << "a byte that UTF-8 never has";
    EXPECT_EQ(printedText("a\xC3"), "a" + bad) << "two bytes, cut off by the end";
    EXPECT_EQ(printedText("a\xE2\x82"), "a" + bad + bad) << "three bytes, cut off by the end";
    EXPECT_EQ(printedText("a\xF0\x9F\x9A"), "a" + bad + bad + bad) << "four bytes, cut off by the end";
    EXPECT_EQ(printedText("a\xE2\x82z"), "a" + bad + bad + "z") << "cut off by an ASCII character";
    EXPECT_EQ(printedText("a\xC3\"z"), "a" + bad + "\\\"z") << "cut off by a character to escape";
    EXPECT_EQ(printedText("a\xE2\x82\xC3\xA9z"), "a" + bad + bad + "\xC3\xA9z") << "cut off by a valid sequence";
    EXPECT_EQ(printedText("\xC0\xAF"), bad + bad) << "overlong, two bytes";
    EXPECT_EQ(printedText("\xC1\xBF"), bad + bad) << "overlong, two bytes, the last one";
    EXPECT_EQ(printedText("\xE0\x9F\xBF"), bad + bad + bad) << "overlong, three bytes";
    EXPECT_EQ(printedText("\xF0\x8F\xBF\xBF"), bad + bad + bad + bad) << "overlong, four bytes";
    EXPECT_EQ(printedText("\xED\xA0\x80"), bad + bad + bad) << "the first surrogate";
    EXPECT_EQ(printedText("\xED\xBF\xBF"), bad + bad + bad) << "the last surrogate";
    EXPECT_EQ(printedText("\xF4\x90\x80\x80"), bad + bad + bad + bad) << "above U+10FFFF";
    EXPECT_EQ(printedText("\xF5\x80\x80\x80"), bad + bad + bad + bad) << "far above U+10FFFF";
}

// Each test gets an empty folder with a Project in libs/core.
class ReportedProjectTest : public testing::Test {
protected:
    ReportedProjectTest()
        : root_(work_.mkdir("libs/core")) {}

    // The folder of the entry for the Project in root, from the current folder.
    static std::string folderOf(const std::filesystem::path &root) {
        Project project;
        project.root = root;

        return reportedProject(project, {}).folder;
    }

    // As folderOf, for the Project in libs/core, from the folder current.
    std::string folderFrom(const std::filesystem::path &current) const {
        const ScopedCurrentPath scoped(current);
        return folderOf(root_);
    }

    TempDir work_;
    std::filesystem::path root_;
};

TEST_F(ReportedProjectTest, HoldsTheProjectBeforeAnyRelease) {
    Project project;
    project.name = "core";
    project.version = "1.2.0";
    project.root = root_;
    PendingVersion pending = coreProject().pending;
    pending.commits = {{"aaa", "fix", "", "close it", false, ""}};
    pending.raised = {{"types", "1.0.0", "1.0.1"}};
    const ScopedCurrentPath current(root_);

    const ReportedProject reported = reportedProject(project, pending);

    EXPECT_EQ(printed({{reported}}),
              documentWith(replaced(kCoreObject, R"("commits":[],"bundles":[])",
                                    R"("commits":[{"hash":"aaa","type":"fix","scope":null,"subject":"close it",)"
                                    R"("breaking":false,"breaking_note":null}],)"
                                    R"("bundles":[{"name":"types","previous_version":"1.0.0","version":"1.0.1"}])")));
}

TEST_F(ReportedProjectTest, CopiesMainFromTheProject) {
    Project project;
    project.name = "core";
    project.version = "1.2.0";
    project.root = root_;
    project.is_main = true;
    const ScopedCurrentPath current(root_);

    const ReportedProject reported = reportedProject(project, coreProject().pending);

    EXPECT_TRUE(reported.is_main);
    EXPECT_EQ(printed({{reported}}), documentWith(replaced(kCoreObject, R"("main":false)", R"("main":true)")));
}

TEST_F(ReportedProjectTest, FolderIsRelativeToTheCurrentFolder) {
    EXPECT_EQ(folderFrom(root_), ".");
    EXPECT_EQ(folderFrom(work_.path()), "libs/core");
    EXPECT_EQ(folderFrom(work_.mkdir("libs/core/src")), "..");
    EXPECT_EQ(folderFrom(work_.mkdir("libs/core/src/deep")), "../..");
    EXPECT_EQ(folderFrom(work_.mkdir("libs/ui")), "../core");
    EXPECT_EQ(folderFrom(work_.mkdir("apps/web")), "../../libs/core");
}

TEST_F(ReportedProjectTest, FolderIsUtf8) {
    const std::filesystem::path root = work_.mkdir(std::filesystem::path(u8"libs/caf\u00E9"));
    const ScopedCurrentPath current(work_.path());

    EXPECT_EQ(folderOf(root), "libs/caf\xC3\xA9");
}

#ifndef _WIN32
TEST_F(ReportedProjectTest, FolderResolvesSymlinks) {
    const std::filesystem::path link = work_.path() / "link";
    std::filesystem::create_directory_symlink(root_, link);

    const ScopedCurrentPath current(work_.path());
    EXPECT_EQ(folderOf(link), "libs/core");

    const ScopedCurrentPath through_link(link);
    EXPECT_EQ(folderOf(link), ".");
    EXPECT_EQ(folderOf(root_), ".");
}

TEST_F(ReportedProjectTest, FolderIsAbsoluteWhenTheCurrentFolderCannotBeRead) {
    const std::filesystem::path link = work_.path() / "link";
    std::filesystem::create_directory_symlink(root_, link);
    const std::filesystem::path gone = work_.mkdir("gone");
    const ScopedCurrentPath current(gone);
    std::filesystem::remove(gone);

    EXPECT_EQ(folderOf(root_), root_.string());
    EXPECT_EQ(folderOf(link), root_.string());
}
#endif

// What runWithReport gave.
struct RunResult {
    int exit_code;
    std::string out;
};

// Runs fake steps that print "text\n", add coreProject to the report when
// adds_project is set, and return exit_code.
RunResult runFake(const VersionOptions &options, bool adds_project, int exit_code) {
    std::ostringstream out;
    const int result = runWithReport(options, out, [&](VersionReport &report, std::ostream &text_out) {
        EXPECT_TRUE(report.projects.empty());

        text_out << "text\n";
        if (adds_project) {
            report.projects.push_back(coreProject());
        }
        return exit_code;
    });

    return {result, out.str()};
}

VersionOptions jsonOptions(bool dry_run, bool release) {
    VersionOptions options;
    options.dry_run = dry_run;
    options.release = release;
    options.json = true;

    return options;
}

TEST(RunWithReportTest, WithoutJsonPrintsOnlyTheText) {
    for (const int exit_code : {kExitOk, kExitNothingToRelease, kExitGit}) {
        for (const bool release : {false, true}) {
            VersionOptions options;
            options.release = release;

            const RunResult result = runFake(options, true, exit_code);

            EXPECT_EQ(result.exit_code, exit_code);
            EXPECT_EQ(result.out, "text\n");
        }
    }
}

TEST(RunWithReportTest, SuccessPrintsOnlyTheDocument) {
    for (const bool dry_run : {false, true}) {
        for (const bool release : {false, true}) {
            const RunResult result = runFake(jsonOptions(dry_run, release), true, kExitOk);

            EXPECT_EQ(result.exit_code, kExitOk);
            EXPECT_EQ(result.out, documentWith(kCoreObject));
        }
    }
}

TEST(RunWithReportTest, NothingToReleasePrintsAnEmptyDocument) {
    for (const bool release : {false, true}) {
        const RunResult result = runFake(jsonOptions(false, release), false, kExitNothingToRelease);

        EXPECT_EQ(result.exit_code, kExitNothingToRelease);
        EXPECT_EQ(result.out, kEmptyDocument);
    }
}

TEST(RunWithReportTest, AFailedReleasePrintsTheDocument) {
    for (const int exit_code : {kExitProject, kExitGit, kExitWrite}) {
        const RunResult result = runFake(jsonOptions(false, true), true, exit_code);

        EXPECT_EQ(result.exit_code, exit_code);
        EXPECT_EQ(result.out, documentWith(kCoreObject));
    }
}

TEST(RunWithReportTest, AFailedReleasePrintsWhatWasDone) {
    std::ostringstream out;

    const int exit_code = runWithReport(jsonOptions(false, true), out, [](VersionReport &report, std::ostream &) {
        report.projects.push_back(coreProject());
        report.projects.front().release_commit = "0123";
        return kExitGit;
    });

    EXPECT_EQ(exit_code, kExitGit);
    EXPECT_EQ(out.str(), documentWith(replaced(kCoreObject, R"("release_commit":null)", R"("release_commit":"0123")")));
}

TEST(RunWithReportTest, AReleaseThatFailsBeforeItHasProjectsPrintsNothing) {
    for (const int exit_code : {kExitProject, kExitGit, kExitWrite, kExitReleaseRefused}) {
        const RunResult result = runFake(jsonOptions(false, true), false, exit_code);

        EXPECT_EQ(result.exit_code, exit_code);
        EXPECT_EQ(result.out, "");
    }
}

TEST(RunWithReportTest, AFailureWithoutReleasePrintsNothing) {
    for (const int exit_code : {kExitProject, kExitGit, kExitWrite}) {
        const RunResult result = runFake(jsonOptions(false, false), true, exit_code);

        EXPECT_EQ(result.exit_code, exit_code);
        EXPECT_EQ(result.out, "");
    }
}

TEST(RunWithReportTest, PassesAnExceptionOnWithoutADocument) {
    std::ostringstream out;
    const VersionRun steps = [](VersionReport &report, std::ostream &) -> int {
        report.projects.push_back(coreProject());
        throw GitError("git failed");
    };

    EXPECT_THROW(runWithReport(jsonOptions(false, true), out, steps), GitError);
    EXPECT_EQ(out.str(), "");
}

// Tests of the bump and commits of workOutVersion, for a Project in the root of a
// repository.
class PendingVersionTest : public testing::Test {
protected:
    // The pending Version of a Project at version, whose Version tag, when it has
    // one, is v<version>.
    std::optional<PendingVersion> workOut(const std::string &version, const std::vector<BundledVersion> &bundled = {}) const {
        Project project;
        project.name = "core";
        project.version = version;
        project.root = repository_.dir().path();
        project.file = project.root / "notch.toml";
        std::ostringstream err;

        return workOutVersion(findGit(), project, bundled, "2026-12-27", false, "notch: ", err);
    }

    TestRepository repository_;
};

TEST_F(PendingVersionTest, BumpIsTheHighestLevelAskedFor) {
    repository_.commit("chore: start");
    repository_.tag("v1.2.0");

    repository_.commit("fix: close it");
    EXPECT_EQ(workOut("1.2.0").value().bump, Bump::kPatch);

    repository_.commit("feat: add it");
    repository_.commit("fix: open it");
    EXPECT_EQ(workOut("1.2.0").value().bump, Bump::kMinor);

    repository_.commit("fix!: drop it");
    EXPECT_EQ(workOut("1.2.0").value().bump, Bump::kMajor);
}

TEST_F(PendingVersionTest, BumpOfAPrereleaseIsTheLevelAskedForToo) {
    repository_.commit("fix: close it");

    const PendingVersion pending = workOut("1.0.0-rc.1").value();

    EXPECT_EQ(pending.version, "1.0.0");
    EXPECT_EQ(pending.bump, Bump::kPatch);
}

TEST_F(PendingVersionTest, CommitsAreTheConventionalOnesNewestFirst) {
    repository_.commit("feat: before the tag");
    repository_.tag("v1.2.0");
    const std::string fix = repository_.commit("fix(io): close it");
    repository_.commit("not a conventional commit");
    const std::string docs = repository_.commit("docs: explain it");
    const std::string feat = repository_.commit("Feat!: drop it\n\nBREAKING CHANGE: use the other one\n");

    const std::vector<ConventionalCommit> commits = workOut("1.2.0").value().commits;

    ASSERT_EQ(commits.size(), 3U);
    EXPECT_EQ(commits[0].hash, feat);
    EXPECT_EQ(commits[0].type, "feat");
    EXPECT_EQ(commits[0].scope, "");
    EXPECT_EQ(commits[0].subject, "drop it");
    EXPECT_TRUE(commits[0].breaking);
    EXPECT_EQ(commits[0].breaking_note, "use the other one");
    EXPECT_EQ(commits[1].hash, docs);
    EXPECT_EQ(commits[1].type, "docs");
    EXPECT_EQ(commits[2].hash, fix);
    EXPECT_EQ(commits[2].scope, "io");
    EXPECT_FALSE(commits[2].breaking);
}

TEST_F(PendingVersionTest, ABundledProjectAloneGivesABumpWithoutCommits) {
    repository_.commit("feat: before the tag");
    repository_.tag("v1.2.0");

    const PendingVersion pending = workOut("1.2.0", {{"types", "1.2.0", "1.3.0"}}).value();

    EXPECT_EQ(pending.version, "1.3.0");
    EXPECT_EQ(pending.bump, Bump::kMinor);
    EXPECT_TRUE(pending.commits.empty());
}

}  // namespace
}  // namespace notch
