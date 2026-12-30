// Tests of workOutChosenVersions with a fixed date, on Workspaces built by hand
// around real repositories.

#include "notch/chosen_versions.h"

#include <algorithm>
#include <filesystem>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "git_test_support.h"
#include "notch/cli.h"
#include "notch/git.h"
#include "notch/project.h"
#include "notch/version_steps.h"
#include "notch/versioning.h"
#include "notch/workspace.h"
#include "test_support.h"

namespace notch {
namespace {

constexpr std::string_view kDate = "2026-12-27";

using Lines = std::vector<std::string>;

struct Result {
    int exit_code;
    std::string err;
    Lines versions;  // "<project> <new Version>", then " (<name> <recorded> -> <current>)" for each raised one
};

// The other Project's name and its Version, sorted by name as in Project.
using Relationships = std::map<std::string, std::string>;

std::vector<Relationship> relationships(const Relationships &entries) {
    std::vector<Relationship> result;
    for (const auto &[project, version] : entries) {
        result.push_back({project, version});
    }

    return result;
}

std::string summary(const ChosenVersion &version) {
    std::string text = version.project->name + " " + version.pending.version;
    for (const BundledVersion &raised : version.pending.raised) {
        text += " (" + raised.name + " " + raised.recorded + " -> " + raised.current + ")";
    }

    return text;
}

// A Workspace of which every Project has its own folder and the Tag pattern
// <name>@{version}. Unless a test says otherwise, they share one repository, and
// each one's Version tag is there when it is added.
class ChosenVersionsTest : public testing::Test {
protected:
    ChosenVersionsTest() { repository_.commit("chore: start"); }

    // Adds a Project whose folder, called name, is in the shared repository.
    void add(const std::string &name, const std::string &version, const Relationships &bundles = {}, const Relationships &uses = {}) {
        addIn(repository_, name, version, bundles, uses);
    }

    // Adds a Project whose folder is in repository, which must have a commit.
    void addIn(const TestRepository &repository, const std::string &name, const std::string &version,
               const Relationships &bundles = {}, const Relationships &uses = {}) {
        addAt(repository.dir().mkdir(name), name, version, bundles, uses);
        repository.tag(name + "@" + version);
    }

    // Adds a Project in folder, and touches no repository.
    void addAt(const std::filesystem::path &folder, const std::string &name, const std::string &version,
               const Relationships &bundles = {}, const Relationships &uses = {}) {
        Project project;
        project.file = folder / "notch.toml";
        project.root = folder;
        project.name = name;
        project.version = version;
        project.tag_pattern = name + "@{version}";
        project.sets_tag_pattern = true;
        project.bundles = relationships(bundles);
        project.uses = relationships(uses);
        workspace_.projects.push_back(std::move(project));
    }

    // Commits a change in the folder of the Project called name. Returns the hash.
    std::string commit(const std::string &name, const std::string &message) const {
        return repository_.commit(message, std::filesystem::path(name) / "file.txt");
    }

    // Gives the Project called name a new Version, as an earlier Release did.
    void release(const std::string &name, const std::string &version) {
        commit(name, "chore(release): " + name + "@" + version);
        repository_.tag(name + "@" + version);
        member(name).version = version;
    }

    Project &member(std::string_view name) {
        return *std::ranges::find(workspace_.projects, name, &Project::name);
    }

    // Puts the Members in the order of names.
    void reorder(const Lines &names) {
        std::vector<Project> projects;
        for (const std::string &name : names) {
            projects.push_back(member(name));
        }
        workspace_.projects = std::move(projects);
    }

    // Chooses the Projects called names, whose order doesn't matter.
    Result run(const Lines &names, MessageStyle style = MessageStyle::kNamed, bool report_skipped = false) const {
        std::vector<const Project *> chosen;
        for (const Project &project : workspace_.projects) {
            if (std::ranges::find(names, project.name) != names.end()) {
                chosen.push_back(&project);
            }
        }

        std::ostringstream err;
        const ChosenVersions result = workOutChosenVersions(findGit(), workspace_, chosen, kDate, report_skipped, style, err);

        Lines versions;
        for (const ChosenVersion &version : result.versions) {
            versions.push_back(summary(version));
        }

        return {result.exit_code, err.str(), versions};
    }

    Result runAll() const {
        Lines names;
        for (const Project &project : workspace_.projects) {
            names.push_back(project.name);
        }

        return run(names);
    }

    // What git says when it can't read the history of the Project called name.
    std::string gitFailure(std::string_view name) {
        std::ostringstream ignored;
        try {
            workOutVersion(findGit(), member(name), {}, kDate, false, "", ignored);
        } catch (const GitError &error) {
            return error.what();
        }

        ADD_FAILURE() << "git reads the history of " << name;
        return "";
    }

    TestRepository repository_;
    Workspace workspace_;
};

// Without relationships

TEST_F(ChosenVersionsTest, EachChosenProjectGetsTheVersionItsCommitsAskFor) {
    add("types", "1.2.0");
    add("api", "1.4.0");
    add("web", "2.0.0");
    commit("types", "feat: a");
    commit("api", "docs: b");
    commit("web", "fix: c");

    const Result result = runAll();

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.versions, (Lines{"types 1.3.0", "web 2.0.1"}));
    EXPECT_EQ(result.err, "notch: api: no releasable commits since api@1.4.0\n");
}

TEST_F(ChosenVersionsTest, PlainStyleLeavesOutTheProjectName) {
    add("types", "1.2.0");
    add("api", "1.4.0", {{"types", "1.1.0"}});
    const std::string skipped = commit("api", "wip");

    const Result result = run({"api"}, MessageStyle::kPlain, true);

    EXPECT_EQ(result.versions, Lines{"api 1.5.0 (types 1.1.0 -> 1.2.0)"});
    EXPECT_EQ(result.err, "notch: skipping " + skipped.substr(0, 7) +
                                  ": not a Conventional Commit: wip\n"
                                  "notch: bundles types 1.1.0 -> 1.2.0\n");
}

// Bundles

TEST_F(ChosenVersionsTest, ABundlerGetsTheLevelOfItsBundledProject) {
    add("types", "1.2.0");
    add("api", "1.4.0", {{"types", "1.2.0"}});

    commit("types", "docs: a");
    const Result docs = runAll();
    EXPECT_EQ(docs.exit_code, kExitNothingToRelease);
    EXPECT_EQ(docs.versions, Lines{});
    EXPECT_EQ(docs.err,
              "notch: types: no releasable commits since types@1.2.0\n"
              "notch: api: no releasable commits since api@1.4.0\n");

    commit("types", "fix: b");
    const Result fix = runAll();
    EXPECT_EQ(fix.exit_code, kExitOk);
    EXPECT_EQ(fix.versions, (Lines{"types 1.2.1", "api 1.4.1 (types 1.2.0 -> 1.2.1)"}));
    EXPECT_EQ(fix.err, "notch: api: bundles types 1.2.0 -> 1.2.1\n");

    commit("types", "feat: c");
    EXPECT_EQ(runAll().versions, (Lines{"types 1.3.0", "api 1.5.0 (types 1.2.0 -> 1.3.0)"}));

    commit("types", "fix!: d");
    EXPECT_EQ(runAll().versions, (Lines{"types 2.0.0", "api 2.0.0 (types 1.2.0 -> 2.0.0)"}));
}

TEST_F(ChosenVersionsTest, TheHighestOfOwnCommitsAndBundledProjectsWins) {
    add("types", "1.2.0");
    add("api", "1.4.0", {{"types", "1.2.0"}});
    add("low", "1.0.0");
    add("high", "1.0.0", {{"low", "1.0.0"}});
    commit("types", "fix: a");
    commit("api", "feat: b");
    commit("low", "feat: c");
    commit("high", "fix: d");

    EXPECT_EQ(runAll().versions, (Lines{"types 1.2.1", "api 1.5.0 (types 1.2.0 -> 1.2.1)",
                                        "low 1.1.0", "high 1.1.0 (low 1.0.0 -> 1.1.0)"}));
}

TEST_F(ChosenVersionsTest, ABumpTravelsThroughAChainWhateverTheMemberOrder) {
    add("types", "1.2.0");
    add("api", "1.4.0", {{"types", "1.2.0"}});
    add("sdk", "3.0.0", {{"api", "1.4.0"}});
    commit("types", "feat: a");
    const std::map<std::string, std::string> versions = {
            {"types", "types 1.3.0"},
            {"api", "api 1.5.0 (types 1.2.0 -> 1.3.0)"},
            {"sdk", "sdk 3.1.0 (api 1.4.0 -> 1.5.0)"},
    };
    const std::map<std::string, std::string> lines = {
            {"types", ""},
            {"api", "notch: api: bundles types 1.2.0 -> 1.3.0\n"},
            {"sdk", "notch: sdk: bundles api 1.4.0 -> 1.5.0\n"},
    };

    Lines order = {"api", "sdk", "types"};
    do {
        SCOPED_TRACE(order[0] + ", " + order[1] + ", " + order[2]);
        reorder(order);

        const Result result = runAll();

        EXPECT_EQ(result.exit_code, kExitOk);
        EXPECT_EQ(result.versions, (Lines{versions.at(order[0]), versions.at(order[1]), versions.at(order[2])}));
        EXPECT_EQ(result.err, lines.at(order[0]) + lines.at(order[1]) + lines.at(order[2]));
    } while (std::ranges::next_permutation(order).found);
}

TEST_F(ChosenVersionsTest, AProjectBundledByTwoOthersRaisesBoth) {
    add("sdk", "3.0.0", {{"types", "1.2.0"}});
    add("api", "1.4.0", {{"types", "1.2.0"}});
    add("types", "1.2.0");
    commit("types", "feat: a");

    const Result result = runAll();

    EXPECT_EQ(result.versions, (Lines{"sdk 3.1.0 (types 1.2.0 -> 1.3.0)", "api 1.5.0 (types 1.2.0 -> 1.3.0)", "types 1.3.0"}));
    EXPECT_EQ(result.err,
              "notch: sdk: bundles types 1.2.0 -> 1.3.0\n"
              "notch: api: bundles types 1.2.0 -> 1.3.0\n");
}

TEST_F(ChosenVersionsTest, ABundlerCatchesUpOnceWithSeveralEarlierReleases) {
    add("types", "1.2.0");
    add("api", "1.4.0", {{"types", "1.2.0"}});
    release("types", "1.2.1");
    release("types", "1.3.0");

    const Result result = runAll();

    EXPECT_EQ(result.versions, Lines{"api 1.5.0 (types 1.2.0 -> 1.3.0)"});
    EXPECT_EQ(result.err,
              "notch: types: no releasable commits since types@1.3.0\n"
              "notch: api: bundles types 1.2.0 -> 1.3.0\n");
}

TEST_F(ChosenVersionsTest, ABundlerCatchesUpWithAProjectInItsOwnRepository) {
    const TestRepository types;
    types.commit("chore: start");
    addIn(types, "types", "1.3.0");
    add("api", "1.4.0", {{"types", "1.2.0"}});

    EXPECT_EQ(runAll().versions, Lines{"api 1.5.0 (types 1.2.0 -> 1.3.0)"});

    types.commit("feat!: a", "types/file.txt");

    EXPECT_EQ(runAll().versions, (Lines{"types 2.0.0", "api 2.0.0 (types 1.2.0 -> 2.0.0)"}));
}

TEST_F(ChosenVersionsTest, ARecordedVersionThatIsAheadStaysNextToOneThatIsRaised) {
    add("auth", "1.0.0");
    add("types", "1.2.0");
    add("api", "1.4.0", {{"auth", "1.1.0"}, {"types", "1.2.0"}});
    commit("types", "fix: a");

    const Result result = runAll();

    EXPECT_EQ(result.versions, (Lines{"types 1.2.1", "api 1.4.1 (types 1.2.0 -> 1.2.1)"}));
    EXPECT_EQ(result.err,
              "notch: auth: no releasable commits since auth@1.0.0\n"
              "notch: api: warning: records auth 1.1.0, but auth is at 1.0.0\n"
              "notch: api: bundles types 1.2.0 -> 1.2.1\n");
}

TEST_F(ChosenVersionsTest, ARecordedVersionThatIsAheadGivesNoBump) {
    add("types", "1.2.0");
    add("api", "1.4.0", {{"types", "1.3.0"}});

    const Result nothing = run({"api"});
    commit("api", "fix: a");
    const Result own_commits = run({"api"});

    EXPECT_EQ(nothing.exit_code, kExitNothingToRelease);
    EXPECT_EQ(nothing.err,
              "notch: api: warning: records types 1.3.0, but types is at 1.2.0\n"
              "notch: api: no releasable commits since api@1.4.0\n");
    EXPECT_EQ(own_commits.versions, Lines{"api 1.4.1"});
    EXPECT_EQ(own_commits.err, "notch: api: warning: records types 1.3.0, but types is at 1.2.0\n");
}

TEST_F(ChosenVersionsTest, APrereleaseBundlerGraduates) {
    add("types", "1.2.0");
    add("api", "2.0.0-rc.1", {{"types", "1.2.0"}});
    add("sdk", "1.0.0", {{"api", "2.0.0-rc.1"}});
    commit("types", "fix: a");

    EXPECT_EQ(runAll().versions, (Lines{"types 1.2.1", "api 2.0.0 (types 1.2.0 -> 1.2.1)", "sdk 1.0.1 (api 2.0.0-rc.1 -> 2.0.0)"}));
}

// Chosen Projects

TEST_F(ChosenVersionsTest, ABundlerThatWasNotChosenIsNamedAndLeftAlone) {
    add("sdk", "3.0.0", {{"types", "1.2.1"}});
    add("api", "1.4.0", {{"types", "1.2.0"}});
    add("types", "1.2.0");
    commit("types", "feat: a");

    const Result alone = run({"types"});
    const Result both = run({"types", "api", "sdk"});

    EXPECT_EQ(alone.exit_code, kExitOk);
    EXPECT_EQ(alone.versions, Lines{"types 1.3.0"});
    EXPECT_EQ(alone.err,
              "notch: sdk still bundles types 1.2.1; run: notch version sdk\n"
              "notch: api still bundles types 1.2.0; run: notch version api\n");
    EXPECT_EQ(both.err,
              "notch: sdk: bundles types 1.2.1 -> 1.3.0\n"
              "notch: api: bundles types 1.2.0 -> 1.3.0\n");
}

TEST_F(ChosenVersionsTest, ABundlerThatIsUpToDateOrAheadIsNotNamed) {
    add("types", "1.2.0");
    add("api", "1.4.0", {{"types", "1.2.0"}});
    add("sdk", "3.0.0", {{"types", "1.3.0"}});

    const Result result = run({"types"});

    EXPECT_EQ(result.exit_code, kExitNothingToRelease);
    EXPECT_EQ(result.err, "notch: types: no releasable commits since types@1.2.0\n");
}

TEST_F(ChosenVersionsTest, ABundlerLeftBehindEarlierIsNamedAlsoWithNothingToRelease) {
    add("types", "1.3.0");
    add("api", "1.4.0", {{"types", "1.2.0"}});

    const Result result = run({"types"});

    EXPECT_EQ(result.exit_code, kExitNothingToRelease);
    EXPECT_EQ(result.err,
              "notch: types: no releasable commits since types@1.3.0\n"
              "notch: api still bundles types 1.2.0; run: notch version api\n");
}

TEST_F(ChosenVersionsTest, ABundledProjectWithSomethingToReleaseIsNamedAndDoesNotRaise) {
    add("types", "1.2.0");
    add("api", "1.4.0", {{"types", "1.2.0"}});
    add("sdk", "3.0.0", {{"api", "1.4.0"}});
    commit("types", "feat: a");

    const Result api = run({"api"});
    const Result sdk = run({"sdk"});

    EXPECT_EQ(api.exit_code, kExitNothingToRelease);
    EXPECT_EQ(api.err,
              "notch: api: no releasable commits since api@1.4.0\n"
              "notch: types is bundled by api and has something to release; run: notch version types\n");
    EXPECT_EQ(sdk.exit_code, kExitNothingToRelease);
    EXPECT_EQ(sdk.err,
              "notch: sdk: no releasable commits since sdk@3.0.0\n"
              "notch: types is bundled by sdk and has something to release; run: notch version types\n");
}

TEST_F(ChosenVersionsTest, ARaisedRecordedVersionCountsAsSomethingToRelease) {
    add("types", "1.3.0");
    add("api", "1.4.0", {{"types", "1.2.0"}});
    add("sdk", "3.0.0", {{"api", "1.4.0"}});

    EXPECT_EQ(run({"sdk"}).err,
              "notch: sdk: no releasable commits since sdk@3.0.0\n"
              "notch: api is bundled by sdk and has something to release; run: notch version api\n");
}

TEST_F(ChosenVersionsTest, WaitingProjectsAreFoundThroughAChosenOne) {
    add("types", "1.2.0");
    add("api", "1.4.0", {{"types", "1.2.0"}});
    add("sdk", "3.0.0", {{"api", "1.4.0"}});
    commit("types", "fix: a");
    commit("api", "feat: b");

    const Result result = run({"sdk", "api"});

    EXPECT_EQ(result.versions, (Lines{"api 1.5.0", "sdk 3.1.0 (api 1.4.0 -> 1.5.0)"}));
    EXPECT_EQ(result.err,
              "notch: sdk: bundles api 1.4.0 -> 1.5.0\n"
              "notch: types is bundled by api and has something to release; run: notch version types\n"
              "notch: types is bundled by sdk and has something to release; run: notch version types\n");
}

TEST_F(ChosenVersionsTest, TheEndsOfAChainAreChosenWithoutItsMiddle) {
    add("sdk", "3.0.0", {{"api", "1.4.0"}});
    add("api", "1.4.0", {{"types", "1.2.0"}});
    add("types", "1.2.0");
    commit("types", "feat: a");

    const Result result = run({"sdk", "types"});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.versions, Lines{"types 1.3.0"});
    EXPECT_EQ(result.err,
              "notch: sdk: no releasable commits since sdk@3.0.0\n"
              "notch: api is bundled by sdk and has something to release; run: notch version api\n"
              "notch: api still bundles types 1.2.0; run: notch version api\n");
}

TEST_F(ChosenVersionsTest, WaitingProjectsComeByBundlerThenByNameAndOncePerPair) {
    add("web", "1.0.0", {{"b", "1.0.0"}, {"c", "1.0.0"}});
    add("app", "1.0.0", {{"a", "1.0.0"}});
    add("c", "1.0.0", {{"a", "1.0.0"}});
    add("b", "1.0.0", {{"a", "1.0.0"}});
    add("a", "1.0.0");
    commit("a", "fix: a");
    commit("b", "fix: b");
    commit("c", "docs: c");

    EXPECT_EQ(run({"app", "web"}).err,
              "notch: web: no releasable commits since web@1.0.0\n"
              "notch: app: no releasable commits since app@1.0.0\n"
              "notch: a is bundled by web and has something to release; run: notch version a\n"
              "notch: b is bundled by web and has something to release; run: notch version b\n"
              "notch: a is bundled by app and has something to release; run: notch version a\n");
}

// Uses

TEST_F(ChosenVersionsTest, AMinorOrPatchVersionOfAUsedProjectChangesNothing) {
    add("api", "1.4.0");
    add("web", "2.0.0", {}, {{"api", "1"}});

    for (const std::string message : {"fix: a", "feat: b"}) {
        SCOPED_TRACE(message);
        commit("api", message);

        const Result result = runAll();

        EXPECT_EQ(result.versions.size(), 1U);
        EXPECT_EQ(result.err, "notch: web: no releasable commits since web@2.0.0\n");
    }
}

TEST_F(ChosenVersionsTest, ANewMajorVersionOfAUsedProjectWarnsUntilItIsDeclared) {
    add("api", "1.4.0");
    add("web", "2.0.0", {}, {{"api", "1"}});
    add("other", "1.0.0");
    commit("api", "feat!: a");
    const std::string warning =
            "notch: warning: web uses api 1, but api is at 2.0.0; once web works with it, set api = \"2\" in its [project.uses]\n";

    const Result all = run({"api", "web"});
    const Result api_waiting = run({"web"});
    release("api", "2.0.0");
    const Result web = run({"web"});
    const Result api = run({"api"});
    const Result neither = run({"other"});
    member("web").uses[0].version = "2";
    const Result declared = run({"api", "web"});

    EXPECT_EQ(all.exit_code, kExitOk);
    EXPECT_EQ(all.versions, Lines{"api 2.0.0"});
    EXPECT_EQ(all.err, "notch: web: no releasable commits since web@2.0.0\n" + warning);
    EXPECT_EQ(api_waiting.err, "notch: web: no releasable commits since web@2.0.0\n");
    EXPECT_EQ(web.exit_code, kExitNothingToRelease);
    EXPECT_EQ(web.err, "notch: web: no releasable commits since web@2.0.0\n" + warning);
    EXPECT_EQ(api.exit_code, kExitNothingToRelease);
    EXPECT_EQ(api.err, "notch: api: no releasable commits since api@2.0.0\n" + warning);
    EXPECT_EQ(neither.err, "notch: other: no releasable commits since other@1.0.0\n");
    EXPECT_EQ(declared.err,
              "notch: api: no releasable commits since api@2.0.0\n"
              "notch: web: no releasable commits since web@2.0.0\n");
}

TEST_F(ChosenVersionsTest, ANewMajorVersionWarnsAboutAPrivateProjectThatUsesIt) {
    add("api", "1.4.0");
    addAt(repository_.dir().mkdir("e2e"), "e2e", "private", {}, {{"api", "1"}});
    commit("api", "feat!: a");

    const Result result = run({"api"});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.versions, Lines{"api 2.0.0"});
    EXPECT_EQ(result.err,
              "notch: warning: e2e uses api 1, but api is at 2.0.0; once e2e works with it, set api = \"2\" in its [project.uses]\n");
}

TEST_F(ChosenVersionsTest, ADeclaredMajorVersionAboveTheCurrentOneWarns) {
    add("api", "1.4.0");
    add("web", "2.0.0", {}, {{"api", "2"}});

    EXPECT_EQ(run({"web"}).err,
              "notch: web: no releasable commits since web@2.0.0\n"
              "notch: warning: web uses api 2, but api is at 1.4.0; once web works with it, set api = \"1\" in its [project.uses]\n");
}

TEST_F(ChosenVersionsTest, EachKindOfNoticeComesInTheOrderOfTheSpec) {
    add("web", "1.0.0", {{"types", "1.1.0"}}, {{"auth", "2"}, {"core", "3"}});
    add("api", "1.4.0", {{"core", "1.0.0"}}, {{"types", "2"}});
    add("types", "1.2.0");
    add("core", "1.0.0");
    add("auth", "1.0.0");
    commit("core", "fix: a");

    EXPECT_EQ(run({"api", "types"}).err,
              "notch: api: no releasable commits since api@1.4.0\n"
              "notch: types: no releasable commits since types@1.2.0\n"
              "notch: core is bundled by api and has something to release; run: notch version core\n"
              "notch: web still bundles types 1.1.0; run: notch version web\n"
              "notch: warning: api uses types 2, but types is at 1.2.0; once api works with it, set types = \"1\" in its [project.uses]\n");
    EXPECT_EQ(run({"web"}).err,
              "notch: web: bundles types 1.1.0 -> 1.2.0\n"
              "notch: warning: web uses auth 2, but auth is at 1.0.0; once web works with it, set auth = \"1\" in its [project.uses]\n"
              "notch: warning: web uses core 3, but core is at 1.0.0; once web works with it, set core = \"1\" in its [project.uses]\n");
}

// Git failures

TEST_F(ChosenVersionsTest, AnUnchosenBundledProjectOutsideARepositoryLeavesItsNoticeOut) {
    const TempDir elsewhere;
    addAt(elsewhere.path(), "types", "1.3.0");
    add("api", "1.4.0", {{"types", "1.2.0"}});

    const Result result = run({"api"});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.versions, Lines{"api 1.5.0 (types 1.2.0 -> 1.3.0)"});
    EXPECT_EQ(result.err, "notch: api: bundles types 1.2.0 -> 1.3.0\n");
}

TEST_F(ChosenVersionsTest, AnUnchosenBundledProjectWithoutCommitsLeavesItsNoticeOut) {
    const TestRepository empty;
    addAt(empty.dir().path(), "types", "1.2.0");
    add("api", "1.4.0", {{"types", "1.2.0"}});

    const Result result = run({"api"});

    EXPECT_EQ(result.exit_code, kExitNothingToRelease);
    EXPECT_EQ(result.err, "notch: api: no releasable commits since api@1.4.0\n");
}

TEST_F(ChosenVersionsTest, AFailingChosenProjectKeepsItsPlaceAndEndsTheRunWithoutNotices) {
    const TempDir elsewhere;
    add("api", "1.4.0", {{"types", "1.2.0"}});
    addAt(elsewhere.path(), "types", "1.3.0");
    add("web", "2.0.0", {}, {{"types", "9"}});
    add("sdk", "1.0.0", {{"types", "1.0.0"}});

    const Result result = run({"api", "types", "web"});

    EXPECT_EQ(result.exit_code, kExitGit);
    EXPECT_EQ(result.versions, Lines{});
    EXPECT_EQ(result.err,
              "notch: api: bundles types 1.2.0 -> 1.3.0\n"
              "notch: types: " +
                      gitFailure("types") +
                      "\n"
                      "notch: web: no releasable commits since web@2.0.0\n");
}

TEST_F(ChosenVersionsTest, AFailingChosenProjectInPlainStyleHasNoName) {
    const TestRepository empty;
    addAt(empty.dir().path(), "types", "1.3.0");

    const Result result = run({"types"}, MessageStyle::kPlain);

    EXPECT_EQ(result.exit_code, kExitGit);
    EXPECT_EQ(result.err, "notch: " + gitFailure("types") + "\n");
}

}  // namespace
}  // namespace notch
