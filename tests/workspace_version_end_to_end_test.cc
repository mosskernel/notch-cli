// End-to-end tests of `notch version` with --all or Project names, and of what a
// Project file's Tag pattern and nested Projects change for plain `notch version`,
// through run, on real folders and repositories.

#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <gtest/gtest.h>

#include "notch/cli.h"
#include "test_support.h"
#include "workspace_test_support.h"

namespace notch {
namespace {

bool contains(const std::string &text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

// The arguments of the git command that ends err, after its last "git ". A part
// between double quotes is one argument.
std::vector<std::string> gitCommandAtEndOf(const std::string &err) {
    std::string command = err.substr(err.rfind(": git ") + 6);
    command.erase(command.find('\n'));

    std::vector<std::string> args(1);
    bool quoted = false;
    for (const char c : command) {
        if (c == '"') {
            quoted = !quoted;
        } else if (c == ' ' && !quoted) {
            args.emplace_back();
        } else {
            args.back() += c;
        }
    }

    return args;
}

// Tests that choose the Tag pattern of each Project.
class WorkspaceVersionEndToEndTest : public WorkspaceFolderTest {
protected:
    // Writes the Project file of name in folder and commits it, which asks for
    // no Bump.
    void addProject(const std::filesystem::path &folder, const std::string &name, const std::string &version,
                    const std::string &tag_pattern) const {
        commitProjectFile(folder, projectFileText(name, version, tag_pattern));
    }

    // Adds the Project name at Version 0.1.0 with the Tag pattern <name>@{version},
    // and tags that Version.
    void addTaggedProject(const std::filesystem::path &folder, const std::string &name) const {
        addProject(folder, name, "0.1.0", name + "@{version}");
        git(folder, {"tag", name + "@0.1.0"});
    }

    // Adds the repositories one, two and three, which hold the Projects app, core
    // and net, each with a feature to release.
    void addThreeRepositories() {
        writeWorkspace(R"("one/app", "two/core", "three/net")");
        for (const char *folder : {"one", "two", "three"}) {
            addRepository(folder);
        }
        addTaggedProject("one/app", "app");
        addTaggedProject("two/core", "core");
        addTaggedProject("three/net", "net");
        commit("feat: a", "one/app");
        commit("feat: b", "two/core");
        commit("feat: c", "three/net");
    }

    std::string messageOfHead(const std::filesystem::path &folder) const {
        return gitLine(folder, {"log", "-1", "--format=%B"});
    }

    // Checks that the tags on HEAD's commit are exactly tags, sorted, and that
    // each is annotated with its own name.
    void expectAnnotatedTagsOnHead(const std::filesystem::path &folder, const std::vector<std::string> &tags) const {
        std::string expected;
        for (const std::string &tag : tags) {
            expected += "tag " + tag + " " + tag + "\n";
        }

        EXPECT_EQ(git(folder, {"for-each-ref", "--points-at=HEAD", "--format=%(objecttype) %(refname:strip=2) %(contents:subject)", "refs/tags"}),
                  expected);
    }

    // The Changelog section of version with one feature, dated as in
    // sectionHeading.
    std::string featureSectionIn(const std::string &text, const std::string &version, const std::string &subject,
                                 const std::string &hash) const {
        return sectionHeading(text, version) + "### Features\n\n- " + subject + " (" + hash7(hash) + ")\n\n";
    }

    // Checks that a real Release and a dry run of it both fail with exit_code
    // and err, print no Version and change nothing.
    void expectReleaseRefused(int exit_code, const std::string &err) const {
        const std::string before = snapshot();

        for (const Args &args : {Args{"version", "--all", "--release"}, Args{"version", "--all", "--release", "--dry-run"}}) {
            SCOPED_TRACE(args.back());

            const Result result = notch(args);

            EXPECT_EQ(result.exit_code, exit_code);
            EXPECT_EQ(result.out, "");
            EXPECT_EQ(result.err, err);
            EXPECT_EQ(snapshot(), before);
        }
    }
};

// A Tag pattern from notch.toml, in plain notch version

TEST_F(WorkspaceVersionEndToEndTest, PlainVersionCountsFromTheTagOfThePatternInTheProjectFile) {
    addRepository("");
    addProject("", "core", "1.2.0", "core@{version}");
    commit("feat!: old", "");
    git("", {"tag", "core@1.2.0"});
    const std::string feature = commit("feat: new", "");

    const Result result = notch({"version"});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "1.2.0 -> 1.3.0\n");
    EXPECT_EQ(result.err, "");
    EXPECT_EQ(versionIn(""), "1.3.0");
    const std::string changelog = changelogIn("");
    EXPECT_TRUE(contains(changelog + "\n", featureSectionIn(changelog, "1.3.0", "new", feature))) << changelog;
    EXPECT_FALSE(contains(changelog, "old")) << changelog;
}

TEST_F(WorkspaceVersionEndToEndTest, PlainReleaseDryRunNamesTheTagOfThePatternInTheProjectFile) {
    addRepository("");
    addProject("", "core", "1.2.0", "core@{version}");
    git("", {"tag", "core@1.2.0"});
    commit("feat: new", "");
    const std::string before = snapshot();

    const Result result = notch({"version", "--release", "--dry-run"});

    EXPECT_EQ(result.exit_code, kExitOk) << result.err;
    EXPECT_TRUE(result.out.ends_with("\nwould commit chore(release): core@1.3.0\nwould tag core@1.3.0\n")) << result.out;
    EXPECT_EQ(snapshot(), before);
}

TEST_F(WorkspaceVersionEndToEndTest, PlainReleaseCreatesTheTagOfThePatternInTheProjectFile) {
    addRepository("");
    for (const std::string prefix : {"core@", "core/v", ""}) {
        SCOPED_TRACE(prefix);
        addProject("", "core", "1.2.0", prefix + "{version}");
        git("", {"tag", prefix + "1.2.0"});
        commit("feat: new", "");
        const std::string tag = prefix + "1.3.0";

        const Result result = notch({"version", "--release"});

        EXPECT_EQ(result.exit_code, kExitOk) << result.err;
        EXPECT_EQ(result.out, "1.2.0 -> 1.3.0\ncommitted " + hash7(head("")) + " chore(release): " + tag + "\ntagged " + tag + "\n");
        EXPECT_EQ(messageOfHead(""), "chore(release): " + tag);
        expectAnnotatedTagsOnHead("", {tag});
    }
}

TEST_F(WorkspaceVersionEndToEndTest, ThePrintedCommandEndsTheMissingTagWarningOfAPlainRun) {
    addRepository("");
    addProject("", "core", "1.2.0", "core@{version}");
    commit("feat!: old", "");
    git("", {"tag", "v1.2.0"});
    commit("feat: new", "");

    const Result warned = notch({"version", "--dry-run"});

    EXPECT_EQ(warned.exit_code, kExitOk);
    EXPECT_TRUE(warned.out.starts_with("1.2.0 -> 2.0.0\n")) << warned.out;
    ASSERT_EQ(warned.err,
              "notch: warning: no tag core@1.2.0, but v1.2.0 exists; counting every commit\n"
              "notch: if v1.2.0 is this project's tag, create the missing one first: git tag core@1.2.0 \"v1.2.0^{commit}\"\n");

    git("", gitCommandAtEndOf(warned.err));
    const Result result = notch({"version"});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "1.2.0 -> 1.3.0\n");
    EXPECT_EQ(result.err, "");
}

TEST_F(WorkspaceVersionEndToEndTest, WithNeitherTagThereIsNoWarning) {
    writeWorkspace(R"(".")");
    addRepository("");
    addProject("", "core", "1.2.0", "core@{version}");
    commit("feat: new", "");

    EXPECT_EQ(notch({"version", "--dry-run"}).err, "");
    EXPECT_EQ(notch({"version", "--all", "--dry-run"}).err, "");
}

// The missing tag warning in a Workspace run

TEST_F(WorkspaceVersionEndToEndTest, ThePrintedCommandEndsTheMissingTagWarningOfAWorkspaceRun) {
    writeWorkspace(R"("app", "core")");
    addRepository("");
    addTaggedProject("app", "app");
    addProject("core", "core", "1.2.0", "core@{version}");
    commit("feat!: old", "core");
    git("", {"tag", "v1.2.0"});
    commit("feat: new", "core");
    const std::string nothing_in_app = "notch: app: no releasable commits since app@0.1.0\n";

    const Result warned = notch({"version", "--all", "--dry-run"});

    EXPECT_EQ(warned.exit_code, kExitOk);
    EXPECT_TRUE(warned.out.starts_with("core: 1.2.0 -> 2.0.0\n")) << warned.out;
    ASSERT_EQ(warned.err,
              nothing_in_app +
                      "notch: core: warning: no tag core@1.2.0, but v1.2.0 exists; counting every commit\n"
                      "notch: core: if v1.2.0 is this project's tag, create the missing one first: git tag core@1.2.0 \"v1.2.0^{commit}\"\n");

    git("", gitCommandAtEndOf(warned.err));
    const Result result = notch({"version", "--all"});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "core: 1.2.0 -> 1.3.0\n");
    EXPECT_EQ(result.err, nothing_in_app);
}

// Nested Projects

TEST_F(WorkspaceVersionEndToEndTest, ACommitInANestedProjectGivesTheOuterOneNoBump) {
    writeWorkspace(R"(".", "libs/core")");
    addRepository("");
    addTaggedProject("", "app");
    addTaggedProject("libs/core", "core");
    commit("feat: only core", "libs/core");
    const std::string before = snapshot();
    const std::string nothing = "no releasable commits since app@0.1.0\n";

    const Result plain = notch({"version"});

    EXPECT_EQ(plain.exit_code, kExitNothingToRelease);
    EXPECT_EQ(plain.out, "");
    EXPECT_EQ(plain.err, "notch: " + nothing);
    EXPECT_EQ(snapshot(), before);

    // The release commit changes only core's files, so app has nothing after it either.
    const Result all = notch({"version", "--all", "--release"});

    EXPECT_EQ(all.exit_code, kExitOk);
    EXPECT_EQ(all.out, "core: 0.1.0 -> 0.2.0\ncommitted " + hash7(head("")) + " chore(release): core@0.2.0\ntagged core@0.2.0\n");
    EXPECT_EQ(all.err, "notch: app: " + nothing);
    EXPECT_EQ(notch({"version"}).exit_code, kExitNothingToRelease);
}

TEST_F(WorkspaceVersionEndToEndTest, ACommitInsideAndOutsideANestedProjectCountsForBoth) {
    writeWorkspace(R"(".", "libs/core")");
    addRepository("");
    addTaggedProject("", "app");
    addTaggedProject("libs/core", "core");
    work_.write("main.txt", "main\n");
    git("", {"add", "--", "main.txt"});
    commit("feat: both", "libs/core");

    const Result outer = notch({"version", "--dry-run"});
    const Result nested = runIn(root() / "libs/core", {"version", "--dry-run"});
    const Result all = notch({"version", "--all"});

    EXPECT_TRUE(outer.out.starts_with("0.1.0 -> 0.2.0\n")) << outer.err;
    EXPECT_TRUE(nested.out.starts_with("0.1.0 -> 0.2.0\n")) << nested.err;
    EXPECT_EQ(all.exit_code, kExitOk);
    EXPECT_EQ(all.out, "app: 0.1.0 -> 0.2.0\ncore: 0.1.0 -> 0.2.0\n");
    EXPECT_EQ(all.err, "");
}

TEST_F(WorkspaceVersionEndToEndTest, AnUntrackedProjectFileInASubfolderLeavesNothingOut) {
    writeWorkspace(R"(".")");
    addRepository("");
    addTaggedProject("", "app");
    commit("feat: a", "libs/core");
    work_.write("libs/core/notch.toml", projectFileText("core", "0.1.0", "core@{version}"));

    const Result plain = notch({"version", "--dry-run"});
    const Result all = notch({"version", "--all", "--dry-run"});

    EXPECT_TRUE(plain.out.starts_with("0.1.0 -> 0.2.0\n")) << plain.err;
    EXPECT_TRUE(all.out.starts_with("app: 0.1.0 -> 0.2.0\n")) << all.err;
}

// Workspace runs

TEST_F(WorkspaceVersionEndToEndTest, AllWritesEachMemberWithAReleasableCommitInMemberOrder) {
    // Not the order of the alphabet, nor that of the commits.
    writeWorkspace(R"("net", "core", "app")");
    addRepository("");
    for (const std::string name : {"app", "core", "net"}) {
        addTaggedProject(name, name);
    }
    const std::string in_app = commit("feat: a", "app");
    commit("docs: b", "core");
    const std::string in_net = commit("feat: c", "net");
    const std::string core_before = snapshot("core");
    const std::string log_before = git("", {"for-each-ref"}) + git("", {"ls-files", "--stage"});

    const Result result = notch({"version", "--all"});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "net: 0.1.0 -> 0.2.0\napp: 0.1.0 -> 0.2.0\n");
    EXPECT_EQ(result.err, "notch: core: no releasable commits since core@0.1.0\n");
    EXPECT_EQ(versionIn("net"), "0.2.0");
    EXPECT_EQ(versionIn("app"), "0.2.0");
    const std::string app_changelog = changelogIn("app") + "\n";
    const std::string net_changelog = changelogIn("net") + "\n";
    EXPECT_TRUE(contains(app_changelog, featureSectionIn(app_changelog, "0.2.0", "a", in_app))) << app_changelog;
    EXPECT_TRUE(contains(net_changelog, featureSectionIn(net_changelog, "0.2.0", "c", in_net))) << net_changelog;
    EXPECT_EQ(snapshot("core"), core_before);
    EXPECT_EQ(git("", {"for-each-ref"}) + git("", {"ls-files", "--stage"}), log_before);
}

TEST_F(WorkspaceVersionEndToEndTest, NamesVersionOnlyThoseProjectsInMemberOrder) {
    writeWorkspace(R"("app", "core", "net")");
    addRepository("");
    for (const std::string name : {"app", "core", "net"}) {
        addTaggedProject(name, name);
        commit("feat: " + name, name);
    }
    const std::string app_before = snapshot("app");

    const Result result = notch({"version", "net", "core"});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "core: 0.1.0 -> 0.2.0\nnet: 0.1.0 -> 0.2.0\n");
    EXPECT_EQ(result.err, "");
    EXPECT_EQ(versionIn("core"), "0.2.0");
    EXPECT_EQ(versionIn("net"), "0.2.0");
    EXPECT_EQ(snapshot("app"), app_before);
}

TEST_F(WorkspaceVersionEndToEndTest, ANameGivenTwiceVersionsThatProjectOnce) {
    writeWorkspace(R"("app", "core")");
    addRepository("");
    for (const std::string name : {"app", "core"}) {
        addTaggedProject(name, name);
        commit("feat: " + name, name);
    }

    const Result result = notch({"version", "core", "--release", "core"});

    EXPECT_EQ(result.exit_code, kExitOk) << result.err;
    EXPECT_EQ(result.out, "core: 0.1.0 -> 0.2.0\ncommitted " + hash7(head("")) + " chore(release): core@0.2.0\ntagged core@0.2.0\n");
    EXPECT_EQ(filesInHead(""), "core/CHANGELOG.md\ncore/notch.toml\n");
    EXPECT_EQ(versionIn("core"), "0.2.0");
    EXPECT_EQ(versionIn("app"), "0.1.0");
}

TEST_F(WorkspaceVersionEndToEndTest, ANewVersionOfADependencyGivesNoBump) {
    writeWorkspace(R"("app", "core")");
    addRepository("");
    work_.write("app/notch.toml", projectFileText("app", "0.1.0", "app@{version}") +
                                          "[targets.build]\ncommand = \"true\"\ndepends_on = [\"core/build\"]\n");
    work_.write("core/notch.toml", projectFileText("core", "0.1.0", "core@{version}") + "[targets.build]\ncommand = \"true\"\n");
    git("", {"add", "."});
    commit("chore: start", "");
    git("", {"tag", "app@0.1.0"});
    git("", {"tag", "core@0.1.0"});
    commit("feat: b", "core");

    const Result result = notch({"version", "--all"});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "core: 0.1.0 -> 0.2.0\n");
    EXPECT_EQ(versionIn("app"), "0.1.0");
    EXPECT_FALSE(hasChangelog("app"));
}

TEST_F(WorkspaceVersionEndToEndTest, WithNothingToReleaseEachProjectGetsALineAndNothingIsWritten) {
    writeWorkspace(R"("app", "core")");
    addRepository("");
    addTaggedProject("app", "app");
    addProject("core", "core", "0.1.0", "core@{version}");
    const std::string before = snapshot();

    for (const Args &args : {Args{"version", "--all"}, Args{"version", "--all", "--release"}}) {
        const Result result = notch(args);

        EXPECT_EQ(result.exit_code, kExitNothingToRelease);
        EXPECT_EQ(result.out, "");
        EXPECT_EQ(result.err,
                  "notch: app: no releasable commits since app@0.1.0\n"
                  "notch: core: no releasable commits since the first commit\n");
        EXPECT_EQ(snapshot(), before);
    }
}

TEST_F(WorkspaceVersionEndToEndTest, AllAndNamesWorkInAWorkspaceRootWithoutAProjectFile) {
    writeWorkspace(R"("libs/*")");
    addRepository("");
    addTaggedProject("libs/core", "core");
    commit("feat: b", "libs/core");
    ASSERT_FALSE(std::filesystem::exists(root() / "notch.toml"));

    for (const std::string_view argument : {"--all", "core"}) {
        const Result result = notch({"version", argument, "--dry-run"});

        EXPECT_EQ(result.exit_code, kExitOk) << result.err;
        EXPECT_TRUE(result.out.starts_with("core: 0.1.0 -> 0.2.0\n")) << result.out;
    }
}

TEST_F(WorkspaceVersionEndToEndTest, DryRunsPrintEachSectionAndChangeNothing) {
    writeWorkspace(R"("one/app", "two/core", "one/net")");
    addRepository("one");
    addRepository("two");
    addTaggedProject("one/app", "app");
    addTaggedProject("two/core", "core");
    addTaggedProject("one/net", "net");
    const std::string in_app = commit("feat: a", "one/app");
    const std::string in_core = commit("feat: b", "two/core");
    const std::string in_net = commit("feat: c", "one/net");
    const std::string before = snapshot();

    const Result dry_run = notch({"version", "--all", "--dry-run"});
    const Result release = notch({"version", "--all", "--dry-run", "--release"});

    const std::string versions = "app: 0.1.0 -> 0.2.0\n\n" + featureSectionIn(dry_run.out, "0.2.0", "a", in_app) +
                                 "core: 0.1.0 -> 0.2.0\n\n" + featureSectionIn(dry_run.out, "0.2.0", "b", in_core) +
                                 "net: 0.1.0 -> 0.2.0\n\n" + featureSectionIn(dry_run.out, "0.2.0", "c", in_net);
    EXPECT_EQ(dry_run.exit_code, kExitOk);
    EXPECT_EQ(dry_run.out, versions);
    EXPECT_EQ(dry_run.err, "");
    EXPECT_EQ(release.exit_code, kExitOk);
    EXPECT_TRUE(release.out.ends_with(
            "would commit chore(release): 2 projects\n"
            "would tag app@0.2.0\n"
            "would tag net@0.2.0\n"
            "would commit chore(release): core@0.2.0\n"
            "would tag core@0.2.0\n"))
            << release.out;
    EXPECT_TRUE(release.out.starts_with("app: 0.1.0 -> 0.2.0\n\n## 0.2.0 (")) << release.out;
    EXPECT_EQ(release.err, "");
    EXPECT_EQ(snapshot(), before);
}

#ifndef _WIN32
// The last file is a symlink into a folder where nothing can be created.
TEST_F(WorkspaceVersionEndToEndTest, WhenTheLastFileCannotBeWrittenEveryFileIsRestored) {
    writeWorkspace(R"("app", "core")");
    addRepository("");
    addTaggedProject("app", "app");
    const TempDir locked;
    const std::filesystem::path target = locked.write("core.toml", projectFileText("core", "0.1.0", "core@{version}"));
    work_.mkdir("core");
    std::filesystem::create_symlink(target, root() / "core/notch.toml");
    commit("feat: a", "app");
    commit("feat: b", "core");
    const std::string before = snapshot();
    std::filesystem::permissions(locked.path(), std::filesystem::perms::owner_write, std::filesystem::perm_options::remove);

    bool is_locked = false;
    try {
        writeFileAtomically(locked.path() / "probe", "");
    } catch (const std::system_error &) {
        is_locked = true;
    }
    const Result result = is_locked ? notch({"version", "--all"}) : Result{};
    std::filesystem::permissions(locked.path(), std::filesystem::perms::owner_write, std::filesystem::perm_options::add);
    if (!is_locked) GTEST_SKIP() << "this user can write in a read-only folder";

    EXPECT_EQ(result.exit_code, kExitWrite);
    EXPECT_EQ(result.out, "app: 0.1.0 -> 0.2.0\ncore: 0.1.0 -> 0.2.0\n");
    EXPECT_EQ(result.err, "notch: cannot write " + pathOf("core/notch.toml") + ": " +
                                  std::make_error_code(std::errc::permission_denied).message() + "\n");
    EXPECT_EQ(snapshot(), before);
}
#endif

// Workspace releases

TEST_F(WorkspaceVersionEndToEndTest, TwoProjectsInOneRepositoryAreReleasedInOneCommit) {
    writeWorkspace(R"("app", "core")");
    addRepository("");
    addTaggedProject("app", "app");
    addTaggedProject("core", "core");
    commit("feat: a", "app");
    const std::string last = commit("fix: b", "core");

    const Result result = notch({"version", "--all", "--release"});

    EXPECT_EQ(result.exit_code, kExitOk) << result.err;
    EXPECT_EQ(result.out, "app: 0.1.0 -> 0.2.0\ncore: 0.1.0 -> 0.1.1\ncommitted " + hash7(head("")) +
                                  " chore(release): 2 projects\ntagged app@0.2.0\ntagged core@0.1.1\n");
    EXPECT_EQ(gitLine("", {"rev-parse", "HEAD^"}), last);
    EXPECT_EQ(messageOfHead(""), "chore(release): 2 projects\n\n- app@0.2.0\n- core@0.1.1");
    EXPECT_EQ(filesInHead(""), "app/CHANGELOG.md\napp/notch.toml\ncore/CHANGELOG.md\ncore/notch.toml\n");
    expectAnnotatedTagsOnHead("", {"app@0.2.0", "core@0.1.1"});
    EXPECT_EQ(git("", {"status", "--porcelain", "--untracked-files=no"}), "");
}

TEST_F(WorkspaceVersionEndToEndTest, OneProjectToReleaseGivesTheMessageWithItsTag) {
    writeWorkspace(R"("app", "core")");
    addRepository("");
    addTaggedProject("app", "app");
    addTaggedProject("core", "core");
    commit("feat: b", "core");

    const Result result = notch({"version", "--all", "--release"});

    EXPECT_EQ(result.exit_code, kExitOk) << result.err;
    EXPECT_EQ(messageOfHead(""), "chore(release): core@0.2.0");
    expectAnnotatedTagsOnHead("", {"core@0.2.0"});
}

TEST_F(WorkspaceVersionEndToEndTest, ProjectsInTwoRepositoriesGetACommitInEachAndNothingIsLeft) {
    writeWorkspace(R"("one/app", "two/core", "one/net")");
    addRepository("one");
    addRepository("two");
    addTaggedProject("one/app", "app");
    addTaggedProject("two/core", "core");
    addTaggedProject("one/net", "net");
    commit("feat: a", "one/app");
    commit("feat: b", "two/core");
    commit("feat: c", "one/net");

    const Result result = notch({"version", "--all", "--release"});

    EXPECT_EQ(result.exit_code, kExitOk) << result.err;
    EXPECT_EQ(result.out, "app: 0.1.0 -> 0.2.0\ncore: 0.1.0 -> 0.2.0\nnet: 0.1.0 -> 0.2.0\ncommitted " + hash7(head("one")) +
                                  " chore(release): 2 projects\ntagged app@0.2.0\ntagged net@0.2.0\ncommitted " + hash7(head("two")) +
                                  " chore(release): core@0.2.0\ntagged core@0.2.0\n");
    expectAnnotatedTagsOnHead("one", {"app@0.2.0", "net@0.2.0"});
    expectAnnotatedTagsOnHead("two", {"core@0.2.0"});

    const std::string released = snapshot();
    const Result again = notch({"version", "--all", "--release"});

    EXPECT_EQ(again.exit_code, kExitNothingToRelease);
    EXPECT_EQ(again.out, "");
    EXPECT_EQ(again.err,
              "notch: app: no releasable commits since app@0.2.0\n"
              "notch: core: no releasable commits since core@0.2.0\n"
              "notch: net: no releasable commits since net@0.2.0\n");
    EXPECT_EQ(snapshot(), released);
}

TEST_F(WorkspaceVersionEndToEndTest, EveryUnreadyRepositoryIsReportedAndNothingIsWritten) {
    addThreeRepositories();
    const std::string in_two = "notch: cannot release in " + pathOf("two") + ": tracked files have uncommitted changes\n";
    const std::string in_three = "notch: cannot release in " + pathOf("three") + ": HEAD is not on a branch\n";

    work_.write("two/core/file.txt", "uncommitted\n");
    expectReleaseRefused(kExitReleaseRefused, in_two);

    git("three", {"checkout", "--quiet", "--detach"});
    expectReleaseRefused(kExitReleaseRefused, in_two + in_three);

    git("two", {"checkout", "--quiet", "--", "."});
    expectReleaseRefused(kExitReleaseRefused, in_three);
}

TEST_F(WorkspaceVersionEndToEndTest, AShallowSecondRepositoryRefusesTheWholeRelease) {
    writeWorkspace(R"("one/app", "two")");
    addRepository("one");
    addTaggedProject("one/app", "app");
    commit("feat: a", "one/app");
    git_.dir().write("notch.toml", projectFileText("core", "0.1.0", "core@{version}"));
    git_.git({"add", "--", "notch.toml"});
    git_.commit("chore: add core");
    git_.commit("feat: b");
    git_.shallowCloneTo(root() / "two");

    expectReleaseRefused(kExitReleaseRefused, "notch: cannot release in " + pathOf("two") +
                                                      ": this is a shallow clone; fetch the full history and tags first\n");
}

TEST_F(WorkspaceVersionEndToEndTest, AnExistingNewTagRefusesTheWholeRelease) {
    addThreeRepositories();
    git("two", {"tag", "core@0.2.0", "HEAD^"});

    expectReleaseRefused(kExitReleaseRefused, "notch: core: cannot release: tag core@0.2.0 already exists\n");
}

TEST_F(WorkspaceVersionEndToEndTest, RunningAgainAfterARejectedCommitReleasesTheRest) {
    addThreeRepositories();
    addRejectingHook("two");
    const std::string two_before = snapshot("two");
    const std::string three_before = snapshot("three");

    const Result failed = notch({"version", "--all", "--release"});

    EXPECT_EQ(failed.exit_code, kExitGit);
    EXPECT_EQ(failed.out, "app: 0.1.0 -> 0.2.0\ncore: 0.1.0 -> 0.2.0\nnet: 0.1.0 -> 0.2.0\ncommitted " + hash7(head("one")) +
                                  " chore(release): app@0.2.0\ntagged app@0.2.0\n");
    EXPECT_EQ(failed.err, "rejected by hook\nnotch: " + pathOf("two") +
                                  ": git commit failed: exit code 1\n"
                                  "notch: released: app@0.2.0\n"
                                  "notch: not released: core, net\n");
    expectAnnotatedTagsOnHead("one", {"app@0.2.0"});
    EXPECT_EQ(snapshot("two"), two_before);
    EXPECT_EQ(snapshot("three"), three_before);

    std::filesystem::remove(root() / "two/.git/hooks/pre-commit");
    const std::string one_after = snapshot("one");
    const Result again = notch({"version", "--all", "--release"});

    EXPECT_EQ(again.exit_code, kExitOk);
    EXPECT_EQ(again.out, "core: 0.1.0 -> 0.2.0\nnet: 0.1.0 -> 0.2.0\ncommitted " + hash7(head("two")) +
                                 " chore(release): core@0.2.0\ntagged core@0.2.0\ncommitted " + hash7(head("three")) +
                                 " chore(release): net@0.2.0\ntagged net@0.2.0\n");
    EXPECT_EQ(again.err, "notch: app: no releasable commits since app@0.2.0\n");
    EXPECT_EQ(snapshot("one"), one_after);
    expectAnnotatedTagsOnHead("two", {"core@0.2.0"});
    expectAnnotatedTagsOnHead("three", {"net@0.2.0"});
}

TEST_F(WorkspaceVersionEndToEndTest, ThePrintedCommandFinishesAReleaseWhoseSecondTagFailed) {
    writeWorkspace(R"("app", "core")");
    addRepository("");
    addTaggedProject("app", "app");
    addTaggedProject("core", "core");
    commit("feat: a", "app");
    commit("feat: b", "core");
    // git can't have both the tag core@0.2.0 and one below that name.
    git("", {"tag", "core@0.2.0/blocker"});

    const Result failed = notch({"version", "--all", "--release"});

    ASSERT_EQ(failed.exit_code, kExitGit) << failed.err;
    EXPECT_TRUE(failed.out.ends_with("committed " + hash7(head("")) + " chore(release): 2 projects\ntagged app@0.2.0\n")) << failed.out;
    ASSERT_TRUE(failed.err.ends_with("\nnotch: core@0.2.0 is committed but not tagged; finish with: git -C \"" + root().string() +
                                     "\" tag -a core@0.2.0 -m core@0.2.0 " + head("") + "\n"))
            << failed.err;
    expectAnnotatedTagsOnHead("", {"app@0.2.0"});

    git("", {"tag", "-d", "core@0.2.0/blocker"});
    git_.git(gitCommandAtEndOf(failed.err));

    expectAnnotatedTagsOnHead("", {"app@0.2.0", "core@0.2.0"});
    EXPECT_EQ(notch({"version", "--all", "--release"}).exit_code, kExitNothingToRelease);
}

// Errors

TEST_F(WorkspaceVersionEndToEndTest, ASharedTagPatternInOneRepositoryIsRefused) {
    writeWorkspace(R"("app", "core")");
    addRepository("");
    // Neither sets tag, so both have the default pattern.
    work_.write("app/notch.toml", "[project]\nname = \"app\"\nversion = \"0.1.0\"\n");
    work_.write("core/notch.toml", "[project]\nname = \"core\"\nversion = \"0.1.0\"\n");
    git("", {"add", "."});
    commit("feat: start", "app");
    const std::string before = snapshot();

    for (const std::string_view argument : {"--all", "app", "core"}) {
        const Result result = notch({"version", argument});

        EXPECT_EQ(result.exit_code, kExitProject) << argument;
        EXPECT_EQ(result.out, "") << argument;
        EXPECT_EQ(result.err, "notch: projects 'app' and 'core' share the tag pattern 'v{version}' in one repository; set tag in notch.toml\n") << argument;
        EXPECT_EQ(snapshot(), before) << argument;
    }
}

TEST_F(WorkspaceVersionEndToEndTest, OneTagPatternInSeparateRepositoriesIsFine) {
    writeWorkspace(R"("one", "two")");
    for (const std::string name : {"one", "two"}) {
        addRepository(name);
        work_.write(name + "/notch.toml", "[project]\nname = \"" + name + "\"\nversion = \"0.1.0\"\n");
        git(name, {"add", "."});
        commit("feat: start", name);
    }

    const Result result = notch({"version", "--all", "--release"});

    EXPECT_EQ(result.exit_code, kExitOk) << result.err;
    expectAnnotatedTagsOnHead("one", {"v0.2.0"});
    expectAnnotatedTagsOnHead("two", {"v0.2.0"});
}

TEST_F(WorkspaceVersionEndToEndTest, AChosenProjectOutsideAnyRepositoryStopsTheRun) {
    writeWorkspace(R"("one/app", "loose")");
    addRepository("one");
    addTaggedProject("one/app", "app");
    commit("feat: a", "one/app");
    work_.write("loose/notch.toml", projectFileText("loose", "0.1.0", "loose@{version}"));
    const std::string before = snapshot();

    const Result all = notch({"version", "--all"});

    EXPECT_EQ(all.exit_code, kExitGit);
    EXPECT_EQ(all.out, "");
    EXPECT_EQ(all.err, "notch: loose: " + pathOf("loose") + " is not in a git repository\n");
    EXPECT_EQ(snapshot(), before);
}

}  // namespace
}  // namespace notch
