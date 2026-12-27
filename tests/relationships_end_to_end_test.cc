// End-to-end tests of the relationships between Projects, project.bundles and
// project.uses, through run, on real folders and repositories.

#include <algorithm>
#include <filesystem>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "git_test_support.h"
#include "notch/cli.h"
#include "notch/files.h"
#include "notch/project.h"
#include "notch/version_command.h"
#include "test_support.h"

namespace notch {
namespace {

using Args = std::vector<std::string_view>;

constexpr std::string_view kBundlesTypes = "\n[project.bundles]\ntypes = \"1.2.0\"\n";
constexpr std::string_view kUsesApi = "\n[project.uses]\napi = \"1\"\n";

// A pre-commit hook that rejects every commit.
constexpr std::string_view kRejectingHook = "#!/bin/sh\necho 'rejected by hook' >&2\nexit 1\n";

struct Result {
    int exit_code;
    std::string out;
    std::string err;
};

// Runs notch with args, started in folder.
Result runIn(const std::filesystem::path &folder, const Args &args) {
    const ScopedCurrentPath current(folder);
    std::ostringstream out;
    std::ostringstream err;
    const int exit_code = run(args, out, err);

    return {exit_code, out.str(), err.str()};
}

std::string hash7(const std::string &hash) {
    return hash.substr(0, 7);
}

// The start of a Project file with the Tag pattern <name>@{version}.
std::string projectTable(const std::string &name, const std::string &version) {
    return "[project]\nname = \"" + name + "\"\nversion = \"" + version + "\"\ntag = \"" + name + "@{version}\"\n";
}

// The warning that web, which declares major Version 1, gives about api.
std::string warningAboutApi(const std::string &version, const std::string &major) {
    return "notch: warning: web uses api 1, but api is at " + version + "; once web works with it, set api = \"" + major +
           "\" in its [project.uses]\n";
}

// Each test gets an empty folder outside any repository, which is the Workspace
// root. Tests create repositories in it: one in the root itself for Projects
// that share it, or one in each of several subfolders.
class RelationshipsEndToEndTest : public testing::Test {
protected:
    RelationshipsEndToEndTest()
        : today_(localDate()) {}

    const std::filesystem::path &root() const { return work_.path(); }

    // folder inside the Workspace root, as notch prints it.
    std::string pathOf(const std::filesystem::path &folder) const { return (root() / folder).make_preferred().string(); }

    // Runs notch in the Workspace root.
    Result notch(const Args &args) const { return runIn(root(), args); }

    void writeWorkspace(const std::string &members) const {
        work_.write("notch-workspace.toml", "[workspace]\nmembers = [" + members + "]\n");
    }

    // Runs git in folder and returns its stdout. Throws when it fails.
    std::string git(const std::filesystem::path &folder, std::vector<std::string> args) const {
        args.insert(args.begin(), {"-C", (root() / folder).string()});
        return git_.git(args);
    }

    // The hash that revision names in the repository of folder.
    std::string hashOf(const std::filesystem::path &folder, const std::string &revision) const {
        std::string hash = git(folder, {"rev-parse", revision});
        while (hash.ends_with('\n')) {
            hash.pop_back();
        }

        return hash;
    }

    // Creates a repository in folder; "" is the Workspace root.
    void addRepository(const std::filesystem::path &folder) {
        work_.mkdir(folder);
        git(folder, {"init", "--quiet", "-b", "main"});
        git(folder, {"config", "user.name", "Test"});
        git(folder, {"config", "user.email", "test@example.com"});
        repositories_.push_back(folder);
    }

    // Adds a line to file.txt in folder and commits it with everything already
    // staged in its repository. Returns the full hash.
    std::string commit(const std::string &message, const std::filesystem::path &folder) const {
        const std::filesystem::path file = root() / folder / "file.txt";
        const std::string before = std::filesystem::exists(file) ? readFile(file) : "";
        work_.write(folder / "file.txt", before + "change\n");
        git(folder, {"add", "--", "file.txt"});
        git(folder, {"commit", "--quiet", "-m", message});

        return hashOf(folder, "HEAD");
    }

    // Commits text as the Project file in folder, which asks for no Bump, and puts
    // tag on that commit.
    void addProjectFile(const std::filesystem::path &folder, std::string_view text, const std::string &tag) const {
        work_.write(folder / "notch.toml", text);
        git(folder, {"add", "--", "notch.toml"});
        commit("chore: add a project", folder);
        git(folder, {"tag", tag});
    }

    // Adds the Project called as the last part of folder, whose Project file ends
    // with relationships, and tags its Version.
    void addProject(const std::filesystem::path &folder, const std::string &version, std::string_view relationships = "") const {
        const std::string name = folder.filename().string();
        addProjectFile(folder, projectTable(name, version) + std::string(relationships), name + "@" + version);
    }

    // Adds types 1.2.0 and api 1.4.0, which bundles it, in one repository.
    void addTypesAndApi() {
        writeWorkspace(R"("types", "api")");
        addRepository("");
        addProject("types", "1.2.0");
        addProject("api", "1.4.0", kBundlesTypes);
    }

    // Adds api 1.4.0 and web 2.0.0, which uses its major Version 1, in one
    // repository, next to the unrelated docs 0.1.0.
    void addApiAndWeb() {
        writeWorkspace(R"("api", "web", "docs")");
        addRepository("");
        addProject("api", "1.4.0");
        addProject("web", "2.0.0", kUsesApi);
        addProject("docs", "0.1.0");
    }

    // Adds types 1.2.0, api 1.4.0 and sdk 3.0.0 in one repository, each bundled by
    // the next.
    void addChain() {
        addTypesAndApi();
        writeWorkspace(R"("types", "api", "sdk")");
        addProject("sdk", "3.0.0", "\n[project.bundles]\napi = \"1.4.0\"\n");
    }

    // Undoes what notch wrote in the repository in the Workspace root.
    void discardChanges() const {
        git("", {"checkout", "--quiet", "--", "."});
        git("", {"clean", "--quiet", "--force", "--", "*CHANGELOG.md"});
    }

    void addRejectingHook(const std::filesystem::path &repository) const {
        const std::filesystem::path hook = work_.write(repository / ".git/hooks/pre-commit", kRejectingHook);
        std::filesystem::permissions(hook, std::filesystem::perms::owner_exec, std::filesystem::perm_options::add);
    }

    // The tags on HEAD's commit, one per line.
    std::string tagsOnHead(const std::filesystem::path &folder) const { return git(folder, {"tag", "--points-at", "HEAD"}); }

    // What a run can change in folder: every file outside .git, and the refs and
    // index of the repositories in it.
    std::string snapshot(const std::filesystem::path &folder = "") const {
        std::vector<std::filesystem::path> files;
        std::filesystem::recursive_directory_iterator entry(root() / folder);
        for (; entry != std::filesystem::recursive_directory_iterator(); ++entry) {
            if (entry->path().filename() == ".git") {
                entry.disable_recursion_pending();
            } else if (entry->is_regular_file()) {
                files.push_back(entry->path());
            }
        }
        std::ranges::sort(files);

        std::string text;
        for (const std::filesystem::path &file : files) {
            text += file.string() + ":\n" + readFile(file);
        }
        for (const std::filesystem::path &repository : repositories_) {
            if (!folder.empty() && repository != folder) continue;

            text += git(repository, {"for-each-ref", "--format=%(refname) %(objectname)"}) + git(repository, {"ls-files", "--stage"});
        }

        return text;
    }

    std::string projectFileIn(const std::filesystem::path &folder) const { return readFile(root() / folder / "notch.toml"); }

    std::string versionIn(const std::filesystem::path &folder) const { return loadProject(root() / folder / "notch.toml").version; }

    // The Version that the Project in folder records for the first Project it bundles.
    std::string recordedIn(const std::filesystem::path &folder) const {
        return loadProject(root() / folder / "notch.toml").bundles.at(0).version;
    }

    std::string changelogIn(const std::filesystem::path &folder) const { return readFile(root() / folder / "CHANGELOG.md"); }

    bool hasChangelog(const std::filesystem::path &folder) const {
        return std::filesystem::exists(root() / folder / "CHANGELOG.md");
    }

    // The first lines of the Changelog section of version in text, dated today.
    // When midnight passed since the test began, text decides which of the two
    // days it is.
    std::string sectionHeading(const std::string &text, const std::string &version) const {
        const std::string date = text.find("(" + today_ + ")") != std::string::npos ? today_ : localDate();
        return "## " + version + " (" + date + ")\n\n";
    }

    // Its folder is not used, but it isolates every git call from the machine's
    // configuration.
    TestRepository git_;
    TempDir work_;

private:
    std::string today_;
    std::vector<std::filesystem::path> repositories_;
};

// Project files

TEST_F(RelationshipsEndToEndTest, EveryWayToWriteTheTablesGivesTheSameReports) {
    writeWorkspace(R"("types", "api", "auth", "admin")");
    work_.write("types/notch.toml", projectTable("types", "1.2.0"));
    work_.write("api/notch.toml", projectTable("api", "1.4.0"));
    work_.write("auth/notch.toml", projectTable("auth", "3.1.0"));
    const std::string admin = projectTable("admin", "0.3.0");

    for (const std::string relationships : {
                 "[project.bundles]\ntypes = \"1.2.0\"\n[project.uses]\nauth = \"3\"\napi = \"1\"\n",
                 "bundles = { types = \"1.2.0\" }\nuses = { auth = \"3\", api = \"1\" }\n",
                 "bundles.types = \"1.2.0\"\nuses.auth = \"3\"\nuses.api = \"1\"\n",
         }) {
        SCOPED_TRACE(relationships);
        work_.write("admin/notch.toml", admin + relationships);

        const Result project = runIn(root() / "admin", {"project"});
        const Result workspace = notch({"workspace"});

        EXPECT_EQ(project.exit_code, kExitOk) << project.err;
        EXPECT_NE(project.out.find("\nbundles: types 1.2.0\nuses: api 1, auth 3\n"), std::string::npos) << project.out;
        EXPECT_EQ(workspace.exit_code, kExitOk) << workspace.err;
        EXPECT_NE(workspace.out.find("\n  types  1.2.0  types\n"), std::string::npos) << workspace.out;
        EXPECT_NE(workspace.out.find("\n  admin  0.3.0  admin  (bundles types 1.2.0; uses api 1, auth 3)\n"), std::string::npos) << workspace.out;
    }
}

TEST_F(RelationshipsEndToEndTest, EveryProblemInTheTablesOfAProjectIsReportedAtItsPosition) {
    const std::string file = work_.write("notch.toml",
                                         "[project]\n"
                                         "name = \"api\"\n"
                                         "version = \"1.4.0\"\n"
                                         "[project.bundles]\n"
                                         "api = \"1.4.0\"\n"
                                         "auth = \"1.2\"\n"
                                         "types.x = \"1\"\n"
                                         "[project.uses]\n"
                                         "Web = \"1\"\n"
                                         "auth = \"^1\"\n")
                                     .string();

    const Result result = notch({"project"});

    EXPECT_EQ(result.exit_code, kExitProject);
    EXPECT_EQ(result.out, "");

    const std::vector<std::string> expected = {
            ":5:1: project 'api' cannot bundle itself",
            ":6:8: invalid version '1.2': expected a SemVer version such as 1.2.0",
            ":7:1: types must be a string",
            ":9:1: invalid project name 'Web': ",
            ":10:1: project 'auth' is in both bundles and uses",
            ":10:8: invalid major version '^1': expected a number such as 2",
    };
    std::istringstream lines(result.err);
    std::string line;
    for (const std::string &start : expected) {
        ASSERT_TRUE(std::getline(lines, line)) << result.err;
        EXPECT_TRUE(line.starts_with(file + start)) << line;
    }
    EXPECT_FALSE(std::getline(lines, line)) << line;
}

TEST_F(RelationshipsEndToEndTest, UnknownNamesAndBundleCyclesStopEveryCommandThatReadsTheWorkspace) {
    writeWorkspace(R"("types", "api")");
    const std::string types = work_.write("types/notch.toml", projectTable("types", "1.2.0") + "[project.uses]\nweb = \"1\"\n").string();
    const std::string api = work_.write("api/notch.toml", projectTable("api", "1.4.0") + "[project.bundles]\ntpyes = \"1.2.0\"\n").string();
    const std::string unknown = types + ":6:1: uses names unknown project 'web'\n" + api + ":6:1: bundles names unknown project 'tpyes'\n";

    for (const Args &args : {Args{"workspace"}, Args{"version", "--all"}, Args{"version", "api"}}) {
        const Result result = notch(args);

        EXPECT_EQ(result.exit_code, kExitProject);
        EXPECT_EQ(result.out, "");
        EXPECT_EQ(result.err, unknown);
    }

    work_.write("types/notch.toml", projectTable("types", "1.2.0") + "[project.bundles]\napi = \"1.4.0\"\n");
    work_.write("api/notch.toml", projectTable("api", "1.4.0") + "[project.bundles]\ntypes = \"1.2.0\"\n");

    const Result cycle = notch({"version", "--all"});

    EXPECT_EQ(cycle.exit_code, kExitProject);
    EXPECT_EQ(cycle.err, api + ":6:1: bundle cycle: api -> types -> api\n");
}

// Bundles

TEST_F(RelationshipsEndToEndTest, TheExampleOfTheSpec) {
    writeWorkspace(R"("types", "api", "web")");
    addRepository("");
    addProject("types", "1.2.0");
    addProject("api", "1.4.0", kBundlesTypes);
    addProject("web", "2.0.0", kUsesApi);
    commit("feat: add a type", "types");
    const std::string web = projectFileIn("web");

    const Result result = notch({"version", "--all"});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.err,
              "notch: api: bundles types 1.2.0 -> 1.3.0\n"
              "notch: web: no releasable commits since web@2.0.0\n");
    EXPECT_EQ(result.out, "types: 1.2.0 -> 1.3.0\napi: 1.4.0 -> 1.5.0\n");
    EXPECT_EQ(projectFileIn("api"), projectTable("api", "1.5.0") + "\n[project.bundles]\ntypes = \"1.3.0\"\n");
    EXPECT_EQ(projectFileIn("web"), web);
}

TEST_F(RelationshipsEndToEndTest, ABundlerWithoutCommitsGetsTheLevelOfItsBundledProject) {
    addTypesAndApi();

    for (const auto &[message, types, api] : {
                 std::tuple{"docs: a", "1.2.0", "1.4.0"},
                 {"fix: b", "1.2.1", "1.4.1"},
                 {"feat: c", "1.3.0", "1.5.0"},
                 {"feat!: d", "2.0.0", "2.0.0"},
         }) {
        SCOPED_TRACE(message);
        commit(message, "types");

        const Result result = notch({"version", "--all"});

        EXPECT_EQ(result.exit_code, types == std::string("1.2.0") ? kExitNothingToRelease : kExitOk) << result.err;
        EXPECT_EQ(versionIn("types"), types);
        EXPECT_EQ(versionIn("api"), api);
        EXPECT_EQ(recordedIn("api"), types);
        discardChanges();
    }
}

TEST_F(RelationshipsEndToEndTest, TheHighestLevelOfOwnCommitsAndBundledProjectsWins) {
    addTypesAndApi();
    commit("fix: a", "types");
    commit("feat: b", "api");
    const Result own_commit = notch({"version", "--all", "--release"});
    commit("feat: c", "types");
    commit("fix: d", "api");
    const Result bundled = notch({"version", "--all", "--release"});

    EXPECT_TRUE(own_commit.out.starts_with("types: 1.2.0 -> 1.2.1\napi: 1.4.0 -> 1.5.0\n")) << own_commit.err;
    EXPECT_TRUE(bundled.out.starts_with("types: 1.2.1 -> 1.3.0\napi: 1.5.0 -> 1.6.0\n")) << bundled.err;
}

TEST_F(RelationshipsEndToEndTest, ABumpTravelsThroughAChainWhateverTheMemberOrder) {
    addChain();
    commit("feat: a", "types");
    std::vector<std::string> order = {"api", "sdk", "types"};

    do {
        const std::string members = "\"" + order[0] + "\", \"" + order[1] + "\", \"" + order[2] + "\"";
        SCOPED_TRACE(members);
        writeWorkspace(members);
        std::string out;
        std::string err;
        for (const std::string &name : order) {
            if (name == "types") {
                out += "types: 1.2.0 -> 1.3.0\n";
            } else if (name == "api") {
                out += "api: 1.4.0 -> 1.5.0\n";
                err += "notch: api: bundles types 1.2.0 -> 1.3.0\n";
            } else {
                out += "sdk: 3.0.0 -> 3.1.0\n";
                err += "notch: sdk: bundles api 1.4.0 -> 1.5.0\n";
            }
        }

        const Result result = notch({"version", "--all"});

        EXPECT_EQ(result.exit_code, kExitOk);
        EXPECT_EQ(result.out, out);
        EXPECT_EQ(result.err, err);
        EXPECT_EQ(recordedIn("api"), "1.3.0");
        EXPECT_EQ(recordedIn("sdk"), "1.5.0");
        discardChanges();
    } while (std::ranges::next_permutation(order).found);
}

TEST_F(RelationshipsEndToEndTest, ABundlerCatchesUpOnceAfterItsBundledProjectWasReleasedTwice) {
    for (const bool own_repository : {false, true}) {
        SCOPED_TRACE(own_repository);
        const std::string first = own_repository ? "one" : "shared";
        const std::string second = own_repository ? "two" : "shared";
        addRepository(first);
        if (own_repository) {
            addRepository(second);
        }
        writeWorkspace("\"" + first + "/types\", \"" + second + "/api\"");
        addProject(first + "/types", "1.2.0");
        addProject(second + "/api", "1.4.0", kBundlesTypes);
        commit("fix: a", first + "/types");
        const Result patch = notch({"version", "types", "--release"});
        commit("feat: b", first + "/types");
        const Result minor = notch({"version", "types", "--release"});
        EXPECT_TRUE(patch.out.starts_with("types: 1.2.0 -> 1.2.1\n")) << patch.err;
        EXPECT_TRUE(minor.out.starts_with("types: 1.2.1 -> 1.3.0\n")) << minor.err;

        const Result result = notch({"version", "--all"});

        EXPECT_EQ(result.exit_code, kExitOk);
        EXPECT_EQ(result.out, "api: 1.4.0 -> 1.5.0\n");
        EXPECT_EQ(result.err, "notch: types: no releasable commits since types@1.3.0\nnotch: api: bundles types 1.2.0 -> 1.3.0\n");
        EXPECT_EQ(recordedIn(second + "/api"), "1.3.0");
    }
}

TEST_F(RelationshipsEndToEndTest, OnlyTheVersionAndTheRaisedRecordedVersionsChangeInTheProjectFile) {
    writeWorkspace(R"("types", "core", "auth", "api")");
    addRepository("");
    addProject("types", "1.2.0");
    addProject("core", "1.2.0");
    addProject("auth", "1.2.0");
    const auto text = [](const std::string &version, const std::string &types) {
        return "# caf\xC3\xA9 1.2.0\r\n"
               "[project.bundles]\r\n"
               "  types=" +
               types +
               "   # types = \"1.2.0\"\r\n"
               "core   = '1.2.0'\r\n"
               "\r\n"
               "[project]\r\n"
               "name = \"api\"\r\n"
               "version\t=  " +
               version +
               " # \xC3\xA9 1.4.0\r\n"
               "tag = \"api@{version}\"\r\n"
               "uses = { auth = \"1\" }  # stays\r\n"
               "[targets.build]\r\n"
               "command = \"echo 1.2.0 1.4.0\"";
    };
    addProjectFile("api", text("\"1.4.0\"", "\"1.2.0\""), "api@1.4.0");
    commit("feat: a", "types");

    const Result result = notch({"version", "--all"});

    EXPECT_EQ(result.exit_code, kExitOk) << result.err;
    EXPECT_EQ(projectFileIn("api"), text("\"1.5.0\"", "\"1.3.0\""));
}

TEST_F(RelationshipsEndToEndTest, TheBundledProjectsGroupEndsTheSectionAndIsAloneWithoutCommits) {
    addTypesAndApi();
    commit("feat: a", "types");

    const Result without_commits = notch({"version", "--all"});
    const std::string alone = changelogIn("api");
    discardChanges();
    const std::string fix = commit("fix: b", "api");
    const std::string docs = commit("docs: c", "api");
    const Result with_commits = notch({"version", "--all"});
    const std::string last = changelogIn("api");

    const std::string group = "### Bundled projects\n\n- types 1.2.0 -> 1.3.0\n\n";
    EXPECT_EQ(without_commits.exit_code, kExitOk);
    EXPECT_EQ(alone, "# Changelog\n\n" + sectionHeading(alone, "1.5.0") + group);
    EXPECT_EQ(with_commits.exit_code, kExitOk);
    EXPECT_EQ(last, "# Changelog\n\n" + sectionHeading(last, "1.5.0") + "### Bug fixes\n\n- b (" + hash7(fix) +
                            ")\n\n### Documentation\n\n- c (" + hash7(docs) + ")\n\n" + group);
}

TEST_F(RelationshipsEndToEndTest, OnlyRaisedProjectsAreInTheGroupAndTheFileByName) {
    writeWorkspace(R"("types", "same", "log", "ahead", "api")");
    addRepository("");
    for (const char *name : {"types", "same", "log", "ahead"}) {
        addProject(name, "1.2.0");
    }
    addProject("api", "1.4.0", "\n[project.bundles]\ntypes = \"1.2.0\"\nsame = \"1.2.0\"\nlog = \"1.2.0\"\nahead = \"1.9.0\"\n");
    commit("feat: a", "types");
    commit("fix: b", "log");

    const Result result = notch({"version", "types", "log", "api"});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.err,
              "notch: api: warning: records ahead 1.9.0, but ahead is at 1.2.0\n"
              "notch: api: bundles log 1.2.0 -> 1.2.1\n"
              "notch: api: bundles types 1.2.0 -> 1.3.0\n");
    const std::string changelog = changelogIn("api");
    EXPECT_EQ(changelog, "# Changelog\n\n" + sectionHeading(changelog, "1.5.0") +
                                 "### Bundled projects\n\n- log 1.2.0 -> 1.2.1\n- types 1.2.0 -> 1.3.0\n\n");
    EXPECT_EQ(projectFileIn("api"), projectTable("api", "1.5.0") +
                                            "\n[project.bundles]\ntypes = \"1.3.0\"\nsame = \"1.2.0\"\nlog = \"1.2.1\"\nahead = \"1.9.0\"\n");
}

TEST_F(RelationshipsEndToEndTest, ARecordedVersionThatIsAheadWarnsAndStays) {
    writeWorkspace(R"("types", "api")");
    addRepository("");
    addProject("types", "1.2.0");
    addProject("api", "1.4.0", "\n[project.bundles]\ntypes = \"1.3.0\"\n");
    const std::string before = snapshot();
    const std::string warning = "notch: api: warning: records types 1.3.0, but types is at 1.2.0\n";

    const Result nothing = notch({"version", "api"});

    EXPECT_EQ(nothing.exit_code, kExitNothingToRelease);
    EXPECT_EQ(nothing.err, warning + "notch: api: no releasable commits since api@1.4.0\n");
    EXPECT_EQ(snapshot(), before);

    commit("fix: a", "api");
    const Result own_commit = notch({"version", "api"});

    EXPECT_EQ(own_commit.exit_code, kExitOk);
    EXPECT_EQ(own_commit.out, "api: 1.4.0 -> 1.4.1\n");
    EXPECT_EQ(own_commit.err, warning);
    EXPECT_EQ(recordedIn("api"), "1.3.0");
    EXPECT_EQ(changelogIn("api").find("Bundled projects"), std::string::npos);
}

TEST_F(RelationshipsEndToEndTest, ADryRunPrintsTheLinesOfARealRunAndChangesNothing) {
    writeWorkspace(R"("types", "api", "web", "sdk")");
    addRepository("");
    addProject("types", "1.2.0");
    addProject("api", "1.4.0", kBundlesTypes);
    addProject("web", "2.0.0", "\n[project.uses]\napi = \"3\"\n");
    addProject("sdk", "3.0.0", "\n[project.bundles]\napi = \"1.4.0\"\n");
    commit("feat: a", "types");
    const std::string before = snapshot();

    const Result dry_run = notch({"version", "types", "api", "--dry-run"});

    EXPECT_EQ(dry_run.exit_code, kExitOk);
    EXPECT_EQ(snapshot(), before);
    EXPECT_EQ(dry_run.err,
              "notch: api: bundles types 1.2.0 -> 1.3.0\n"
              "notch: sdk still bundles api 1.4.0; run: notch version sdk\n"
              "notch: warning: web uses api 3, but api is at 1.5.0; once web works with it, set api = \"1\" in its [project.uses]\n");
    EXPECT_TRUE(dry_run.out.ends_with("api: 1.4.0 -> 1.5.0\n\n" + sectionHeading(dry_run.out, "1.5.0") +
                                      "### Bundled projects\n\n- types 1.2.0 -> 1.3.0\n\n"))
            << dry_run.out;

    const Result real = notch({"version", "types", "api"});

    EXPECT_EQ(real.exit_code, kExitOk);
    EXPECT_EQ(real.err, dry_run.err);
}

// Uses

TEST_F(RelationshipsEndToEndTest, AMinorOrPatchVersionOfAUsedProjectChangesNothing) {
    addApiAndWeb();

    for (const char *message : {"fix: a", "feat: b"}) {
        SCOPED_TRACE(message);
        commit(message, "api");

        const Result result = notch({"version", "--all"});

        EXPECT_EQ(result.exit_code, kExitOk);
        EXPECT_EQ(result.err, "notch: web: no releasable commits since web@2.0.0\nnotch: docs: no releasable commits since docs@0.1.0\n");
        EXPECT_EQ(versionIn("web"), "2.0.0");
        discardChanges();
    }
}

TEST_F(RelationshipsEndToEndTest, ANewMajorVersionOfAUsedProjectWarnsUntilItIsDeclared) {
    addApiAndWeb();
    commit("feat!: a", "api");
    const std::string web = projectFileIn("web");
    const std::string warning = warningAboutApi("2.0.0", "2");

    const Result released = notch({"version", "--all", "--release"});

    EXPECT_EQ(released.exit_code, kExitOk);
    EXPECT_EQ(released.err, "notch: web: no releasable commits since web@2.0.0\nnotch: docs: no releasable commits since docs@0.1.0\n" + warning);
    EXPECT_EQ(projectFileIn("web"), web);
    EXPECT_FALSE(hasChangelog("web"));

    const Result api = notch({"version", "api"});
    const Result named_web = notch({"version", "web"});
    const Result plain_web = runIn(root() / "web", {"version"});
    const Result neither = notch({"version", "docs"});

    EXPECT_EQ(api.exit_code, kExitNothingToRelease);
    EXPECT_EQ(api.err, "notch: api: no releasable commits since api@2.0.0\n" + warning);
    EXPECT_EQ(named_web.exit_code, kExitNothingToRelease);
    EXPECT_EQ(named_web.err, "notch: web: no releasable commits since web@2.0.0\n" + warning);
    EXPECT_EQ(plain_web.exit_code, kExitNothingToRelease);
    EXPECT_EQ(plain_web.err, "notch: no releasable commits since web@2.0.0\n" + warning);
    EXPECT_EQ(neither.exit_code, kExitNothingToRelease);
    EXPECT_EQ(neither.err, "notch: docs: no releasable commits since docs@0.1.0\n");

    work_.write("web/notch.toml", projectTable("web", "2.0.0") + "\n[project.uses]\napi = \"2\"\n");
    const Result declared = notch({"version", "web"});

    EXPECT_EQ(declared.err, "notch: web: no releasable commits since web@2.0.0\n");
}

TEST_F(RelationshipsEndToEndTest, ADeclaredMajorVersionAboveTheCurrentOneWarns) {
    addApiAndWeb();
    work_.write("web/notch.toml", projectTable("web", "2.0.0") + "\n[project.uses]\napi = \"2\"\n");

    const Result result = notch({"version", "web"});

    EXPECT_EQ(result.exit_code, kExitNothingToRelease);
    EXPECT_EQ(result.err,
              "notch: web: no releasable commits since web@2.0.0\n"
              "notch: warning: web uses api 2, but api is at 1.4.0; once web works with it, set api = \"1\" in its [project.uses]\n");
}

// Chosen Projects

TEST_F(RelationshipsEndToEndTest, ABundlerThatWasNotNamedIsLeftBehindWithANotice) {
    addTypesAndApi();
    commit("feat: a", "types");
    const std::string api = projectFileIn("api");

    const Result types = notch({"version", "types"});

    EXPECT_EQ(types.exit_code, kExitOk);
    EXPECT_EQ(types.out, "types: 1.2.0 -> 1.3.0\n");
    EXPECT_EQ(types.err, "notch: api still bundles types 1.2.0; run: notch version api\n");
    EXPECT_EQ(projectFileIn("api"), api);
    EXPECT_FALSE(hasChangelog("api"));

    discardChanges();
    const Result both = notch({"version", "types", "api"});

    EXPECT_EQ(both.out, "types: 1.2.0 -> 1.3.0\napi: 1.4.0 -> 1.5.0\n");
    EXPECT_EQ(both.err, "notch: api: bundles types 1.2.0 -> 1.3.0\n");
}

TEST_F(RelationshipsEndToEndTest, ABundledProjectThatWasNotNamedIsLeftAloneWithANotice) {
    addChain();
    commit("feat: a", "types");
    commit("fix: b", "api");
    const std::string types = projectFileIn("types");

    const Result api = notch({"version", "api"});

    EXPECT_EQ(api.exit_code, kExitOk);
    EXPECT_EQ(api.out, "api: 1.4.0 -> 1.4.1\n");
    EXPECT_EQ(api.err,
              "notch: types is bundled by api and has something to release; run: notch version types\n"
              "notch: sdk still bundles api 1.4.0; run: notch version sdk\n");
    EXPECT_EQ(projectFileIn("types"), types);
    EXPECT_FALSE(hasChangelog("types"));
    EXPECT_EQ(recordedIn("api"), "1.2.0");
}

TEST_F(RelationshipsEndToEndTest, AWaitingProjectIsNamedThroughAChain) {
    addChain();
    commit("feat: a", "types");
    const std::string before = snapshot();

    const Result sdk = notch({"version", "sdk"});

    EXPECT_EQ(sdk.exit_code, kExitNothingToRelease);
    EXPECT_EQ(sdk.err,
              "notch: sdk: no releasable commits since sdk@3.0.0\n"
              "notch: types is bundled by sdk and has something to release; run: notch version types\n");
    EXPECT_EQ(snapshot(), before);
}

// One Project

TEST_F(RelationshipsEndToEndTest, PlainVersionGivesWhatAWorkspaceRunThatNamesTheProjectGives) {
    addTypesAndApi();
    commit("feat: a", "types");
    ASSERT_EQ(notch({"version", "types", "--release"}).exit_code, kExitOk);

    const Result named = notch({"version", "api"});
    const std::string named_files = snapshot();
    discardChanges();
    const Result plain = runIn(root() / "api", {"version"});

    EXPECT_EQ(named.exit_code, kExitOk);
    EXPECT_EQ(named.out, "api: 1.4.0 -> 1.5.0\n");
    EXPECT_EQ(named.err, "notch: api: bundles types 1.2.0 -> 1.3.0\n");
    EXPECT_EQ(plain.exit_code, kExitOk);
    EXPECT_EQ(plain.out, "1.4.0 -> 1.5.0\n");
    EXPECT_EQ(plain.err, "notch: bundles types 1.2.0 -> 1.3.0\n");
    EXPECT_EQ(snapshot(), named_files);
    EXPECT_EQ(recordedIn("api"), "1.3.0");
}

TEST_F(RelationshipsEndToEndTest, PlainReleaseCommitsTheRecordedVersion) {
    addTypesAndApi();
    commit("feat: a", "types");
    ASSERT_EQ(notch({"version", "types", "--release"}).exit_code, kExitOk);

    const Result released = runIn(root() / "api", {"version", "--release"});
    const Result again = runIn(root() / "api", {"version", "--release"});

    EXPECT_EQ(released.exit_code, kExitOk) << released.err;
    EXPECT_EQ(git("", {"show", "HEAD:api/notch.toml"}), projectTable("api", "1.5.0") + "\n[project.bundles]\ntypes = \"1.3.0\"\n");
    EXPECT_EQ(tagsOnHead(""), "api@1.5.0\n");
    EXPECT_EQ(again.exit_code, kExitNothingToRelease);
    EXPECT_EQ(again.err, "notch: no releasable commits since api@1.5.0\n");
}

TEST_F(RelationshipsEndToEndTest, WithoutAWorkspaceFileOnlyOwnCommitsCount) {
    addTypesAndApi();
    commit("feat: a", "types");
    ASSERT_EQ(notch({"version", "types", "--release"}).exit_code, kExitOk);
    std::filesystem::remove(root() / "notch-workspace.toml");
    const std::string warning = "notch: warning: no notch-workspace.toml found in " + pathOf("api") +
                                " or its parents; not checking bundled and used projects\n";

    const Result nothing = runIn(root() / "api", {"version"});
    commit("fix: b", "api");
    const Result own_commit = runIn(root() / "api", {"version"});

    EXPECT_EQ(nothing.exit_code, kExitNothingToRelease);
    EXPECT_EQ(nothing.err, warning + "notch: no releasable commits since api@1.4.0\n");
    EXPECT_EQ(own_commit.exit_code, kExitOk);
    EXPECT_EQ(own_commit.out, "1.4.0 -> 1.4.1\n");
    EXPECT_EQ(own_commit.err, warning);
    EXPECT_EQ(recordedIn("api"), "1.2.0");
}

// Releases

TEST_F(RelationshipsEndToEndTest, TypesAndApiInOneRepositoryAreReleasedInOneCommitAndOnlyOnce) {
    addTypesAndApi();
    const std::string last = commit("feat: a", "types");

    const Result released = notch({"version", "--all", "--release"});

    EXPECT_EQ(released.exit_code, kExitOk) << released.err;
    EXPECT_EQ(released.out, "types: 1.2.0 -> 1.3.0\napi: 1.4.0 -> 1.5.0\ncommitted " + hash7(hashOf("", "HEAD")) +
                                    " chore(release): 2 projects\ntagged types@1.3.0\ntagged api@1.5.0\n");
    EXPECT_EQ(hashOf("", "HEAD^"), last);
    EXPECT_EQ(git("", {"diff-tree", "--no-commit-id", "--name-only", "--no-renames", "-r", "HEAD"}),
              "api/CHANGELOG.md\napi/notch.toml\ntypes/CHANGELOG.md\ntypes/notch.toml\n");
    EXPECT_EQ(tagsOnHead(""), "api@1.5.0\ntypes@1.3.0\n");

    const std::string after = snapshot();
    const Result again = notch({"version", "--all", "--release"});

    EXPECT_EQ(again.exit_code, kExitNothingToRelease);
    EXPECT_EQ(again.out, "");
    EXPECT_EQ(again.err, "notch: types: no releasable commits since types@1.3.0\nnotch: api: no releasable commits since api@1.5.0\n");
    EXPECT_EQ(snapshot(), after);
}

TEST_F(RelationshipsEndToEndTest, ABundledProjectInItsOwnRepositoryIsReleasedFirst) {
    writeWorkspace(R"("one/api", "two/types")");
    addRepository("one");
    addRepository("two");
    addProject("one/api", "1.4.0", kBundlesTypes);
    addProject("two/types", "1.2.0");
    commit("feat: a", "two/types");
    addRejectingHook("two");
    const std::string before = snapshot();

    const Result failed = notch({"version", "--all", "--release"});

    EXPECT_EQ(failed.exit_code, kExitGit);
    EXPECT_EQ(failed.out, "api: 1.4.0 -> 1.5.0\ntypes: 1.2.0 -> 1.3.0\n");
    EXPECT_TRUE(failed.err.ends_with("notch: not released: types, api\n")) << failed.err;
    EXPECT_EQ(snapshot(), before);

    std::filesystem::remove(root() / "two/.git/hooks/pre-commit");
    const Result released = notch({"version", "--all", "--release"});

    EXPECT_EQ(released.exit_code, kExitOk) << released.err;
    EXPECT_EQ(released.out, "api: 1.4.0 -> 1.5.0\ntypes: 1.2.0 -> 1.3.0\ncommitted " + hash7(hashOf("two", "HEAD")) +
                                    " chore(release): types@1.3.0\ntagged types@1.3.0\ncommitted " + hash7(hashOf("one", "HEAD")) +
                                    " chore(release): api@1.5.0\ntagged api@1.5.0\n");
}

TEST_F(RelationshipsEndToEndTest, RunningAgainAfterTheBundlersReleaseFailedReleasesItWithTheSameVersion) {
    writeWorkspace(R"("one/api", "two/types")");
    addRepository("one");
    addRepository("two");
    addProject("one/api", "1.4.0", kBundlesTypes);
    addProject("two/types", "1.2.0");
    commit("feat: a", "two/types");
    addRejectingHook("one");
    const std::string api_before = snapshot("one");

    const Result failed = notch({"version", "--all", "--release"});

    EXPECT_EQ(failed.exit_code, kExitGit);
    EXPECT_TRUE(failed.err.ends_with("notch: released: types@1.3.0\nnotch: not released: api\n")) << failed.err;
    EXPECT_EQ(snapshot("one"), api_before);

    std::filesystem::remove(root() / "one/.git/hooks/pre-commit");
    const Result again = notch({"version", "--all", "--release"});

    EXPECT_EQ(again.exit_code, kExitOk);
    EXPECT_EQ(again.out, "api: 1.4.0 -> 1.5.0\ncommitted " + hash7(hashOf("one", "HEAD")) +
                                 " chore(release): api@1.5.0\ntagged api@1.5.0\n");
    EXPECT_EQ(again.err, "notch: api: bundles types 1.2.0 -> 1.3.0\nnotch: types: no releasable commits since types@1.3.0\n");
    EXPECT_EQ(recordedIn("one/api"), "1.3.0");
}

TEST_F(RelationshipsEndToEndTest, RepositoriesThatBundleFromEachOtherKeepTheOrderOfTheirFirstMember) {
    addRepository("one");
    addRepository("two");
    addProject("one/api", "1.4.0", kBundlesTypes);
    addProject("one/log", "1.0.0");
    addProject("two/types", "1.2.0");
    addProject("two/net", "1.0.0", "\n[project.bundles]\nlog = \"1.0.0\"\n");
    commit("feat: a", "two/types");
    commit("feat: b", "one/log");
    const std::string one = "would commit chore(release): 2 projects\nwould tag api@1.5.0\nwould tag log@1.1.0\n";
    const std::string two = "would commit chore(release): 2 projects\nwould tag types@1.3.0\nwould tag net@1.1.0\n";

    writeWorkspace(R"("one/api", "one/log", "two/types", "two/net")");
    const Result one_first = notch({"version", "--all", "--release", "--dry-run"});
    writeWorkspace(R"("two/types", "two/net", "one/api", "one/log")");
    const Result two_first = notch({"version", "--all", "--release", "--dry-run"});
    const Result released = notch({"version", "--all", "--release"});

    EXPECT_TRUE(one_first.out.ends_with(one + two)) << one_first.out;
    EXPECT_TRUE(two_first.out.ends_with(two + one)) << two_first.out;
    EXPECT_EQ(released.exit_code, kExitOk) << released.err;
    EXPECT_LT(released.out.find("tagged types@1.3.0"), released.out.find("tagged api@1.5.0")) << released.out;
}

}  // namespace
}  // namespace notch
