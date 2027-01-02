// End-to-end tests of `notch version --json`, through run, on real folders and
// repositories: the document of a plain and a Workspace run, and what goes to
// stderr and to the files next to it.

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "notch/cli.h"
#include "notch/files.h"
#include "workspace_test_support.h"

namespace notch {
namespace {

constexpr std::string_view kEmptyDocument = "{\"projects\":[]}\n";

// text as the document holds it, when newlines are all that needs escaping.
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

// What the document says about one Project. The default is core going from 1.2.0
// to 1.3.0, not released, seen from the Workspace root.
struct ExpectedProject {
    std::string name = "core";
    std::string folder = "libs/core";
    std::string previous_version = "1.2.0";
    std::string version = "1.3.0";
    std::string bump = "minor";
    std::string tag = "core@1.3.0";
    std::string changelog = "";       // as the Changelog holds it
    std::string commits = "";         // the inside of the array
    std::string bundles = "";         // the inside of the array
    std::string release_commit = "";  // null when empty
};

// The object of project, which is tagged when it has a release commit.
std::string projectObject(const ExpectedProject &project) {
    const bool released = !project.release_commit.empty();

    return R"({"name":")" + project.name +
           R"(","folder":")" + project.folder +
           R"(","previous_version":")" + project.previous_version +
           R"(","version":")" + project.version +
           R"(","bump":")" + project.bump +
           R"(","tag":")" + project.tag +
           R"(","main":false)" +
           R"(,"changelog":")" + escapedLines(project.changelog) +
           R"(","commits":[)" + project.commits +
           R"(],"bundles":[)" + project.bundles +
           R"(],"release_commit":)" + (released ? '"' + project.release_commit + '"' : "null") +
           R"(,"tagged":)" + (released ? "true" : "false") + '}';
}

std::string documentOf(const std::vector<ExpectedProject> &projects) {
    std::string objects;
    for (const ExpectedProject &project : projects) {
        if (!objects.empty()) {
            objects += ',';
        }
        objects += projectObject(project);
    }

    return "{\"projects\":[" + objects + "]}\n";
}

// Tests of a Workspace with its Projects in one repository, in the Workspace root.
class VersionJsonEndToEndTest : public WorkspaceFolderTest {
protected:
    VersionJsonEndToEndTest() { addRepository(""); }

    // Commits the Project called as the last part of folder, with the Tag pattern
    // <name>@{version} and relationships at the end of its Project file, and tags its
    // Version.
    void addProject(const std::filesystem::path &folder, const std::string &version, const std::string &relationships = "") const {
        const std::string name = folder.filename().string();
        commitProjectFile(folder, projectFileText(name, version, name + "@{version}") + relationships);
        git("", {"tag", name + "@" + version});
    }

    // Adds docs 0.1.0, which has nothing to release, types 1.2.0 with a feat, and
    // api 1.4.0, which bundles types and has no commits of its own. api comes first in
    // Member order, though types is worked out before it. Returns the hash of the feat.
    std::string addTypesAndItsBundler() const {
        writeWorkspace(R"("api", "docs", "types")");
        addProject("docs", "0.1.0");
        addProject("types", "1.2.0");
        addProject("api", "1.4.0", "\n[project.bundles]\ntypes = \"1.2.0\"\n");

        return commit("feat: add a type", "types");
    }

    // What the document says about api and types after addTypesAndItsBundler. text is
    // any text with today's date as notch wrote it.
    std::vector<ExpectedProject> typesAndItsBundler(const std::string &feature, const std::string &text) const {
        const ExpectedProject api = {
                .name = "api",
                .folder = "api",
                .previous_version = "1.4.0",
                .version = "1.5.0",
                .tag = "api@1.5.0",
                .changelog = sectionHeading(text, "1.5.0") + "### Bundled projects\n\n- types 1.2.0 -> 1.3.0\n\n",
                .bundles = R"({"name":"types","previous_version":"1.2.0","version":"1.3.0"})"};
        const ExpectedProject types = {
                .name = "types",
                .folder = "types",
                .tag = "types@1.3.0",
                .changelog = sectionHeading(text, "1.3.0") + "### Features\n\n- add a type (" + hash7(feature) + ")\n\n",
                .commits = commitObject(feature, "feat", "add a type")};

        return {api, types};
    }

    // Undoes what notch wrote.
    void discardChanges() const {
        git("", {"checkout", "--quiet", "--", "."});
        git("", {"clean", "--quiet", "--force", "--", "*CHANGELOG.md"});
    }

    // The hash of the commit that tag points to.
    std::string taggedCommit(const std::string &tag) const { return gitLine("", {"rev-parse", tag + "^{commit}"}); }
};

// Files

TEST_F(VersionJsonEndToEndTest, APlainRunPrintsTheDocumentAndWritesTheSameFilesAsWithoutJson) {
    commitProjectFile("", projectFileText("demo", "1.2.0", "v{version}"));
    git("", {"tag", "v1.2.0"});
    const std::string feature = commit("feat: a", "");
    ASSERT_EQ(notch({"version"}).exit_code, kExitOk);
    const std::string files = snapshot();
    discardChanges();

    const Result result = notch({"version", "--json"});

    const std::string changelog = changelogIn("");
    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, documentOf({{.name = "demo",
                                       .folder = ".",
                                       .tag = "v1.3.0",
                                       .changelog = sectionHeading(changelog, "1.3.0") + "### Features\n\n- a (" + hash7(feature) + ")\n\n",
                                       .commits = commitObject(feature, "feat", "a")}}));
    EXPECT_EQ(result.err, "");
    EXPECT_EQ(snapshot(), files);
}

TEST_F(VersionJsonEndToEndTest, AWorkspaceRunListsNewVersionsInMemberOrderAndWritesTheSameFilesAsWithoutJson) {
    const std::string feature = addTypesAndItsBundler();
    ASSERT_EQ(notch({"version", "--all"}).exit_code, kExitOk);
    const std::string files = snapshot();
    discardChanges();

    const Result result = notch({"version", "--all", "--json"});

    EXPECT_EQ(result.exit_code, kExitOk);
    EXPECT_EQ(result.out, documentOf(typesAndItsBundler(feature, changelogIn("types"))));
    EXPECT_EQ(snapshot(), files);
}

TEST_F(VersionJsonEndToEndTest, NothingToReleaseGivesAnEmptyDocument) {
    writeWorkspace(R"("libs/core")");
    addProject("libs/core", "1.2.0");

    const Result plain = runIn(root() / "libs/core", {"version", "--json"});
    const Result all = notch({"version", "--all", "--json"});
    writeWorkspace("");
    const Result no_members = notch({"version", "--all", "--json"});

    for (const Result &result : {plain, all, no_members}) {
        EXPECT_EQ(result.exit_code, kExitNothingToRelease) << result.err;
        EXPECT_EQ(result.out, kEmptyDocument);
    }
}

// Command line

TEST_F(VersionJsonEndToEndTest, OptionsAndNamesInAnyOrderGiveTheSameDocument) {
    const std::string feature = addTypesAndItsBundler();
    const std::string before = snapshot();
    const std::vector<Args> command_lines = {
            {"version", "--json", "--dry-run", "--all"},
            {"version", "--all", "--dry-run", "--json"},
            {"version", "--dry-run", "--json", "--release", "--all"},
            {"version", "--json", "--dry-run", "types", "api"},
            {"version", "types", "--json", "api", "--dry-run"},
            {"version", "api", "types", "--release", "--dry-run", "--json"},
    };

    for (const Args &command_line : command_lines) {
        const Result result = notch(command_line);

        EXPECT_EQ(result.exit_code, kExitOk) << result.err;
        EXPECT_EQ(result.out, documentOf(typesAndItsBundler(feature, result.out)));
        EXPECT_EQ(snapshot(), before);
    }
}

// Folder

TEST_F(VersionJsonEndToEndTest, FolderIsRelativeToTheCurrentFolder) {
    writeWorkspace(R"("libs/*")");
    addProject("libs/core", "1.2.0");
    addProject("libs/net", "1.0.0");
    const std::string feature = commit("feat: a", "libs/core");
    work_.mkdir("libs/core/src");

    struct Case {
        std::filesystem::path current;
        Args args;
        std::string folder;
    };
    const std::vector<Case> cases = {
            {"libs/core", {"version", "--dry-run", "--json"}, "."},
            {"libs/core", {"version", "--all", "--dry-run", "--json"}, "."},
            {"", {"version", "--all", "--dry-run", "--json"}, "libs/core"},
            {"libs/net", {"version", "core", "--dry-run", "--json"}, "../core"},
            {"libs/core/src", {"version", "--dry-run", "--json"}, ".."},
            {"", {"--file", "libs/core/notch.toml", "version", "--dry-run", "--json"}, "libs/core"},
    };

    for (const auto &[current, args, folder] : cases) {
        const Result result = runIn(root() / current, args);

        const std::string changelog = sectionHeading(result.out, "1.3.0") + "### Features\n\n- a (" + hash7(feature) + ")\n\n";
        EXPECT_EQ(result.exit_code, kExitOk) << result.err;
        EXPECT_EQ(result.out, documentOf({{.folder = folder, .changelog = changelog, .commits = commitObject(feature, "feat", "a")}}));
    }
}

// Releases

TEST_F(VersionJsonEndToEndTest, APlainReleaseGivesTheCommitThatItsTagPointsTo) {
    addProject("libs/core", "1.2.0");
    const std::string feature = commit("feat: a", "libs/core");

    const Result result = runIn(root() / "libs/core", {"version", "--release", "--json"});

    const std::string changelog = changelogIn("libs/core");
    EXPECT_EQ(result.exit_code, kExitOk) << result.err;
    EXPECT_NE(taggedCommit("core@1.3.0"), feature);
    EXPECT_EQ(result.out, documentOf({{.folder = ".",
                                       .changelog = sectionHeading(changelog, "1.3.0") + "### Features\n\n- a (" + hash7(feature) + ")\n\n",
                                       .commits = commitObject(feature, "feat", "a"),
                                       .release_commit = taggedCommit("core@1.3.0")}}));
}

TEST_F(VersionJsonEndToEndTest, AWorkspaceReleaseGivesTheCommitThatEachTagPointsTo) {
    const std::string feature = addTypesAndItsBundler();

    const Result result = notch({"version", "--all", "--release", "--json"});

    std::vector<ExpectedProject> projects = typesAndItsBundler(feature, changelogIn("types"));
    for (ExpectedProject &project : projects) {
        project.release_commit = taggedCommit(project.tag);
    }
    EXPECT_EQ(result.exit_code, kExitOk) << result.err;
    EXPECT_NE(head(""), feature);
    EXPECT_EQ(taggedCommit("api@1.5.0"), taggedCommit("types@1.3.0"));
    EXPECT_EQ(result.out, documentOf(projects));
}

// Problems, warnings and notices

TEST_F(VersionJsonEndToEndTest, WarningsAndNoticesStayOnStderr) {
    addTypesAndItsBundler();
    writeWorkspace(R"("api", "docs", "types", "web", "sdk")");
    addProject("web", "2.0.0", "\n[project.uses]\napi = \"3\"\n");
    addProject("sdk", "3.0.0", "\n[project.bundles]\napi = \"1.4.0\"\n");
    commit("not a conventional commit", "types");
    const std::string bundles = "notch: api: bundles types 1.2.0 -> 1.3.0\n";
    const std::string sdk = "notch: sdk still bundles api 1.4.0; run: notch version sdk\n";
    const std::string warning = "notch: warning: web uses api 3, but api is at 1.5.0; once web works with it, set api = \"1\" in its [project.uses]\n";

    const Args text_args = {"version", "types", "api", "--dry-run"};
    const Args json_args = {"version", "types", "api", "--dry-run", "--json"};
    const Result text = notch(text_args);
    const Result json = notch(json_args);

    EXPECT_EQ(json.exit_code, kExitOk);
    EXPECT_EQ(json.err, text.err);
    for (const std::string &message : {bundles, sdk, warning, std::string("not a conventional commit")}) {
        EXPECT_NE(json.err.find(message), std::string::npos) << message << json.err;
        EXPECT_EQ(json.out.find(message), std::string::npos) << json.out;
    }

    const Result plain_text = runIn(root() / "types", {"version", "--dry-run"});
    const Result plain_json = runIn(root() / "types", {"version", "--dry-run", "--json"});

    EXPECT_EQ(plain_json.err, plain_text.err);
    EXPECT_NE(plain_json.err.find("not a conventional commit"), std::string::npos) << plain_json.err;
}

// Text

TEST_F(VersionJsonEndToEndTest, ASubjectWithSpecialCharactersIsEscaped) {
    addProject("libs/core", "1.2.0");
    std::string subject = "say \"a\\b\"\t\x1B[1m caf\xC3\xA9 \xF0\x9F\x98\x80";
    std::string escaped = "say \\\"a\\\\b\\\"\\t\\u001b[1m caf\xC3\xA9 \xF0\x9F\x98\x80";
#ifndef _WIN32
    // git takes an invalid byte in a UTF-8 message for Latin-1 and converts it. It
    // leaves a message alone when it doesn't know the encoding.
    git("", {"config", "i18n.commitEncoding", "unknown"});
    subject += " \xFF.";
    escaped += " \xEF\xBF\xBD.";
#endif
    const std::string message = work_.write(".git/message", "feat: " + subject + "\n").string();
    work_.write("libs/core/file.txt", "special\n");
    git("", {"add", "--", "libs/core/file.txt"});
    git("", {"commit", "--quiet", "-F", message});
    const std::string feature = head("");

    const Result result = runIn(root() / "libs/core", {"version", "--json"});

    const std::string changelog = changelogIn("libs/core");
    EXPECT_EQ(result.exit_code, kExitOk) << result.err;
    EXPECT_NE(changelog.find("- " + subject + " (" + hash7(feature) + ")\n"), std::string::npos) << changelog;
    EXPECT_EQ(result.out, documentOf({{.folder = ".",
                                       .changelog = sectionHeading(changelog, "1.3.0") + "### Features\n\n- " + escaped + " (" + hash7(feature) + ")\n\n",
                                       .commits = commitObject(feature, "feat", escaped)}}));
}

}  // namespace
}  // namespace notch
