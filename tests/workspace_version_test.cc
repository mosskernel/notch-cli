// Tests of runWorkspaceVersion with a fixed date, against real repositories and
// files. Only the file writer is sometimes a fake, for writes that fail.

#include <algorithm>
#include <filesystem>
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
#include "notch/project.h"
#include "notch/version_command.h"
#include "notch/workspace.h"
#include "test_support.h"

namespace notch {
namespace {

constexpr std::string_view kDate = "2026-12-24";
constexpr VersionOptions kWrite{};
constexpr VersionOptions kDryRun{.dry_run = true};
constexpr VersionOptions kRelease{.release = true};
constexpr VersionOptions kReleaseDryRun{.dry_run = true, .release = true};

// A pre-commit hook that rejects every commit.
constexpr std::string_view kRejectingHook = "echo 'rejected by hook' >&2\nexit 1\n";

struct Result {
    int exit_code;
    std::string out;
    std::string err;
};

std::string hash7(const std::string &hash) {
    return hash.substr(0, 7);
}

bool contains(const std::string &text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

std::string projectFileText(std::string_view name, std::string_view version) {
    return "[project]\nname = \"" + std::string(name) + "\"\nversion = \"" + std::string(version) + "\"\n";
}

// The Changelog section of version with one feature.
std::string featureSection(const std::string &version, const std::string &subject, const std::string &hash) {
    return "## " + version + " (" + std::string(kDate) + ")\n\n### Features\n\n- " + subject + " (" + hash7(hash) + ")\n\n";
}

// What git prints for args in repository, without the final newlines.
std::string gitLine(const TestRepository &repository, const std::vector<std::string> &args) {
    std::string line = repository.git(args);
    while (line.ends_with('\n')) {
        line.pop_back();
    }

    return line;
}

std::string head(const TestRepository &repository) {
    return gitLine(repository, {"rev-parse", "HEAD"});
}

// The files that HEAD's commit changes, one per line.
std::string filesInHead(const TestRepository &repository) {
    return repository.git({"diff-tree", "--no-commit-id", "--name-only", "--no-renames", "-r", "HEAD"});
}

// The names of the tags on HEAD's commit, one per line.
std::string tagsOnHead(const TestRepository &repository) {
    return repository.git({"tag", "--points-at", "HEAD"});
}

void expectAnnotatedTagOnHead(const TestRepository &repository, const std::string &tag) {
    ASSERT_EQ(gitLine(repository, {"tag", "--list", tag}), tag);
    EXPECT_EQ(gitLine(repository, {"cat-file", "-t", "refs/tags/" + tag}), "tag");
    EXPECT_EQ(gitLine(repository, {"rev-list", "-n", "1", "refs/tags/" + tag}), head(repository));
    EXPECT_EQ(gitLine(repository, {"for-each-ref", "--format=%(contents)", "refs/tags/" + tag}), tag);
}

// The writer that fails for file and really writes others.
FileWriter failingFor(const std::filesystem::path &file) {
    return [file](const std::filesystem::path &written, std::string_view content) {
        if (written == file) throw std::system_error(std::make_error_code(std::errc::no_space_on_device));

        writeFileAtomically(written, content);
    };
}

std::string cannotWrite(const std::filesystem::path &file) {
    return "notch: cannot write " + file.string() + ": " + std::make_error_code(std::errc::no_space_on_device).message() + "\n";
}

// A Workspace that starts without Members, and one repository to put them in.
// Tests add more repositories as local variables.
class WorkspaceVersionTest : public testing::Test {
protected:
    // Adds a Member at Version 0.1.0 whose root is folder in dir, and writes its
    // Project file. Commits nothing.
    void addMember(const TempDir &dir, const std::string &folder, const std::string &name, const std::string &tag_pattern) {
        Project project;
        project.file = dir.write(std::filesystem::path(folder) / "notch.toml", projectFileText(name, "0.1.0"));
        project.root = project.file.parent_path();
        project.name = name;
        project.version = "0.1.0";
        project.tag_pattern = tag_pattern;
        project.sets_tag_pattern = true;
        workspace_.projects.push_back(project);
    }

    // Adds the Member name with the Tag pattern <name>@{version} in the folder
    // <name> of repository, commits it, and tags its Version 0.1.0.
    void addTaggedMember(const TestRepository &repository, const std::string &name) {
        addMember(repository.dir(), name, name, name + "@{version}");
        commitMember(repository, name);
        repository.tag(name + "@0.1.0");
    }

    // Commits every file of the Member in the folder name, which asks for no Bump.
    static void commitMember(const TestRepository &repository, const std::string &name) {
        repository.git({"add", "--", name});
        repository.commit("chore: add " + name, name + "/file.txt");
    }

    // Versions the Members called names, or every Member when names is empty.
    Result run(const VersionOptions &options, const std::vector<std::string> &names = {},
               const FileWriter &write_file = writeFileAtomically) const {
        std::vector<const Project *> chosen;
        for (const Project &project : workspace_.projects) {
            if (names.empty() || std::ranges::find(names, project.name) != names.end()) {
                chosen.push_back(&project);
            }
        }

        std::ostringstream out;
        std::ostringstream err;
        const int exit_code = runWorkspaceVersion(workspace_, chosen, options, kDate, write_file, out, err);

        return {exit_code, out.str(), err.str()};
    }

    // Takes over the Versions that are now in the Project files, as loading the
    // Workspace again does.
    void reload() {
        for (Project &project : workspace_.projects) {
            project.version = loadProject(project.file).version;
        }
    }

    const Project &member(std::string_view name) const { return *projectNamed(workspace_.projects, name); }

    std::filesystem::path changelogPath(std::string_view name) const { return member(name).root / "CHANGELOG.md"; }

    std::string versionInFile(std::string_view name) const { return loadProject(member(name).file).version; }

    // The content of every Member's Project file and Changelog, and the state of
    // repositories: everything a run can change.
    std::string snapshot(const std::vector<const TestRepository *> &repositories) const {
        std::string text;
        for (const Project &project : workspace_.projects) {
            text += readFile(project.file);
            const std::filesystem::path changelog = project.root / "CHANGELOG.md";
            text += std::filesystem::exists(changelog) ? readFile(changelog) : "no Changelog\n";
        }
        for (const TestRepository *repository : repositories) {
            text += repository->state();
        }

        return text;
    }

    static std::string top(const TestRepository &repository) { return repository.dir().path().string(); }

    TestRepository repository_;
    Workspace workspace_;
};

// Before the steps

TEST_F(WorkspaceVersionTest, AWorkspaceWithoutProjectsHasNothingToRelease) {
    const Result result = run(kWrite);

    EXPECT_EQ(result.exit_code, kExitNothingToRelease);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, "notch: the workspace has no projects\n");
}

TEST_F(WorkspaceVersionTest, AMissingGitIsReportedOnceAndBeforeSharedTagPatterns) {
    addMember(repository_.dir(), "app", "app", "v{version}");
    addMember(repository_.dir(), "core", "core", "v{version}");
    const TempDir empty;
    const ScopedEnvironmentVariable path("PATH", empty.path().string());

    const Result result = run(kWrite);

    EXPECT_EQ(result.exit_code, kExitGit);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, "notch: git not found on PATH\n");
}

// Tag patterns

TEST_F(WorkspaceVersionTest, ASharedTagPatternInOneRepositoryIsRefused) {
    addMember(repository_.dir(), "app", "app", "v{version}");
    addMember(repository_.dir(), "core", "core", "v{version}");
    repository_.commit("feat: a", "app/file.txt");
    const std::string before = snapshot({&repository_});

    const Result result = run(kWrite);

    EXPECT_EQ(result.exit_code, kExitProject);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err,
              "notch: projects 'app' and 'core' share the tag pattern 'v{version}' in one repository; set tag in notch.toml\n");
    EXPECT_EQ(snapshot({&repository_}), before);
}

TEST_F(WorkspaceVersionTest, ATagPatternSharedWithAnUnchosenMemberIsRefused) {
    addMember(repository_.dir(), "app", "app", "v{version}");
    addMember(repository_.dir(), "core", "core", "v{version}");
    repository_.commit("feat: a", "core/file.txt");

    const Result result = run(kWrite, {"core"});

    EXPECT_EQ(result.exit_code, kExitProject);
    EXPECT_EQ(result.err,
              "notch: projects 'app' and 'core' share the tag pattern 'v{version}' in one repository; set tag in notch.toml\n");
}

TEST_F(WorkspaceVersionTest, EachLaterMemberIsReportedWithTheFirstOneThatHasItsTagPattern) {
    addMember(repository_.dir(), "app", "app", "v{version}");
    addMember(repository_.dir(), "core", "core", "v{version}");
    addMember(repository_.dir(), "net", "net", "net@{version}");
    addMember(repository_.dir(), "ui", "ui", "v{version}");
    repository_.commit("feat: a", "app/file.txt");

    const Result result = run(kWrite);

    EXPECT_EQ(result.exit_code, kExitProject);
    EXPECT_EQ(result.err,
              "notch: projects 'app' and 'core' share the tag pattern 'v{version}' in one repository; set tag in notch.toml\n"
              "notch: projects 'app' and 'ui' share the tag pattern 'v{version}' in one repository; set tag in notch.toml\n");
}

TEST_F(WorkspaceVersionTest, ATagPatternSharedInTheRepositoryOfNoChosenProjectIsFine) {
    addTaggedMember(repository_, "app");
    repository_.commit("feat: a", "app/file.txt");
    const TestRepository second;
    addMember(second.dir(), "core", "core", "v{version}");
    addMember(second.dir(), "net", "net", "v{version}");

    const Result result = run(kWrite, {"app"});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "app: 0.1.0 -> 0.2.0\n");
    EXPECT_EQ(result.err, "");
}

TEST_F(WorkspaceVersionTest, OneTagPatternInSeparateRepositoriesIsFine) {
    addMember(repository_.dir(), "", "app", "v{version}");
    repository_.commit("feat: a");
    const TestRepository second;
    addMember(second.dir(), "", "core", "v{version}");
    second.commit("feat: b");

    const Result result = run(kWrite);

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "app: 0.1.0 -> 0.2.0\ncore: 0.1.0 -> 0.2.0\n");
    EXPECT_EQ(result.err, "");
}

// git

TEST_F(WorkspaceVersionTest, AChosenProjectOutsideAnyRepositoryStopsTheRun) {
    addTaggedMember(repository_, "app");
    repository_.commit("feat: a", "app/file.txt");
    const TempDir outside;
    addMember(outside, "core", "core", "v{version}");
    const std::string before = snapshot({&repository_});

    const Result result = run(kWrite);

    EXPECT_EQ(result.exit_code, kExitGit);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, "notch: core: " + member("core").root.string() + " is not in a git repository\n");
    EXPECT_EQ(snapshot({&repository_}), before);
}

TEST_F(WorkspaceVersionTest, AnUnchosenMemberOutsideAnyRepositoryIsPassedOver) {
    addTaggedMember(repository_, "app");
    repository_.commit("feat: a", "app/file.txt");
    const TempDir outside;
    addMember(outside, "core", "core", "app@{version}");

    const Result result = run(kWrite, {"app"});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "app: 0.1.0 -> 0.2.0\n");
    EXPECT_EQ(result.err, "");
}

TEST_F(WorkspaceVersionTest, EveryProjectWithoutCommitsOrARepositoryIsReported) {
    addMember(repository_.dir(), "app", "app", "app@{version}");
    addMember(repository_.dir(), "core", "core", "core@{version}");
    const TempDir outside;
    addMember(outside, "net", "net", "v{version}");

    const Result result = run(kWrite);

    EXPECT_EQ(result.exit_code, kExitGit);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err,
              "notch: app: the repository has no commits\n"
              "notch: core: the repository has no commits\n"
              "notch: net: " +
                      member("net").root.string() + " is not in a git repository\n");
}

// Release checks

TEST_F(WorkspaceVersionTest, ADirtySecondRepositoryRefusesTheWholeRelease) {
    addTaggedMember(repository_, "app");
    repository_.commit("feat: a", "app/file.txt");
    const TestRepository second;
    addTaggedMember(second, "core");
    second.commit("feat: b", "core/file.txt");
    second.dir().write("core/file.txt", "changed\n");

    for (const VersionOptions &options : {kRelease, kReleaseDryRun}) {
        const std::string before = snapshot({&repository_, &second});

        const Result result = run(options);

        EXPECT_EQ(result.exit_code, kExitReleaseRefused);
        EXPECT_EQ(result.out, "");
        EXPECT_EQ(result.err, "notch: cannot release in " + top(second) + ": tracked files have uncommitted changes\n");
        EXPECT_EQ(snapshot({&repository_, &second}), before);
    }
}

TEST_F(WorkspaceVersionTest, AShallowSecondRepositoryRefusesTheWholeRelease) {
    addTaggedMember(repository_, "app");
    repository_.commit("feat: a", "app/file.txt");
    const TestRepository origin;
    origin.commit("feat: b");
    origin.commit("feat: c");
    const TempDir parent;
    const std::filesystem::path clone = parent.path() / "clone";
    origin.shallowCloneTo(clone);
    addMember(parent, "clone", "core", "v{version}");
    const std::string before = snapshot({&repository_});

    const Result result = run(kRelease);

    EXPECT_EQ(result.exit_code, kExitReleaseRefused);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, "notch: cannot release in " + clone.string() +
                                  ": this is a shallow clone; fetch the full history and tags first\n");
    EXPECT_EQ(snapshot({&repository_}), before);
}

TEST_F(WorkspaceVersionTest, EveryUnreadyRepositoryIsReportedOnce) {
    addTaggedMember(repository_, "app");
    addTaggedMember(repository_, "cli");
    repository_.git({"switch", "--quiet", "--detach"});
    const TestRepository second;
    addTaggedMember(second, "core");
    second.dir().write("core/file.txt", "changed\n");

    const Result result = run(kRelease);

    EXPECT_EQ(result.exit_code, kExitReleaseRefused);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, "notch: cannot release in " + top(repository_) + ": HEAD is not on a branch\n" +
                                  "notch: cannot release in " + top(second) + ": tracked files have uncommitted changes\n");
}

TEST_F(WorkspaceVersionTest, TheFirstOfARefusalAndAGitFailureGivesTheExitCode) {
    addTaggedMember(repository_, "app");
    repository_.dir().write("app/file.txt", "changed\n");
    const TestRepository broken;
    addTaggedMember(broken, "core");
    broken.dir().write(".git/index", "not an index");
    const std::string refusal = "notch: cannot release in " + top(repository_) + ": tracked files have uncommitted changes\n";
    const std::string failure = "notch: " + top(broken) + ": git status failed: ";

    const Result refused_first = run(kRelease);
    std::swap(workspace_.projects[0], workspace_.projects[1]);
    const Result failed_first = run(kRelease);

    EXPECT_EQ(refused_first.exit_code, kExitReleaseRefused);
    EXPECT_TRUE(refused_first.err.starts_with(refusal + failure)) << refused_first.err;
    EXPECT_EQ(failed_first.exit_code, kExitGit);
    EXPECT_TRUE(failed_first.err.starts_with(failure)) << failed_first.err;
    EXPECT_TRUE(failed_first.err.ends_with("\n" + refusal)) << failed_first.err;
}

TEST_F(WorkspaceVersionTest, AnUnreadyRepositoryOfNoChosenProjectDoesNotRefuseTheRelease) {
    addTaggedMember(repository_, "app");
    repository_.commit("feat: a", "app/file.txt");
    const TestRepository second;
    addTaggedMember(second, "core");
    second.dir().write("core/file.txt", "changed\n");

    const Result result = run(kRelease, {"app"});

    EXPECT_EQ(result.exit_code, kExitOk) << result.err;
    expectAnnotatedTagOnHead(repository_, "app@0.2.0");
}

TEST_F(WorkspaceVersionTest, WithoutReleaseAnUnreadyRepositoryIsFine) {
    addTaggedMember(repository_, "app");
    repository_.commit("feat: a", "app/file.txt");
    repository_.dir().write("app/file.txt", "changed\n");
    repository_.git({"switch", "--quiet", "--detach"});

    const Result result = run(kWrite);

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "app: 0.1.0 -> 0.2.0\n");
    EXPECT_EQ(result.err, "");
}

// Bumps

TEST_F(WorkspaceVersionTest, WritesEachMemberThatHasAReleasableCommit) {
    addTaggedMember(repository_, "net");
    addTaggedMember(repository_, "app");
    addTaggedMember(repository_, "core");
    const std::string feature = repository_.commit("feat: a", "core/file.txt");
    repository_.commit("fix: b", "net/file.txt");
    repository_.commit("docs: c", "app/file.txt");
    const std::string before = repository_.state();

    const Result result = run(kWrite);

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "net: 0.1.0 -> 0.1.1\ncore: 0.1.0 -> 0.2.0\n");
    EXPECT_EQ(result.err, "notch: app: no releasable commits since app@0.1.0\n");
    EXPECT_EQ(readFile(member("net").file), projectFileText("net", "0.1.1"));
    EXPECT_EQ(readFile(member("core").file), projectFileText("core", "0.2.0"));
    EXPECT_EQ(readFile(changelogPath("core")), "# Changelog\n\n" + featureSection("0.2.0", "a", feature));
    EXPECT_EQ(readFile(member("app").file), projectFileText("app", "0.1.0"));
    EXPECT_FALSE(std::filesystem::exists(changelogPath("app")));
    EXPECT_EQ(repository_.state(), before);
}

TEST_F(WorkspaceVersionTest, HandlesOnlyTheChosenProjects) {
    addTaggedMember(repository_, "app");
    addTaggedMember(repository_, "core");
    addTaggedMember(repository_, "net");
    repository_.commit("feat: a", "app/file.txt");
    repository_.commit("feat: b", "core/file.txt");
    repository_.commit("feat: c", "net/file.txt");

    const Result result = run(kWrite, {"core", "net"});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "core: 0.1.0 -> 0.2.0\nnet: 0.1.0 -> 0.2.0\n");
    EXPECT_EQ(result.err, "");
    EXPECT_EQ(versionInFile("app"), "0.1.0");
    EXPECT_FALSE(std::filesystem::exists(changelogPath("app")));
}

TEST_F(WorkspaceVersionTest, ANewVersionOfADependencyGivesNoBump) {
    addTaggedMember(repository_, "core");
    addTaggedMember(repository_, "app");
    Target build;
    build.name = "build";
    build.steps = {"true"};
    workspace_.projects[0].targets["build"] = build;
    build.depends_on = {Dependency{.project = "core", .target = "build"}};
    workspace_.projects[1].targets["build"] = build;
    repository_.commit("feat: a", "core/file.txt");

    const Result result = run(kWrite);

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "core: 0.1.0 -> 0.2.0\n");
    EXPECT_EQ(versionInFile("app"), "0.1.0");
}

TEST_F(WorkspaceVersionTest, WithNothingToReleaseEachProjectGetsALineAndNothingIsWritten) {
    addTaggedMember(repository_, "app");
    addMember(repository_.dir(), "core", "core", "core@{version}");
    commitMember(repository_, "core");
    const std::string before = snapshot({&repository_});

    for (const VersionOptions &options : {kWrite, kDryRun, kRelease, kReleaseDryRun}) {
        const Result result = run(options);

        EXPECT_EQ(result.exit_code, kExitNothingToRelease);
        EXPECT_EQ(result.out, "");
        EXPECT_EQ(result.err,
                  "notch: app: no releasable commits since app@0.1.0\n"
                  "notch: core: no releasable commits since the first commit\n");
        EXPECT_EQ(snapshot({&repository_}), before);
    }
}

TEST_F(WorkspaceVersionTest, AGitFailureWhileReadingCommitsNamesTheProjectAndTheOthersAreStillChecked) {
    const std::string lost = repository_.commit("feat: a", "app/file.txt");
    addMember(repository_.dir(), "app", "app", "v{version}");
    commitMember(repository_, "app");
    std::filesystem::remove(repository_.dir().path() / ".git/objects" / lost.substr(0, 2) / lost.substr(2));
    const TestRepository second;
    addTaggedMember(second, "core");
    const TestRepository third;
    addTaggedMember(third, "net");
    third.commit("feat: c", "net/file.txt");

    const Result result = run(kWrite);

    EXPECT_EQ(result.exit_code, kExitGit);
    EXPECT_EQ(result.out, "");
    EXPECT_TRUE(result.err.starts_with("notch: app: git log failed: ")) << result.err;
    EXPECT_TRUE(result.err.ends_with("\nnotch: core: no releasable commits since core@0.1.0\n")) << result.err;
    EXPECT_EQ(versionInFile("net"), "0.1.0");
}

// New tags

TEST_F(WorkspaceVersionTest, EveryNewTagThatExistsIsReportedAndNothingIsWritten) {
    addTaggedMember(repository_, "app");
    addTaggedMember(repository_, "core");
    repository_.tag("app@0.2.0");
    repository_.tag("core@0.2.0");
    repository_.commit("feat: a", "app/file.txt");
    repository_.commit("feat: b", "core/file.txt");
    const TestRepository second;
    addTaggedMember(second, "net");
    second.commit("feat: c", "net/file.txt");
    const std::string before = snapshot({&repository_, &second});

    for (const VersionOptions &options : {kRelease, kReleaseDryRun}) {
        const Result result = run(options);

        EXPECT_EQ(result.exit_code, kExitReleaseRefused);
        EXPECT_EQ(result.out, "");
        EXPECT_EQ(result.err,
                  "notch: app: cannot release: tag app@0.2.0 already exists\n"
                  "notch: core: cannot release: tag core@0.2.0 already exists\n");
        EXPECT_EQ(snapshot({&repository_, &second}), before);
    }
}

// Dry runs

TEST_F(WorkspaceVersionTest, DryRunPrintsEachSectionAndTheSkippedCommitsAndChangesNothing) {
    addTaggedMember(repository_, "app");
    addTaggedMember(repository_, "core");
    const std::string first = repository_.commit("feat: a", "app/file.txt");
    const std::string skipped = repository_.commit("Update core", "core/file.txt");
    const std::string second = repository_.commit("feat: b", "core/file.txt");
    const std::string before = snapshot({&repository_});

    const Result result = run(kDryRun);

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "app: 0.1.0 -> 0.2.0\n\n" + featureSection("0.2.0", "a", first) +
                                  "core: 0.1.0 -> 0.2.0\n\n" + featureSection("0.2.0", "b", second));
    EXPECT_EQ(result.err, "notch: core: skipping " + hash7(skipped) + ": not a Conventional Commit: Update core\n");
    EXPECT_EQ(snapshot({&repository_}), before);
}

TEST_F(WorkspaceVersionTest, ReleaseDryRunEndsWithTheCommitAndTagsOfEachRepository) {
    // app comes first and has nothing to release, but still puts its repository first.
    addTaggedMember(repository_, "app");
    const TestRepository second;
    addTaggedMember(second, "core");
    addTaggedMember(repository_, "net");
    addTaggedMember(repository_, "ui");
    const std::string a = second.commit("feat: a", "core/file.txt");
    const std::string b = repository_.commit("feat: b", "net/file.txt");
    const std::string c = repository_.commit("feat: c", "ui/file.txt");
    const std::string before = snapshot({&repository_, &second});

    const Result result = run(kReleaseDryRun);

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "core: 0.1.0 -> 0.2.0\n\n" + featureSection("0.2.0", "a", a) +
                                  "net: 0.1.0 -> 0.2.0\n\n" + featureSection("0.2.0", "b", b) +
                                  "ui: 0.1.0 -> 0.2.0\n\n" + featureSection("0.2.0", "c", c) +
                                  "would commit chore(release): 2 projects\n"
                                  "would tag net@0.2.0\n"
                                  "would tag ui@0.2.0\n"
                                  "would commit chore(release): core@0.2.0\n"
                                  "would tag core@0.2.0\n");
    EXPECT_EQ(result.err, "notch: app: no releasable commits since app@0.1.0\n");
    EXPECT_EQ(snapshot({&repository_, &second}), before);
}

// Writing

TEST_F(WorkspaceVersionTest, AFailedLastWriteRestoresEveryFileOfTheRun) {
    addTaggedMember(repository_, "app");
    repository_.dir().write("app/CHANGELOG.md", "# Mine\n");
    repository_.commit("feat: a", "app/file.txt");
    const TestRepository second;
    addTaggedMember(second, "core");
    second.commit("feat: b", "core/file.txt");
    const std::string before = snapshot({&repository_, &second});

    const Result result = run(kWrite, {}, failingFor(member("core").file));

    EXPECT_EQ(result.exit_code, kExitWrite);
    EXPECT_EQ(result.out, "app: 0.1.0 -> 0.2.0\ncore: 0.1.0 -> 0.2.0\n");
    EXPECT_EQ(result.err, cannotWrite(member("core").file));
    EXPECT_EQ(snapshot({&repository_, &second}), before);
}

TEST_F(WorkspaceVersionTest, AProjectFileThatLostItsVersionStopsTheRunBeforeTheFirstWrite) {
    addTaggedMember(repository_, "app");
    repository_.commit("feat: a", "app/file.txt");
    addTaggedMember(repository_, "core");
    repository_.commit("feat: b", "core/file.txt");
    repository_.dir().write("core/notch.toml", "[project]\nname = \"core\"\n");
    const std::string before = snapshot({&repository_});

    const Result result = run(kWrite);

    EXPECT_EQ(result.exit_code, kExitProject);
    EXPECT_EQ(result.err, "notch: core: cannot set the version: the Project file has no project.version string\n");
    EXPECT_EQ(snapshot({&repository_}), before);
}

TEST_F(WorkspaceVersionTest, AFileThatCannotBeReadStopsTheReleaseBeforeTheFirstWrite) {
    addTaggedMember(repository_, "app");
    repository_.commit("feat: a", "app/file.txt");
    const TestRepository second;
    addTaggedMember(second, "core");
    second.commit("feat: b", "core/file.txt");
    second.dir().mkdir("core/CHANGELOG.md");
    const std::string before = repository_.state() + second.state();

    const Result result = run(kRelease);

    EXPECT_EQ(result.exit_code, kExitWrite);
    EXPECT_TRUE(result.err.starts_with("notch: cannot write " + changelogPath("core").string() + ": ")) << result.err;
    EXPECT_TRUE(result.err.ends_with("\nnotch: not released: app, core\n")) << result.err;
    EXPECT_FALSE(contains(result.err, "notch: released:")) << result.err;
    EXPECT_EQ(versionInFile("app"), "0.1.0");
    EXPECT_FALSE(std::filesystem::exists(changelogPath("app")));
    EXPECT_EQ(repository_.state() + second.state(), before);
}

TEST_F(WorkspaceVersionTest, AReleaseWithAProjectFileThatLostItsVersionListsWhatIsNotReleased) {
    addTaggedMember(repository_, "app");
    repository_.commit("feat: a", "app/file.txt");
    const TestRepository second;
    addTaggedMember(second, "core");
    second.dir().write("core/notch.toml", "[project]\nname = \"core\"\n");
    second.git({"add", "--", "core/notch.toml"});
    second.commit("feat: b", "core/file.txt");
    const std::string before = snapshot({&repository_, &second});

    const Result result = run(kRelease);

    EXPECT_EQ(result.exit_code, kExitProject);
    EXPECT_EQ(result.err,
              "notch: core: cannot set the version: the Project file has no project.version string\n"
              "notch: not released: app, core\n");
    EXPECT_EQ(snapshot({&repository_, &second}), before);
}

// Releases

TEST_F(WorkspaceVersionTest, TwoProjectsInOneRepositoryAreReleasedInOneCommit) {
    addTaggedMember(repository_, "app");
    addTaggedMember(repository_, "core");
    repository_.commit("fix: a", "app/file.txt");
    const std::string last = repository_.commit("feat: b", "core/file.txt");

    const Result result = run(kRelease);

    ASSERT_EQ(result.exit_code, kExitOk) << result.err;
    EXPECT_EQ(result.out, "app: 0.1.0 -> 0.1.1\ncore: 0.1.0 -> 0.2.0\ncommitted " + hash7(head(repository_)) +
                                  " chore(release): 2 projects\ntagged app@0.1.1\ntagged core@0.2.0\n");
    EXPECT_EQ(result.err, "");
    EXPECT_EQ(gitLine(repository_, {"rev-parse", "HEAD^"}), last);
    EXPECT_EQ(gitLine(repository_, {"log", "-1", "--format=%B"}),
              "chore(release): 2 projects\n\n- app@0.1.1\n- core@0.2.0");
    EXPECT_EQ(filesInHead(repository_), "app/CHANGELOG.md\napp/notch.toml\ncore/CHANGELOG.md\ncore/notch.toml\n");
    EXPECT_EQ(repository_.git({"show", "HEAD:core/notch.toml"}), projectFileText("core", "0.2.0"));
    expectAnnotatedTagOnHead(repository_, "app@0.1.1");
    expectAnnotatedTagOnHead(repository_, "core@0.2.0");
}

TEST_F(WorkspaceVersionTest, OneProjectToReleaseGivesTheMessageWithItsTag) {
    addTaggedMember(repository_, "app");
    addTaggedMember(repository_, "core");
    repository_.commit("feat: a", "core/file.txt");

    const Result result = run(kRelease);

    ASSERT_EQ(result.exit_code, kExitOk) << result.err;
    EXPECT_EQ(gitLine(repository_, {"log", "-1", "--format=%B"}), "chore(release): core@0.2.0");
    EXPECT_EQ(filesInHead(repository_), "core/CHANGELOG.md\ncore/notch.toml\n");
    EXPECT_EQ(tagsOnHead(repository_), "core@0.2.0\n");
}

TEST_F(WorkspaceVersionTest, InterleavedMembersOfTwoRepositoriesGetOneCommitInEach) {
    addTaggedMember(repository_, "app");
    const TestRepository second;
    addTaggedMember(second, "core");
    addTaggedMember(repository_, "net");
    addTaggedMember(second, "ui");
    repository_.commit("feat: a", "app/file.txt");
    repository_.commit("feat: b", "net/file.txt");
    second.commit("feat: c", "core/file.txt");
    second.commit("feat: d", "ui/file.txt");

    const Result result = run(kRelease);

    ASSERT_EQ(result.exit_code, kExitOk) << result.err;
    EXPECT_EQ(result.out,
              "app: 0.1.0 -> 0.2.0\ncore: 0.1.0 -> 0.2.0\nnet: 0.1.0 -> 0.2.0\nui: 0.1.0 -> 0.2.0\n"
              "committed " +
                      hash7(head(repository_)) +
                      " chore(release): 2 projects\ntagged app@0.2.0\ntagged net@0.2.0\n"
                      "committed " +
                      hash7(head(second)) + " chore(release): 2 projects\ntagged core@0.2.0\ntagged ui@0.2.0\n");
    EXPECT_EQ(result.err, "");
    EXPECT_EQ(filesInHead(repository_), "app/CHANGELOG.md\napp/notch.toml\nnet/CHANGELOG.md\nnet/notch.toml\n");
    EXPECT_EQ(filesInHead(second), "core/CHANGELOG.md\ncore/notch.toml\nui/CHANGELOG.md\nui/notch.toml\n");
    EXPECT_EQ(tagsOnHead(repository_), "app@0.2.0\nnet@0.2.0\n");
    EXPECT_EQ(tagsOnHead(second), "core@0.2.0\nui@0.2.0\n");
}

TEST_F(WorkspaceVersionTest, ARepositoryWithNothingToReleaseIsLeftAlone) {
    addTaggedMember(repository_, "app");
    const TestRepository second;
    addTaggedMember(second, "core");
    const TestRepository third;
    addTaggedMember(third, "net");
    repository_.commit("feat: a", "app/file.txt");
    third.commit("feat: c", "net/file.txt");
    const std::string before = second.state();

    const Result result = run(kRelease);

    ASSERT_EQ(result.exit_code, kExitOk) << result.err;
    EXPECT_EQ(result.err, "notch: core: no releasable commits since core@0.1.0\n");
    EXPECT_EQ(tagsOnHead(repository_), "app@0.2.0\n");
    EXPECT_EQ(second.state(), before);
    EXPECT_EQ(tagsOnHead(third), "net@0.2.0\n");
}

TEST_F(WorkspaceVersionTest, ReleasingAgainRightAwayHasNothingToRelease) {
    addTaggedMember(repository_, "app");
    addTaggedMember(repository_, "core");
    repository_.commit("feat: a", "app/file.txt");
    repository_.commit("feat: b", "core/file.txt");
    ASSERT_EQ(run(kRelease).exit_code, kExitOk);
    reload();

    const Result result = run(kRelease);

    EXPECT_EQ(result.exit_code, kExitNothingToRelease);
    EXPECT_EQ(result.err,
              "notch: app: no releasable commits since app@0.2.0\n"
              "notch: core: no releasable commits since core@0.2.0\n");
}

// Failed releases

TEST_F(WorkspaceVersionTest, ARejectedCommitKeepsEarlierReleasesAndLeavesLaterRepositoriesAlone) {
    addTaggedMember(repository_, "app");
    repository_.commit("feat: a", "app/file.txt");
    const TestRepository second;
    addTaggedMember(second, "core");
    second.commit("feat: b", "core/file.txt");
    second.addHook("pre-commit", kRejectingHook);
    const TestRepository third;
    addTaggedMember(third, "net");
    third.commit("feat: c", "net/file.txt");
    const std::string second_before = second.state();
    const std::string third_before = third.state();

    const Result failed = run(kRelease);

    EXPECT_EQ(failed.exit_code, kExitGit);
    EXPECT_EQ(failed.out, "app: 0.1.0 -> 0.2.0\ncore: 0.1.0 -> 0.2.0\nnet: 0.1.0 -> 0.2.0\ncommitted " +
                                  hash7(head(repository_)) + " chore(release): app@0.2.0\ntagged app@0.2.0\n");
    EXPECT_EQ(failed.err, "rejected by hook\nnotch: " + top(second) +
                                  ": git commit failed: exit code 1\n"
                                  "notch: released: app@0.2.0\n"
                                  "notch: not released: core, net\n");
    expectAnnotatedTagOnHead(repository_, "app@0.2.0");
    EXPECT_EQ(second.state(), second_before);
    EXPECT_EQ(third.state(), third_before);
    for (const std::string_view name : {"core", "net"}) {
        EXPECT_EQ(versionInFile(name), "0.1.0");
        EXPECT_FALSE(std::filesystem::exists(changelogPath(name)));
    }

    // Once the hook is gone, the same command releases the other two.
    std::filesystem::remove(second.dir().path() / ".git/hooks/pre-commit");
    reload();

    const Result again = run(kRelease);

    EXPECT_EQ(again.exit_code, kExitOk) << again.err;
    EXPECT_EQ(again.err, "notch: app: no releasable commits since app@0.2.0\n");
    expectAnnotatedTagOnHead(second, "core@0.2.0");
    expectAnnotatedTagOnHead(third, "net@0.2.0");
}

TEST_F(WorkspaceVersionTest, AFailureWithOneRepositoryToReleasePrintsNoSummary) {
    addTaggedMember(repository_, "app");
    repository_.commit("feat: a", "app/file.txt");
    repository_.addHook("pre-commit", kRejectingHook);
    const TestRepository second;
    addTaggedMember(second, "core");
    const std::string before = snapshot({&repository_, &second});

    const Result result = run(kRelease);

    EXPECT_EQ(result.exit_code, kExitGit);
    EXPECT_EQ(result.err, "notch: core: no releasable commits since core@0.1.0\nrejected by hook\nnotch: " +
                                  top(repository_) + ": git commit failed: exit code 1\n");
    EXPECT_EQ(snapshot({&repository_, &second}), before);
}

TEST_F(WorkspaceVersionTest, AFailedWriteInTheSecondRepositoryRestoresOnlyThatRepository) {
    addTaggedMember(repository_, "app");
    repository_.commit("feat: a", "app/file.txt");
    const TestRepository second;
    addTaggedMember(second, "core");
    addTaggedMember(second, "net");
    second.commit("feat: b", "core/file.txt");
    second.commit("feat: c", "net/file.txt");
    const std::string before = second.state();

    const Result result = run(kRelease, {}, failingFor(member("net").file));

    EXPECT_EQ(result.exit_code, kExitWrite);
    EXPECT_EQ(result.err, cannotWrite(member("net").file) +
                                  "notch: released: app@0.2.0\nnotch: not released: core, net\n");
    expectAnnotatedTagOnHead(repository_, "app@0.2.0");
    EXPECT_EQ(second.state(), before);
    for (const std::string_view name : {"core", "net"}) {
        EXPECT_EQ(versionInFile(name), "0.1.0");
        EXPECT_FALSE(std::filesystem::exists(changelogPath(name)));
    }
}

TEST_F(WorkspaceVersionTest, AFailedSecondTagKeepsTheCommitAndPrintsTheCommandThatFinishes) {
    addTaggedMember(repository_, "app");
    addTaggedMember(repository_, "core");
    repository_.commit("feat: a", "app/file.txt");
    repository_.commit("feat: b", "core/file.txt");
    // git can't have both the tag core@0.2.0 and one below that name.
    repository_.tag("core@0.2.0/blocker");
    const TestRepository second;
    addTaggedMember(second, "net");
    second.commit("feat: c", "net/file.txt");
    const std::string before = second.state();

    const Result result = run(kRelease);

    ASSERT_EQ(result.exit_code, kExitGit) << result.err;
    const std::string commit = head(repository_);
    EXPECT_TRUE(result.out.ends_with("committed " + hash7(commit) + " chore(release): 2 projects\ntagged app@0.2.0\n")) << result.out;
    EXPECT_TRUE(contains(result.err, "\nnotch: " + top(repository_) + ": git tag failed: exit code ")) << result.err;
    // core is in neither summary line, since the finishing command names it.
    EXPECT_TRUE(result.err.ends_with("\nnotch: core@0.2.0 is committed but not tagged; finish with: git -C \"" + top(repository_) +
                                     "\" tag -a core@0.2.0 -m core@0.2.0 " + commit +
                                     "\nnotch: released: app@0.2.0\nnotch: not released: net\n"))
            << result.err;
    expectAnnotatedTagOnHead(repository_, "app@0.2.0");
    EXPECT_EQ(versionInFile("core"), "0.2.0");
    EXPECT_EQ(repository_.git({"status", "--porcelain"}), "");
    EXPECT_EQ(second.state(), before);

    // Once the name is free, the printed command finishes the Release.
    repository_.git({"tag", "-d", "core@0.2.0/blocker"});
    repository_.git({"-C", top(repository_), "tag", "-a", "core@0.2.0", "-m", "core@0.2.0", commit});

    expectAnnotatedTagOnHead(repository_, "core@0.2.0");
}

TEST_F(WorkspaceVersionTest, AFailedTagPrintsTheFinishingCommandOfThatTagAndOfEachTagAfterIt) {
    for (const std::string name : {"app", "core", "net"}) {
        addTaggedMember(repository_, name);
        repository_.commit("feat: a", name + "/file.txt");
    }
    // git can't have both the tag core@0.2.0 and one below that name.
    repository_.tag("core@0.2.0/blocker");

    const Result result = run(kRelease);

    ASSERT_EQ(result.exit_code, kExitGit) << result.err;
    const std::string commit = head(repository_);
    EXPECT_TRUE(result.out.ends_with("committed " + hash7(commit) + " chore(release): 3 projects\ntagged app@0.2.0\n")) << result.out;
    const std::string finish = "finish with: git -C \"" + top(repository_) + "\" tag -a ";
    EXPECT_TRUE(result.err.ends_with("\nnotch: core@0.2.0 is committed but not tagged; " + finish + "core@0.2.0 -m core@0.2.0 " + commit +
                                     "\nnotch: net@0.2.0 is committed but not tagged; " + finish + "net@0.2.0 -m net@0.2.0 " + commit + "\n"))
            << result.err;
    EXPECT_FALSE(contains(result.err, "app@0.2.0 is committed but not tagged")) << result.err;
    EXPECT_EQ(tagsOnHead(repository_), "app@0.2.0\n");
}

}  // namespace
}  // namespace notch
