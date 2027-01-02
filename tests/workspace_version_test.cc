// Tests of runWorkspaceVersion with a fixed date, against real repositories and
// files. Only the file writer is sometimes a fake, for writes that fail.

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

// The Projects in the order in which out tags them, where verb is "tagged" or
// "would tag" and every Tag pattern is <name>@{version}.
std::vector<std::string> taggedProjects(const std::string &out, const std::string &verb) {
    std::vector<std::string> names;
    std::istringstream lines(out);
    for (std::string line; std::getline(lines, line);) {
        if (line.starts_with(verb + " ")) {
            const std::string tag = line.substr(verb.size() + 1);
            names.push_back(tag.substr(0, tag.find('@')));
        }
    }

    return names;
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

    // Adds a private Member with the default Tag pattern, whose root is folder in
    // dir, and writes its Project file. Commits nothing.
    void addPrivateMember(const TempDir &dir, const std::string &folder, const std::string &name) {
        const std::filesystem::path file = dir.write(std::filesystem::path(folder) / "notch.toml", projectFileText(name, "private"));
        workspace_.projects.push_back(loadProject(file));
    }

    // Adds the Member name with the Tag pattern <name>@{version} in the folder
    // <name> of repository, commits it, and tags its Version 0.1.0.
    void addTaggedMember(const TestRepository &repository, const std::string &name) {
        addMember(repository.dir(), name, name, name + "@{version}");
        commitMember(repository, name);
        repository.tag(name + "@0.1.0");
    }

    // Marks the Member called name as the Main Project in memory only.
    void markMain(std::string_view name) {
        std::ranges::find(workspace_.projects, name, &Project::name)->is_main = true;
    }

    // As addTaggedMember, for a Member that bundles each of bundled, with recorded
    // as their recorded Version.
    void addBundler(const TestRepository &repository, const std::string &name, const std::vector<std::string> &bundled,
                    const std::string &recorded = "0.1.0") {
        addMember(repository.dir(), name, name, name + "@{version}");
        std::string text = projectFileText(name, "0.1.0") + "\n[project.bundles]\n";
        for (const std::string &other : bundled) {
            text += other + " = \"" + recorded + "\"\n";
        }
        Project &project = workspace_.projects.back();
        repository.dir().write(std::filesystem::path(name) / "notch.toml", text);
        project.bundles = loadProject(project.file).bundles;
        commitMember(repository, name);
        repository.tag(name + "@0.1.0");
    }

    // Commits a feature to each Member called one of names, all in repository.
    static void commitFeatures(const TestRepository &repository, const std::vector<std::string> &names) {
        for (const std::string &name : names) {
            repository.commit("feat: a", name + "/file.txt");
        }
    }

    // Expects that a dry run and then a real Release tag the Projects in this order.
    void expectReleaseOrder(const std::vector<std::string> &names) const {
        const Result planned = run(kReleaseDryRun);
        const Result released = run(kRelease);

        EXPECT_EQ(planned.exit_code, kExitOk) << planned.err;
        EXPECT_EQ(taggedProjects(planned.out, "would tag"), names) << planned.out;
        EXPECT_EQ(released.exit_code, kExitOk) << released.err;
        EXPECT_EQ(taggedProjects(released.out, "tagged"), names) << released.out;
    }

    // Commits every file of the Member in the folder name, which asks for no Bump.
    static void commitMember(const TestRepository &repository, const std::string &name) {
        repository.git({"add", "--", name});
        repository.commit("chore: add " + name, name + "/file.txt");
    }

    // Versions the Members called names, or every Member that isn't private when
    // names is empty.
    Result run(const VersionOptions &options, const std::vector<std::string> &names = {},
               const FileWriter &write_file = writeFileAtomically) const {
        std::vector<const Project *> chosen;
        for (const Project &project : workspace_.projects) {
            if (names.empty() ? !project.isPrivate() : std::ranges::find(names, project.name) != names.end()) {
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

TEST_F(WorkspaceVersionTest, AWorkspaceWithOnlyPrivateProjectsHasNothingToReleaseEvenWithoutGit) {
    addPrivateMember(repository_.dir(), "contracts", "contracts");
    addPrivateMember(repository_.dir(), "e2e", "e2e");
    const TempDir empty;
    const ScopedEnvironmentVariable path("PATH", empty.path().string());

    for (const VersionOptions &options : {kWrite, kDryRun, kRelease, kReleaseDryRun}) {
        const Result result = run(options);

        EXPECT_EQ(result.exit_code, kExitNothingToRelease);
        EXPECT_EQ(result.out, "");
        EXPECT_EQ(result.err, "notch: every project of the workspace is private\n");
    }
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

TEST_F(WorkspaceVersionTest, PrivateProjectsShareNoTagPattern) {
    addPrivateMember(repository_.dir(), "contracts", "contracts");
    addMember(repository_.dir(), "app", "app", "v{version}");
    addPrivateMember(repository_.dir(), "e2e", "e2e");
    repository_.git({"add", "."});
    repository_.commit("feat: a", "app/file.txt");

    const Result result = run(kRelease);

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_TRUE(result.out.starts_with("app: 0.1.0 -> 0.2.0\n")) << result.out;
    EXPECT_EQ(result.err, "");
    EXPECT_EQ(filesInHead(repository_), "app/CHANGELOG.md\napp/notch.toml\n");
    EXPECT_EQ(tagsOnHead(repository_), "v0.2.0\n");
    for (const std::string name : {"contracts", "e2e"}) {
        EXPECT_EQ(readFile(member(name).file), projectFileText(name, "private"));
        EXPECT_FALSE(std::filesystem::exists(changelogPath(name)));
    }
}

TEST_F(WorkspaceVersionTest, ATagPatternSharedNextToAPrivateProjectIsRefused) {
    addPrivateMember(repository_.dir(), "contracts", "contracts");
    addMember(repository_.dir(), "app", "app", "v{version}");
    addMember(repository_.dir(), "core", "core", "v{version}");
    repository_.commit("feat: a", "app/file.txt");

    const Result result = run(kWrite);

    EXPECT_EQ(result.exit_code, kExitProject);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err,
              "notch: projects 'app' and 'core' share the tag pattern 'v{version}' in one repository; set tag in notch.toml\n");
}

// Main Projects

TEST_F(WorkspaceVersionTest, TwoMainProjectsInOneRepositoryAreRefused) {
    addTaggedMember(repository_, "axon");
    addTaggedMember(repository_, "cursor");
    markMain("axon");
    markMain("cursor");
    repository_.commit("feat: a", "axon/file.txt");
    const std::string before = snapshot({&repository_});

    for (const VersionOptions &options : {kWrite, kDryRun, kRelease}) {
        const Result result = run(options);

        EXPECT_EQ(result.exit_code, kExitProject);
        EXPECT_EQ(result.out, "");
        EXPECT_EQ(result.err,
                  "notch: projects 'axon' and 'cursor' are both marked as main in one repository; remove main from one notch.toml\n");
        EXPECT_EQ(snapshot({&repository_}), before);
    }
}

TEST_F(WorkspaceVersionTest, TwoMainProjectsAreRefusedWhenOnlyAThirdMemberIsChosen) {
    addTaggedMember(repository_, "axon");
    addTaggedMember(repository_, "cursor");
    addTaggedMember(repository_, "cli");
    markMain("axon");
    markMain("cursor");
    repository_.commit("feat: a", "cli/file.txt");
    const std::string before = snapshot({&repository_});

    for (const VersionOptions &options : {kWrite, kDryRun, kRelease}) {
        const Result result = run(options, {"cli"});

        EXPECT_EQ(result.exit_code, kExitProject);
        EXPECT_EQ(result.out, "");
        EXPECT_EQ(result.err,
                  "notch: projects 'axon' and 'cursor' are both marked as main in one repository; remove main from one notch.toml\n");
        EXPECT_EQ(snapshot({&repository_}), before);
    }
}

TEST_F(WorkspaceVersionTest, ThreeMainProjectsReportEachLaterMemberAgainstTheFirst) {
    addTaggedMember(repository_, "axon");
    addTaggedMember(repository_, "cursor");
    addTaggedMember(repository_, "net");
    addTaggedMember(repository_, "ui");
    markMain("axon");
    markMain("cursor");
    markMain("ui");
    repository_.commit("feat: a", "axon/file.txt");
    const std::string before = snapshot({&repository_});

    for (const VersionOptions &options : {kWrite, kDryRun, kRelease}) {
        const Result result = run(options);

        EXPECT_EQ(result.exit_code, kExitProject);
        EXPECT_EQ(result.out, "");
        EXPECT_EQ(result.err,
                  "notch: projects 'axon' and 'cursor' are both marked as main in one repository; remove main from one notch.toml\n"
                  "notch: projects 'axon' and 'ui' are both marked as main in one repository; remove main from one notch.toml\n");
        EXPECT_EQ(snapshot({&repository_}), before);
    }
}

TEST_F(WorkspaceVersionTest, SharedTagPatternsAreReportedBeforeTwoMainProjects) {
    addMember(repository_.dir(), "axon", "axon", "v{version}");
    addMember(repository_.dir(), "cursor", "cursor", "v{version}");
    markMain("axon");
    markMain("cursor");
    repository_.commit("feat: a", "axon/file.txt");
    const std::string before = snapshot({&repository_});

    for (const VersionOptions &options : {kWrite, kDryRun, kRelease}) {
        const Result result = run(options);

        EXPECT_EQ(result.exit_code, kExitProject);
        EXPECT_EQ(result.out, "");
        EXPECT_EQ(result.err,
                  "notch: projects 'axon' and 'cursor' share the tag pattern 'v{version}' in one repository; set tag in notch.toml\n"
                  "notch: projects 'axon' and 'cursor' are both marked as main in one repository; remove main from one notch.toml\n");
        EXPECT_EQ(snapshot({&repository_}), before);
    }
}

TEST_F(WorkspaceVersionTest, SharedTagPatternsInASecondRepositoryComeBeforeMainProjectsInTheFirst) {
    addTaggedMember(repository_, "axon");
    addTaggedMember(repository_, "cursor");
    markMain("axon");
    markMain("cursor");
    repository_.commit("feat: a", "axon/file.txt");
    const TestRepository second;
    addMember(second.dir(), "net", "net", "v{version}");
    addMember(second.dir(), "ui", "ui", "v{version}");
    second.commit("feat: b", "net/file.txt");
    const std::string before = snapshot({&repository_, &second});

    const Result result = run(kWrite);

    EXPECT_EQ(result.exit_code, kExitProject);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err,
              "notch: projects 'net' and 'ui' share the tag pattern 'v{version}' in one repository; set tag in notch.toml\n"
              "notch: projects 'axon' and 'cursor' are both marked as main in one repository; remove main from one notch.toml\n");
    EXPECT_EQ(snapshot({&repository_, &second}), before);
}

TEST_F(WorkspaceVersionTest, OneMainProjectInEachOfTwoRepositoriesIsFine) {
    addTaggedMember(repository_, "axon");
    markMain("axon");
    repository_.commit("feat: a", "axon/file.txt");
    const TestRepository second;
    addTaggedMember(second, "core");
    markMain("core");
    second.commit("feat: b", "core/file.txt");

    const Result result = run(kWrite);

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "axon: 0.1.0 -> 0.2.0\ncore: 0.1.0 -> 0.2.0\n");
    EXPECT_EQ(result.err, "");
}

TEST_F(WorkspaceVersionTest, TwoMainProjectsInEachOfTwoRepositoriesAreAllReported) {
    addTaggedMember(repository_, "axon");
    addTaggedMember(repository_, "cursor");
    markMain("axon");
    markMain("cursor");
    repository_.commit("feat: a", "axon/file.txt");
    const TestRepository second;
    addTaggedMember(second, "core");
    addTaggedMember(second, "ui");
    markMain("core");
    markMain("ui");
    second.commit("feat: b", "core/file.txt");
    const std::string before = snapshot({&repository_, &second});

    for (const VersionOptions &options : {kWrite, kDryRun, kRelease}) {
        const Result result = run(options);

        EXPECT_EQ(result.exit_code, kExitProject);
        EXPECT_EQ(result.out, "");
        EXPECT_EQ(result.err,
                  "notch: projects 'axon' and 'cursor' are both marked as main in one repository; remove main from one notch.toml\n"
                  "notch: projects 'core' and 'ui' are both marked as main in one repository; remove main from one notch.toml\n");
        EXPECT_EQ(snapshot({&repository_, &second}), before);
    }
}

TEST_F(WorkspaceVersionTest, TwoMainProjectsInTheRepositoryOfNoChosenProjectAreFine) {
    addTaggedMember(repository_, "axon");
    repository_.commit("feat: a", "axon/file.txt");
    const TestRepository second;
    addTaggedMember(second, "core");
    addTaggedMember(second, "ui");
    markMain("core");
    markMain("ui");

    const Result result = run(kWrite, {"axon"});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "axon: 0.1.0 -> 0.2.0\n");
    EXPECT_EQ(result.err, "");
}

TEST_F(WorkspaceVersionTest, OneMainProjectNextToUnmarkedOnesIsFine) {
    addTaggedMember(repository_, "axon");
    addTaggedMember(repository_, "cursor");
    addTaggedMember(repository_, "cli");
    markMain("axon");
    repository_.commit("feat: a", "axon/file.txt");
    repository_.commit("feat: b", "cursor/file.txt");

    const Result result = run(kWrite);

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "axon: 0.1.0 -> 0.2.0\ncursor: 0.1.0 -> 0.2.0\n");
    EXPECT_EQ(result.err, "notch: cli: no releasable commits since cli@0.1.0\n");
}

// git

TEST_F(WorkspaceVersionTest, APrivateProjectOutsideAnyRepositoryIsPassedOver) {
    addTaggedMember(repository_, "app");
    repository_.commit("feat: a", "app/file.txt");
    const TempDir outside;
    addPrivateMember(outside, "contracts", "contracts");

    const Result result = run(kWrite);

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, "app: 0.1.0 -> 0.2.0\n");
    EXPECT_EQ(result.err, "");
}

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
    build.depends_on = {TargetReference{.project = "core", .target = "build"}};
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

TEST_F(WorkspaceVersionTest, AProjectFileThatLostARecordedVersionStopsTheRunBeforeTheFirstWrite) {
    addTaggedMember(repository_, "core");
    addBundler(repository_, "app", {"core"});
    repository_.commit("feat: a", "core/file.txt");
    repository_.dir().write("app/notch.toml", projectFileText("app", "0.1.0"));
    const std::string before = snapshot({&repository_});

    const Result result = run(kWrite);

    EXPECT_EQ(result.exit_code, kExitProject);
    EXPECT_EQ(result.out, "core: 0.1.0 -> 0.2.0\napp: 0.1.0 -> 0.2.0\n");
    EXPECT_EQ(result.err,
              "notch: app: bundles core 0.1.0 -> 0.2.0\n"
              "notch: app: cannot set the version: the Project file has no project.bundles.core string\n");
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

// The order of the repositories. Every Project to release has a commit of its own.

TEST_F(WorkspaceVersionTest, ABundledProjectsRepositoryIsReleasedBeforeThatOfItsBundler) {
    addBundler(repository_, "api", {"types"});
    commitFeatures(repository_, {"api"});
    const TestRepository second;
    addTaggedMember(second, "types");
    commitFeatures(second, {"types"});

    const Result result = run(kRelease);

    // The Versions stay in Member order.
    EXPECT_EQ(result.exit_code, kExitOk) << result.err;
    EXPECT_EQ(result.out, "api: 0.1.0 -> 0.2.0\ntypes: 0.1.0 -> 0.2.0\ncommitted " +
                                  hash7(head(second)) + " chore(release): types@0.2.0\ntagged types@0.2.0\ncommitted " +
                                  hash7(head(repository_)) + " chore(release): api@0.2.0\ntagged api@0.2.0\n");
}

TEST_F(WorkspaceVersionTest, AChainOverThreeRepositoriesIsReleasedFromItsEnd) {
    const TestRepository second;
    const TestRepository third;
    addBundler(repository_, "sdk", {"api"});
    addBundler(second, "api", {"types"});
    addTaggedMember(third, "types");
    commitFeatures(repository_, {"sdk"});
    commitFeatures(second, {"api"});
    commitFeatures(third, {"types"});

    expectReleaseOrder({"types", "api", "sdk"});
}

TEST_F(WorkspaceVersionTest, RepositoriesThatBundleFromEachOtherKeepTheOrderOfTheirFirstMember) {
    const TestRepository second;
    addBundler(repository_, "app", {"core"});
    addTaggedMember(repository_, "net");
    addTaggedMember(second, "core");
    addBundler(second, "ui", {"net"});
    commitFeatures(repository_, {"app", "net"});
    commitFeatures(second, {"core", "ui"});

    expectReleaseOrder({"app", "net", "core", "ui"});
}

TEST_F(WorkspaceVersionTest, ARepositoryWaitsForAllThatBundleFromEachOther) {
    const TestRepository second;
    const TestRepository third;
    // sdk bundles only from the second repository, which leads to the third.
    addBundler(repository_, "sdk", {"core"});
    addTaggedMember(second, "core");
    addBundler(second, "ui", {"net"});
    addTaggedMember(third, "net");
    addBundler(third, "web", {"core"});
    commitFeatures(repository_, {"sdk"});
    commitFeatures(second, {"core", "ui"});
    commitFeatures(third, {"net", "web"});

    expectReleaseOrder({"core", "ui", "net", "web", "sdk"});
}

TEST_F(WorkspaceVersionTest, RepositoriesInALongerLoopKeepTheOrderOfTheirFirstMember) {
    const TestRepository second;
    const TestRepository third;
    addTaggedMember(repository_, "a");
    addBundler(repository_, "a-user", {"b"});
    addTaggedMember(second, "b");
    addBundler(second, "b-user", {"c"});
    addTaggedMember(third, "c");
    addBundler(third, "c-user", {"a"});
    commitFeatures(repository_, {"a", "a-user"});
    commitFeatures(second, {"b", "b-user"});
    commitFeatures(third, {"c", "c-user"});

    expectReleaseOrder({"a", "a-user", "b", "b-user", "c", "c-user"});
}

TEST_F(WorkspaceVersionTest, ABundledProjectWithoutANewVersionDoesNotOrderTheRepositories) {
    const TestRepository second;
    addBundler(repository_, "api", {"types"});
    addTaggedMember(repository_, "idle");
    addTaggedMember(second, "types");
    // Would make the two bundle from each other if idle got a new Version.
    addBundler(second, "ui", {"idle"});
    commitFeatures(repository_, {"api"});
    commitFeatures(second, {"types", "ui"});

    expectReleaseOrder({"types", "ui", "api"});
}

TEST_F(WorkspaceVersionTest, ABundlerWithoutANewVersionDoesNotOrderTheRepositories) {
    const TestRepository second;
    addBundler(repository_, "api", {"types"});
    addTaggedMember(repository_, "net");
    addTaggedMember(second, "types");
    // Records the Version that net is about to get, so it asks for no Bump.
    addBundler(second, "idle", {"net"}, "0.2.0");
    commitFeatures(repository_, {"api", "net"});
    commitFeatures(second, {"types"});

    expectReleaseOrder({"types", "api", "net"});
}

TEST_F(WorkspaceVersionTest, RepositoriesWithoutARelationshipKeepTheOrderOfTheirFirstMember) {
    const TestRepository second;
    const TestRepository third;
    // Only the last two are related, so web doesn't move.
    addTaggedMember(repository_, "web");
    addBundler(second, "api", {"types"});
    addTaggedMember(third, "types");
    commitFeatures(repository_, {"web"});
    commitFeatures(second, {"api"});
    commitFeatures(third, {"types"});

    expectReleaseOrder({"web", "types", "api"});
}

TEST_F(WorkspaceVersionTest, TheReleaseChecksKeepTheMemberOrderOfTheRepositories) {
    const TestRepository second;
    addBundler(repository_, "api", {"types"});
    addTaggedMember(second, "types");
    commitFeatures(repository_, {"api"});
    commitFeatures(second, {"types"});
    repository_.dir().write("api/file.txt", "edited\n");
    second.dir().write("types/file.txt", "edited\n");

    const Result result = run(kRelease);

    EXPECT_EQ(result.exit_code, kExitReleaseRefused);
    EXPECT_EQ(result.err, "notch: cannot release in " + top(repository_) + ": tracked files have uncommitted changes\n" +
                                  "notch: cannot release in " + top(second) + ": tracked files have uncommitted changes\n");
}

// Failed releases

TEST_F(WorkspaceVersionTest, ARejectedCommitOfABundledProjectLeavesTheRepositoryOfItsBundlerAlone) {
    const TestRepository second;
    addBundler(repository_, "api", {"types"});
    addTaggedMember(second, "types");
    commitFeatures(repository_, {"api"});
    commitFeatures(second, {"types"});
    second.addHook("pre-commit", kRejectingHook);
    const std::string before = snapshot({&repository_, &second});

    const Result result = run(kRelease);

    EXPECT_EQ(result.exit_code, kExitGit);
    EXPECT_TRUE(result.err.ends_with("rejected by hook\nnotch: " + top(second) +
                                     ": git commit failed: exit code 1\nnotch: not released: types, api\n"))
            << result.err;
    EXPECT_EQ(snapshot({&repository_, &second}), before);
}

TEST_F(WorkspaceVersionTest, AFailedTagNextToABundledProjectLeavesTheRepositoryOfItsBundlerAlone) {
    const TestRepository second;
    addBundler(repository_, "api", {"types"});
    addTaggedMember(second, "types");
    addTaggedMember(second, "ui");
    commitFeatures(repository_, {"api"});
    commitFeatures(second, {"types", "ui"});
    // git can't have both the tag ui@0.2.0 and one below that name.
    second.tag("ui@0.2.0/blocker");
    const std::string before = repository_.state();

    const Result result = run(kRelease);

    EXPECT_EQ(result.exit_code, kExitGit);
    EXPECT_TRUE(result.err.ends_with("\nnotch: released: types@0.2.0\nnotch: not released: api\n")) << result.err;
    expectAnnotatedTagOnHead(second, "types@0.2.0");
    EXPECT_EQ(repository_.state(), before);
    EXPECT_EQ(versionInFile("api"), "0.1.0");
    EXPECT_FALSE(std::filesystem::exists(changelogPath("api")));
}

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

// JSON

constexpr std::string_view kNoProjects = "{\"projects\":[]}\n";

// One Project in the expected document. The defaults are those of a Project at
// Version 0.1.0 that gets a feature and isn't released.
struct ExpectedProject {
    std::string name;
    std::string folder;
    std::string changelog;  // as in the file, with real newlines
    std::string commits;    // the items of the JSON array
    std::string version = "0.2.0";
    std::string bump = "minor";
    bool main = false;
    std::string bundles = "";  // the items of the JSON array
    std::optional<std::string> release_commit = std::nullopt;
    bool tagged = false;
};

// The Project called name in folder, whose only commit is hash, "feat: a".
ExpectedProject withFeature(const std::string &name, const std::string &folder, const std::string &hash) {
    return {.name = name,
            .folder = folder,
            .changelog = featureSection("0.2.0", "a", hash),
            .commits = "{\"hash\":\"" + hash + R"(","type":"feat","scope":null,"subject":"a","breaking":false,"breaking_note":null})"};
}

// The same Project after its release commit, tagged or not.
ExpectedProject released(ExpectedProject project, const std::string &commit, bool tagged) {
    project.release_commit = commit;
    project.tagged = tagged;
    return project;
}

// The text of the document with projects, whose Tag patterns are <name>@{version}.
std::string document(const std::vector<ExpectedProject> &projects) {
    std::string items;
    for (const ExpectedProject &project : projects) {
        std::string changelog;
        for (const char character : project.changelog) {
            changelog += character == '\n' ? "\\n" : std::string(1, character);
        }

        items += (items.empty() ? "{\"name\":\"" : ",{\"name\":\"") + project.name +
                 "\",\"folder\":\"" + project.folder +
                 "\",\"previous_version\":\"0.1.0\",\"version\":\"" + project.version +
                 "\",\"bump\":\"" + project.bump +
                 "\",\"tag\":\"" + project.name + "@" + project.version +
                 "\",\"main\":" + (project.main ? "true" : "false") +
                 ",\"changelog\":\"" + changelog +
                 "\",\"commits\":[" + project.commits +
                 "],\"bundles\":[" + project.bundles +
                 "],\"release_commit\":" + (project.release_commit ? "\"" + *project.release_commit + "\"" : "null") +
                 ",\"tagged\":" + (project.tagged ? "true" : "false") + "}";
    }

    return "{\"projects\":[" + items + "]}\n";
}

// Runs everything in the top folder of repository_, so its Members have their own
// name as folder.
class WorkspaceVersionJsonTest : public WorkspaceVersionTest {
protected:
    // Everything a run can change.
    struct State {
        std::vector<std::optional<std::string>> files;  // each Member's Project file and Changelog
        std::vector<std::string> repositories;

        bool operator==(const State &) const = default;
    };

    // Runs with options, puts everything back, and runs again with json. Expects
    // that both runs give the same exit code and err and change the same. Returns
    // the second one. others are the repositories besides repository_.
    Result runJson(VersionOptions options, const std::vector<const TestRepository *> &others = {},
                   const std::vector<std::string> &names = {}, const FileWriter &write_file = writeFileAtomically) const {
        // With a fixed time, both runs make commits and tags with the same hashes.
        const ScopedEnvironmentVariable author_date("GIT_AUTHOR_DATE", "2026-12-24T12:00:00Z");
        const ScopedEnvironmentVariable committer_date("GIT_COMMITTER_DATE", "2026-12-24T12:00:00Z");
        const ScopedCurrentPath current(repository_.dir().path());
        std::vector<const TestRepository *> repositories = others;
        repositories.push_back(&repository_);
        const State before = state(repositories);
        std::vector<std::string> heads;
        for (const TestRepository *repository : repositories) {
            heads.push_back(head(*repository));
        }

        const Result text = run(options, names, write_file);
        const State after_text = state(repositories);
        for (std::size_t i = 0; i < repositories.size(); ++i) {
            rewind(*repositories[i], heads[i]);
        }
        restoreFiles(before.files);
        EXPECT_EQ(state(repositories), before);

        options.json = true;
        const Result json = run(options, names, write_file);

        EXPECT_EQ(json.exit_code, text.exit_code);
        EXPECT_EQ(json.err, text.err);
        EXPECT_EQ(state(repositories), after_text);

        return json;
    }

    // The folder of the Member name in repository, one of those besides repository_.
    static std::string besideFolder(const TestRepository &repository, const std::string &name) {
        return "../" + repository.dir().path().filename().string() + "/" + name;
    }

private:
    std::vector<std::filesystem::path> files() const {
        std::vector<std::filesystem::path> files;
        for (const Project &project : workspace_.projects) {
            files.push_back(project.file);
            files.push_back(project.root / "CHANGELOG.md");
        }

        return files;
    }

    State state(const std::vector<const TestRepository *> &repositories) const {
        State state;
        for (const std::filesystem::path &file : files()) {
            state.files.push_back(std::filesystem::is_regular_file(file) ? std::optional(readFile(file)) : std::nullopt);
        }
        for (const TestRepository *repository : repositories) {
            state.repositories.push_back(repository->state());
        }

        return state;
    }

    void restoreFiles(const std::vector<std::optional<std::string>> &contents) const {
        const std::vector<std::filesystem::path> paths = files();
        for (std::size_t i = 0; i < paths.size(); ++i) {
            if (contents[i]) {
                writeFileAtomically(paths[i], *contents[i]);
            } else if (std::filesystem::is_regular_file(paths[i])) {
                std::filesystem::remove(paths[i]);
            }
        }
    }

    // Takes the branch back to commit and removes the tags on later commits. Leaves
    // the files.
    static void rewind(const TestRepository &repository, const std::string &commit) {
        std::istringstream tags(repository.git({"tag", "--no-merged", commit}));
        for (std::string tag; std::getline(tags, tag);) {
            repository.git({"tag", "-d", tag});
        }
        repository.git({"reset", "--quiet", commit});
    }
};

TEST_F(WorkspaceVersionJsonTest, ListsEachProjectWithANewVersionInMemberOrder) {
    addTaggedMember(repository_, "net");
    addTaggedMember(repository_, "app");
    addTaggedMember(repository_, "core");
    const std::string feature = repository_.commit("feat: a", "core/file.txt");
    const std::string fix = repository_.commit("fix: b", "net/file.txt");

    const Result result = runJson(kWrite);

    ExpectedProject net;
    net.name = "net";
    net.folder = "net";
    net.changelog = "## 0.1.1 (2026-12-24)\n\n### Bug fixes\n\n- b (" + hash7(fix) + ")\n\n";
    net.commits = "{\"hash\":\"" + fix + R"(","type":"fix","scope":null,"subject":"b","breaking":false,"breaking_note":null})";
    net.version = "0.1.1";
    net.bump = "patch";
    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, document({net, withFeature("core", "core", feature)}));
    EXPECT_EQ(result.err, "notch: app: no releasable commits since app@0.1.0\n");
    EXPECT_EQ(versionInFile("net"), "0.1.1");
    EXPECT_EQ(versionInFile("core"), "0.2.0");
}

TEST_F(WorkspaceVersionJsonTest, ListsOnlyTheChosenProjects) {
    std::vector<std::string> hashes;
    for (const std::string name : {"app", "core", "net"}) {
        addTaggedMember(repository_, name);
        hashes.push_back(repository_.commit("feat: a", name + "/file.txt"));
    }

    const Result result = runJson(kWrite, {}, {"net", "core"});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, document({withFeature("core", "core", hashes[1]), withFeature("net", "net", hashes[2])}));
}

TEST_F(WorkspaceVersionJsonTest, AWorkspaceWithoutProjectsGivesAnEmptyDocument) {
    repository_.commit("feat: a");

    const Result result = runJson(kWrite);

    EXPECT_EQ(result.exit_code, kExitNothingToRelease);
    EXPECT_EQ(result.out, kNoProjects);
    EXPECT_EQ(result.err, "notch: the workspace has no projects\n");
}

TEST_F(WorkspaceVersionJsonTest, OnlyPrivateProjectsGiveAnEmptyDocument) {
    repository_.commit("feat: a");
    addPrivateMember(repository_.dir(), "contracts", "contracts");
    addPrivateMember(repository_.dir(), "e2e", "e2e");

    const Result result = runJson(kWrite);

    EXPECT_EQ(result.exit_code, kExitNothingToRelease);
    EXPECT_EQ(result.out, kNoProjects);
    EXPECT_EQ(result.err, "notch: every project of the workspace is private\n");
}

TEST_F(WorkspaceVersionJsonTest, NothingToReleaseGivesAnEmptyDocument) {
    addTaggedMember(repository_, "app");
    addTaggedMember(repository_, "core");

    for (const VersionOptions &options : {kWrite, kDryRun, kRelease, kReleaseDryRun}) {
        const Result result = runJson(options);

        EXPECT_EQ(result.exit_code, kExitNothingToRelease);
        EXPECT_EQ(result.out, kNoProjects);
    }
}

TEST_F(WorkspaceVersionJsonTest, ABundlerWithoutCommitsOfItsOwnListsWhatItBundles) {
    addTaggedMember(repository_, "core");
    addBundler(repository_, "app", {"core"});
    const std::string feature = repository_.commit("feat: a", "core/file.txt");

    const Result result = runJson(kWrite);

    ExpectedProject app;
    app.name = "app";
    app.folder = "app";
    app.changelog = "## 0.2.0 (2026-12-24)\n\n### Bundled projects\n\n- core 0.1.0 -> 0.2.0\n\n";
    app.bundles = R"({"name":"core","previous_version":"0.1.0","version":"0.2.0"})";
    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, document({withFeature("core", "core", feature), app}));
    EXPECT_EQ(result.err, "notch: app: bundles core 0.1.0 -> 0.2.0\n");
}

TEST_F(WorkspaceVersionJsonTest, ADryRunGivesTheDocumentAndChangesNothing) {
    addTaggedMember(repository_, "app");
    addTaggedMember(repository_, "core");
    const std::string a = repository_.commit("feat: a", "app/file.txt");
    const std::string b = repository_.commit("feat: a", "core/file.txt");
    const std::string skipped = repository_.commit("Update core", "core/file.txt");
    const std::string before = snapshot({&repository_});

    for (const VersionOptions &options : {kDryRun, kReleaseDryRun}) {
        const Result result = runJson(options);

        EXPECT_EQ(result.exit_code, kExitOk);
        EXPECT_EQ(result.out, document({withFeature("app", "app", a), withFeature("core", "core", b)}));
        EXPECT_EQ(result.err, "notch: core: skipping " + hash7(skipped) + ": not a Conventional Commit: Update core\n");
        EXPECT_EQ(snapshot({&repository_}), before);
    }
}

TEST_F(WorkspaceVersionJsonTest, TwoProjectsReleasedInOneRepositoryHaveTheSameReleaseCommit) {
    addTaggedMember(repository_, "app");
    addTaggedMember(repository_, "core");
    const std::string a = repository_.commit("feat: a", "app/file.txt");
    const std::string b = repository_.commit("feat: a", "core/file.txt");

    const Result result = runJson(kRelease);

    const std::string commit = head(repository_);
    EXPECT_EQ(result.exit_code, kExitOk) << result.err;
    EXPECT_EQ(result.out, document({released(withFeature("app", "app", a), commit, true),
                                    released(withFeature("core", "core", b), commit, true)}));
    EXPECT_EQ(result.err, "");
    expectAnnotatedTagOnHead(repository_, "app@0.2.0");
    expectAnnotatedTagOnHead(repository_, "core@0.2.0");
}

TEST_F(WorkspaceVersionJsonTest, ABundlerThatIsReleasedLastKeepsItsPlaceAndItsOwnReleaseCommit) {
    const TestRepository second;
    addBundler(repository_, "api", {"types"}, "0.2.0");
    addTaggedMember(second, "types");
    const std::string a = repository_.commit("feat: a", "api/file.txt");
    const std::string b = second.commit("feat: a", "types/file.txt");
    // Lets the bundler's commit through only once the bundled Project is tagged.
    repository_.addHook("pre-commit", "git --git-dir='" + (second.dir().path() / ".git").generic_string() +
                                              "' rev-parse --quiet --verify refs/tags/types@0.2.0 >&2\n");

    const Result result = runJson(kRelease, {&second});

    EXPECT_EQ(result.exit_code, kExitOk) << result.err;
    EXPECT_EQ(result.out, document({released(withFeature("api", "api", a), head(repository_), true),
                                    released(withFeature("types", besideFolder(second, "types"), b), head(second), true)}));
}

TEST_F(WorkspaceVersionJsonTest, ARejectedCommitGivesTheReleasesUpToThatRepository) {
    const TestRepository second;
    const TestRepository third;
    addTaggedMember(repository_, "app");
    addTaggedMember(second, "core");
    addTaggedMember(third, "net");
    const std::string a = repository_.commit("feat: a", "app/file.txt");
    const std::string b = second.commit("feat: a", "core/file.txt");
    const std::string c = third.commit("feat: a", "net/file.txt");
    second.addHook("pre-commit", kRejectingHook);

    const Result result = runJson(kRelease, {&second, &third});

    EXPECT_EQ(result.exit_code, kExitGit);
    EXPECT_EQ(result.out, document({released(withFeature("app", "app", a), head(repository_), true),
                                    withFeature("core", besideFolder(second, "core"), b),
                                    withFeature("net", besideFolder(third, "net"), c)}));
    EXPECT_TRUE(result.err.ends_with("\nnotch: released: app@0.2.0\nnotch: not released: core, net\n")) << result.err;
}

TEST_F(WorkspaceVersionJsonTest, AFailedSecondTagGivesACommitThatIsNotTagged) {
    addTaggedMember(repository_, "app");
    addTaggedMember(repository_, "core");
    const std::string a = repository_.commit("feat: a", "app/file.txt");
    const std::string b = repository_.commit("feat: a", "core/file.txt");
    // git can't have both the tag core@0.2.0 and one below that name.
    repository_.tag("core@0.2.0/blocker");

    const Result result = runJson(kRelease);

    const std::string commit = head(repository_);
    EXPECT_EQ(result.exit_code, kExitGit);
    EXPECT_EQ(result.out, document({released(withFeature("app", "app", a), commit, true),
                                    released(withFeature("core", "core", b), commit, false)}));
    EXPECT_TRUE(result.err.ends_with(" tag -a core@0.2.0 -m core@0.2.0 " + commit + "\n")) << result.err;
}

TEST_F(WorkspaceVersionJsonTest, AChangelogThatCannotBeWrittenInTheSecondRepositoryKeepsTheFirstRelease) {
    const TestRepository second;
    addTaggedMember(repository_, "app");
    addTaggedMember(second, "core");
    const std::string a = repository_.commit("feat: a", "app/file.txt");
    const std::string b = second.commit("feat: a", "core/file.txt");

    const Result result = runJson(kRelease, {&second}, {}, failingFor(changelogPath("core")));

    EXPECT_EQ(result.exit_code, kExitWrite);
    EXPECT_EQ(result.out, document({released(withFeature("app", "app", a), head(repository_), true),
                                    withFeature("core", besideFolder(second, "core"), b)}));
    EXPECT_EQ(result.err, cannotWrite(changelogPath("core")) +
                                  "notch: released: app@0.2.0\nnotch: not released: core\n");
}

TEST_F(WorkspaceVersionJsonTest, AFileThatCannotBeReadGivesADocumentOnlyWithRelease) {
    const TestRepository second;
    addTaggedMember(repository_, "app");
    addTaggedMember(second, "core");
    const std::string a = repository_.commit("feat: a", "app/file.txt");
    const std::string b = second.commit("feat: a", "core/file.txt");
    second.dir().mkdir("core/CHANGELOG.md");

    const Result release = runJson(kRelease, {&second});
    const Result write = runJson(kWrite, {&second});

    EXPECT_EQ(release.exit_code, kExitWrite);
    EXPECT_EQ(release.out, document({withFeature("app", "app", a), withFeature("core", besideFolder(second, "core"), b)}));
    EXPECT_TRUE(release.err.ends_with("\nnotch: not released: app, core\n")) << release.err;
    EXPECT_EQ(write.exit_code, kExitWrite);
    EXPECT_EQ(write.out, "");
}

TEST_F(WorkspaceVersionJsonTest, AProjectFileThatLostItsVersionGivesADocumentOnlyWithRelease) {
    addTaggedMember(repository_, "app");
    repository_.dir().write("app/notch.toml", "[project]\nname = \"app\"\n");
    repository_.git({"add", "--", "app/notch.toml"});
    const std::string a = repository_.commit("feat: a", "app/file.txt");

    const Result release = runJson(kRelease);
    const Result write = runJson(kWrite);

    EXPECT_EQ(release.exit_code, kExitProject);
    EXPECT_EQ(release.out, document({withFeature("app", "app", a)}));
    EXPECT_EQ(write.exit_code, kExitProject);
    EXPECT_EQ(write.out, "");
}

TEST_F(WorkspaceVersionJsonTest, ASharedTagPatternGivesNoDocument) {
    addMember(repository_.dir(), "app", "app", "v{version}");
    addMember(repository_.dir(), "core", "core", "v{version}");
    repository_.commit("feat: a", "app/file.txt");

    const Result result = runJson(kWrite);

    EXPECT_EQ(result.exit_code, kExitProject);
    EXPECT_EQ(result.out, "");
}

TEST_F(WorkspaceVersionJsonTest, TwoMainProjectsGiveNoDocument) {
    addTaggedMember(repository_, "axon");
    addTaggedMember(repository_, "cursor");
    markMain("axon");
    markMain("cursor");
    repository_.commit("feat: a", "axon/file.txt");

    for (const VersionOptions &options : {kWrite, kDryRun, kRelease}) {
        const Result result = runJson(options);

        EXPECT_EQ(result.exit_code, kExitProject);
        EXPECT_EQ(result.out, "");
        EXPECT_EQ(result.err,
                  "notch: projects 'axon' and 'cursor' are both marked as main in one repository; remove main from one notch.toml\n");
    }
}

TEST_F(WorkspaceVersionJsonTest, ReportsMainForAMarkedAndAnUnmarkedProject) {
    addTaggedMember(repository_, "axon");
    addTaggedMember(repository_, "cursor");
    markMain("axon");
    const std::string a = repository_.commit("feat: a", "axon/file.txt");
    const std::string b = repository_.commit("feat: a", "cursor/file.txt");

    ExpectedProject axon = withFeature("axon", "axon", a);
    axon.main = true;
    const ExpectedProject cursor = withFeature("cursor", "cursor", b);

    for (const VersionOptions &options : {kDryRun, kWrite}) {
        const Result result = runJson(options);

        EXPECT_EQ(result.exit_code, kExitOk) << result.err;
        EXPECT_EQ(result.out, document({axon, cursor}));
        EXPECT_EQ(result.err, "");
    }
}

TEST_F(WorkspaceVersionJsonTest, ReportsMainForAMarkedAndAnUnmarkedProjectWithRelease) {
    addTaggedMember(repository_, "axon");
    addTaggedMember(repository_, "cursor");
    markMain("axon");
    const std::string a = repository_.commit("feat: a", "axon/file.txt");
    const std::string b = repository_.commit("feat: a", "cursor/file.txt");

    const Result result = runJson(kRelease);

    const std::string commit = head(repository_);
    ExpectedProject axon = released(withFeature("axon", "axon", a), commit, true);
    axon.main = true;
    const ExpectedProject cursor = released(withFeature("cursor", "cursor", b), commit, true);
    EXPECT_EQ(result.exit_code, kExitOk) << result.err;
    EXPECT_EQ(result.out, document({axon, cursor}));
    EXPECT_EQ(result.err, "");
}

TEST_F(WorkspaceVersionJsonTest, OnlyTheUnmarkedProjectWithSomethingToReleaseIsListed) {
    addTaggedMember(repository_, "axon");
    addTaggedMember(repository_, "cursor");
    markMain("axon");
    const std::string b = repository_.commit("feat: a", "cursor/file.txt");

    const Result result = runJson(kWrite);

    EXPECT_EQ(result.exit_code, kExitOk) << result.err;
    EXPECT_EQ(result.out, document({withFeature("cursor", "cursor", b)}));
    EXPECT_EQ(result.err, "notch: axon: no releasable commits since axon@0.1.0\n");
}

TEST_F(WorkspaceVersionJsonTest, OneMainProjectInEachOfTwoRepositoriesIsMarkedTrue) {
    const TestRepository second;
    addTaggedMember(repository_, "axon");
    addTaggedMember(second, "core");
    markMain("axon");
    markMain("core");
    const std::string a = repository_.commit("feat: a", "axon/file.txt");
    const std::string b = second.commit("feat: a", "core/file.txt");

    const Result result = runJson(kWrite, {&second});

    ExpectedProject axon = withFeature("axon", "axon", a);
    axon.main = true;
    ExpectedProject core = withFeature("core", besideFolder(second, "core"), b);
    core.main = true;
    EXPECT_EQ(result.exit_code, kExitOk) << result.err;
    EXPECT_EQ(result.out, document({axon, core}));
    EXPECT_EQ(result.err, "");
}

TEST_F(WorkspaceVersionJsonTest, AChosenProjectOutsideAnyRepositoryGivesNoDocument) {
    addTaggedMember(repository_, "app");
    repository_.commit("feat: a", "app/file.txt");
    const TempDir outside;
    addMember(outside, "core", "core", "v{version}");

    for (const VersionOptions &options : {kWrite, kRelease}) {
        const Result result = runJson(options);

        EXPECT_EQ(result.exit_code, kExitGit);
        EXPECT_EQ(result.out, "");
        EXPECT_EQ(result.err, "notch: core: " + member("core").root.string() + " is not in a git repository\n");
    }
}

TEST_F(WorkspaceVersionJsonTest, ARefusedReleaseGivesNoDocument) {
    addTaggedMember(repository_, "app");
    repository_.commit("feat: a", "app/file.txt");
    repository_.tag("app@0.2.0");

    const Result existing_tag = runJson(kRelease);
    repository_.dir().write("app/file.txt", "changed\n");
    const Result dirty = runJson(kRelease);

    EXPECT_EQ(existing_tag.exit_code, kExitReleaseRefused);
    EXPECT_EQ(existing_tag.out, "");
    EXPECT_EQ(dirty.exit_code, kExitReleaseRefused);
    EXPECT_EQ(dirty.out, "");
}

TEST_F(WorkspaceVersionJsonTest, AFailedWriteWithoutReleaseGivesNoDocument) {
    addTaggedMember(repository_, "app");
    addTaggedMember(repository_, "core");
    commitFeatures(repository_, {"app", "core"});

    const Result result = runJson(kWrite, {}, {}, failingFor(member("core").file));

    EXPECT_EQ(result.exit_code, kExitWrite);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, cannotWrite(member("core").file));
}

}  // namespace
}  // namespace notch
