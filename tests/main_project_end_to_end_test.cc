// End-to-end tests of the Main Project (spec 0018), through run, on real folders
// and repositories.

#include <filesystem>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

#include "notch/cli.h"
#include "notch/files.h"
#include "workspace_test_support.h"

namespace notch {
namespace {

// A commit object in the JSON output for a feat commit without scope or breaking change.
std::string featObject(const std::string &hash, const std::string &subject) {
    return R"({"hash":")" + hash + R"(","type":"feat","scope":null,"subject":")" + subject +
           R"(","breaking":false,"breaking_note":null})";
}

// The JSON object of one released or unreleased Project with no bundled Projects.
std::string projectObject(const std::string &name, const std::string &folder, const std::string &previous_version,
                          const std::string &version, const std::string &tag, bool is_main, const std::string &changelog,
                          const std::string &commit, const std::string &release_commit) {
    const bool released = !release_commit.empty();

    return R"({"name":")" + name +
           R"(","folder":")" + folder +
           R"(","previous_version":")" + previous_version +
           R"(","version":")" + version +
           R"(","bump":"minor","tag":")" + tag +
           R"(","main":)" + (is_main ? "true" : "false") +
           R"(,"changelog":")" + changelog +
           R"(","commits":[)" + commit +
           R"(],"bundles":[],"release_commit":)" + (released ? '"' + release_commit + '"' : "null") +
           R"(,"tagged":)" + (released ? "true" : "false") + '}';
}

// Escapes newlines in text for inline JSON expectations.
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

class MainProjectEndToEndTest : public WorkspaceFolderTest {
protected:
    MainProjectEndToEndTest() { addRepository(""); }

    // Commits a Project file in folder with tag pattern <name>@{version} and extra
    // lines inside [project] (such as "main = true\n"), and tags its current Version.
    void addProject(const std::filesystem::path &folder, const std::string &name, const std::string &version,
                    const std::string &extra = "") const {
        commitProjectFile(folder, projectFileText(name, version, name + "@{version}") + extra);
        git("", {"tag", name + "@" + version});
    }

    // Undoes uncommitted version writes and removes generated Changelogs.
    void discardChanges() const {
        git("", {"checkout", "--quiet", "--", "."});
        git("", {"clean", "--quiet", "--force", "--", "*CHANGELOG.md"});
    }

    // The hash of the commit that tag points to.
    std::string taggedCommit(const std::string &tag) const { return gitLine("", {"rev-parse", tag + "^{commit}"}); }
};

// Project file validation

TEST_F(MainProjectEndToEndTest, RejectsNonBooleanMainWithExitCode3) {
    const std::string file = work_.write("notch.toml", projectFileText("axon", "0.2.0", "axon@{version}") + "main = \"true\"\n").string();

    const Result result = notch({"project"});

    EXPECT_EQ(result.exit_code, kExitProject);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, file + ":5:8: main must be true or false\n");
}

TEST_F(MainProjectEndToEndTest, RejectsMainInAPrivateProjectWithExitCode3) {
    const std::string file = work_.write("notch.toml",
                                         "[project]\nname = \"contracts\"\nversion = \"private\"\nmain = true\n")
                                     .string();

    const Result result = notch({"project"});

    EXPECT_EQ(result.exit_code, kExitProject);
    EXPECT_EQ(result.out, "");
    EXPECT_EQ(result.err, file + ":4:1: main cannot be used in a private project, which has no releases\n");
}

// notch project and notch workspace

TEST_F(MainProjectEndToEndTest, ProjectAndWorkspaceReportsShowMainFromFiles) {
    writeWorkspace(R"("kernel", "plugins/cursor", "app", "types", "api")");
    work_.write("kernel/notch.toml", projectFileText("axon", "0.2.0", "axon@{version}") + "main = true\n");
    work_.write("plugins/cursor/notch.toml",
                "[project]\nname = \"cursor\"\nversion = \"0.1.0\"\nmain = false\n[project.uses]\naxon = \"0\"\n");
    work_.write("app/notch.toml",
                "[project]\nname = \"app\"\nversion = \"1.4.0\"\nmain = true\n"
                "[project.bundles]\ntypes = \"1.2.0\"\n"
                "[project.uses]\napi = \"1\"\n");
    work_.write("types/notch.toml", "[project]\nname = \"types\"\nversion = \"1.2.0\"\n");
    work_.write("api/notch.toml", "[project]\nname = \"api\"\nversion = \"1.0.0\"\n");

    const Result marked_project = runIn(root() / "kernel", {"project"});
    const Result unmarked_project = runIn(root() / "plugins/cursor", {"project"});
    const Result workspace = notch({"workspace"});

    EXPECT_EQ(marked_project.exit_code, kExitOk) << marked_project.err;
    EXPECT_EQ(marked_project.out,
              "name: axon\n"
              "version: 0.2.0\n"
              "tag: axon@{version}\n"
              "main: true\n"
              "root: " +
                      pathOf("kernel") +
                      "\n"
                      "file: " +
                      pathOf("kernel/notch.toml") +
                      "\n\n"
                      "targets: none\n");
    EXPECT_EQ(unmarked_project.exit_code, kExitOk) << unmarked_project.err;
    EXPECT_EQ(unmarked_project.out,
              "name: cursor\n"
              "version: 0.1.0\n"
              "uses: axon 0\n"
              "root: " +
                      pathOf("plugins/cursor") +
                      "\n"
                      "file: " +
                      pathOf("plugins/cursor/notch.toml") +
                      "\n\n"
                      "targets: none\n");
    EXPECT_EQ(workspace.exit_code, kExitOk) << workspace.err;
    EXPECT_EQ(workspace.out,
              "root: " + root().string() +
                      "\n"
                      "file: " +
                      pathOf("notch-workspace.toml") +
                      "\n\n"
                      "projects:\n"
                      "  axon    0.2.0  kernel  (main)\n"
                      "  cursor  0.1.0  plugins/cursor  (uses axon 0)\n"
                      "  app     1.4.0  app  (main; bundles types 1.2.0; uses api 1)\n"
                      "  types   1.2.0  types\n"
                      "  api     1.0.0  api\n");
}

// notch version --json

TEST_F(MainProjectEndToEndTest, WorkspaceVersionJsonReportsMainForWriteDryRunAndRelease) {
    writeWorkspace(R"("kernel", "plugins/cursor")");
    addProject("kernel", "axon", "0.2.0", "main = true\n");
    addProject("plugins/cursor", "cursor", "0.1.0");
    const std::string axon_feat = commit("feat: improve kernel", "kernel");
    const std::string cursor_feat = commit("feat: add cursor", "plugins/cursor");

    const Result dry_run = notch({"version", "--all", "--dry-run", "--json"});
    const std::string axon_log = escapedLines(sectionHeading(dry_run.out, "0.3.0") + "### Features\n\n- improve kernel (" + hash7(axon_feat) + ")\n\n");
    const std::string cursor_log = escapedLines(sectionHeading(dry_run.out, "0.2.0") + "### Features\n\n- add cursor (" + hash7(cursor_feat) + ")\n\n");
    const std::string expected_unreleased = "{\"projects\":[" +
                                            projectObject("axon", "kernel", "0.2.0", "0.3.0", "axon@0.3.0", true, axon_log,
                                                          featObject(axon_feat, "improve kernel"), "") +
                                            "," +
                                            projectObject("cursor", "plugins/cursor", "0.1.0", "0.2.0", "cursor@0.2.0", false, cursor_log,
                                                          featObject(cursor_feat, "add cursor"), "") +
                                            "]}\n";

    EXPECT_EQ(dry_run.exit_code, kExitOk) << dry_run.err;
    EXPECT_EQ(dry_run.out, expected_unreleased);

    const Result write = notch({"version", "--all", "--json"});
    EXPECT_EQ(write.exit_code, kExitOk) << write.err;
    EXPECT_EQ(write.out, expected_unreleased);
    discardChanges();

    const Result release = notch({"version", "--all", "--release", "--json"});
    const std::string release_commit = taggedCommit("axon@0.3.0");
    const std::string expected_released = "{\"projects\":[" +
                                          projectObject("axon", "kernel", "0.2.0", "0.3.0", "axon@0.3.0", true, axon_log,
                                                        featObject(axon_feat, "improve kernel"), release_commit) +
                                          "," +
                                          projectObject("cursor", "plugins/cursor", "0.1.0", "0.2.0", "cursor@0.2.0", false, cursor_log,
                                                        featObject(cursor_feat, "add cursor"), release_commit) +
                                          "]}\n";

    EXPECT_EQ(release.exit_code, kExitOk) << release.err;
    EXPECT_EQ(taggedCommit("cursor@0.2.0"), release_commit);
    EXPECT_EQ(release.out, expected_released);
}

TEST_F(MainProjectEndToEndTest, WorkspaceVersionJsonWhenOnlyUnmarkedProjectChangesHoldsOnlyIt) {
    writeWorkspace(R"("kernel", "plugins/cursor")");
    addProject("kernel", "axon", "0.2.0", "main = true\n");
    addProject("plugins/cursor", "cursor", "0.1.0");
    const std::string cursor_feat = commit("feat: add cursor", "plugins/cursor");

    const Result result = notch({"version", "--all", "--json"});

    const std::string cursor_log = escapedLines(sectionHeading(result.out, "0.2.0") + "### Features\n\n- add cursor (" + hash7(cursor_feat) + ")\n\n");
    EXPECT_EQ(result.exit_code, kExitOk) << result.err;
    EXPECT_EQ(result.out, "{\"projects\":[" +
                                  projectObject("cursor", "plugins/cursor", "0.1.0", "0.2.0", "cursor@0.2.0", false, cursor_log,
                                                featObject(cursor_feat, "add cursor"), "") +
                                  "]}\n");
}

TEST_F(MainProjectEndToEndTest, PlainVersionJsonWithoutWorkspaceReportsMainAndNotMain) {
    addProject("axon", "axon", "0.2.0", "main = true\n");
    addProject("cursor", "cursor", "0.1.0");
    const std::string axon_feat = commit("feat: a", "axon");
    const std::string cursor_feat = commit("feat: b", "cursor");

    const Result marked = runIn(root() / "axon", {"version", "--dry-run", "--json"});
    const Result unmarked = runIn(root() / "cursor", {"version", "--dry-run", "--json"});

    const std::string axon_log = escapedLines(sectionHeading(marked.out, "0.3.0") + "### Features\n\n- a (" + hash7(axon_feat) + ")\n\n");
    const std::string cursor_log = escapedLines(sectionHeading(unmarked.out, "0.2.0") + "### Features\n\n- b (" + hash7(cursor_feat) + ")\n\n");
    EXPECT_EQ(marked.exit_code, kExitOk) << marked.err;
    EXPECT_EQ(marked.out, "{\"projects\":[" +
                                  projectObject("axon", ".", "0.2.0", "0.3.0", "axon@0.3.0", true, axon_log,
                                                featObject(axon_feat, "a"), "") +
                                  "]}\n");
    EXPECT_EQ(unmarked.exit_code, kExitOk) << unmarked.err;
    EXPECT_EQ(unmarked.out, "{\"projects\":[" +
                                    projectObject("cursor", ".", "0.1.0", "0.2.0", "cursor@0.2.0", false, cursor_log,
                                                  featObject(cursor_feat, "b"), "") +
                                    "]}\n");
}

// Two Main Projects in one repository

TEST_F(MainProjectEndToEndTest, TwoMainProjectsStopWorkspaceVersionAndChangeNothing) {
    writeWorkspace(R"("axon", "cursor", "cli")");
    addProject("axon", "axon", "0.2.0", "main = true\n");
    addProject("cursor", "cursor", "0.1.0", "main = true\n");
    addProject("cli", "cli", "1.0.0");
    commit("feat: change cli", "cli");
    const std::string before = snapshot();
    const std::string expected_err =
            "notch: projects 'axon' and 'cursor' are both marked as main in one repository; remove main from one notch.toml\n";

    for (const Args &args : {Args{"version", "--all"},
                             Args{"version", "--all", "--json"},
                             Args{"version", "--all", "--release"},
                             Args{"version", "--all", "--release", "--json"},
                             Args{"version", "cli"},
                             Args{"version", "cli", "--json"},
                             Args{"version", "cli", "--release"},
                             Args{"version", "cli", "--release", "--json"}}) {
        const Result result = notch(args);

        EXPECT_EQ(result.exit_code, kExitProject);
        EXPECT_EQ(result.out, "");
        EXPECT_EQ(result.err, expected_err);
        EXPECT_EQ(snapshot(), before);
    }
}

TEST_F(MainProjectEndToEndTest, TwoMainProjectsDoNotStopRunAllWorkspaceOrPlainVersion) {
    writeWorkspace(R"("axon", "cursor")");
    addProject("axon", "axon", "0.2.0", "main = true\n\n[targets.check]\ncommand = \"echo axon\"\n");
    addProject("cursor", "cursor", "0.1.0", "main = true\n\n[targets.check]\ncommand = \"echo cursor\"\n");
    commit("feat: improve axon", "axon");

    const Result run_all = notch({"run", "--all", "check"});
    const Result workspace = notch({"workspace"});
    const Result plain_version = runIn(root() / "axon", {"version", "--dry-run"});

    EXPECT_EQ(run_all.exit_code, kExitOk) << run_all.err;
    EXPECT_EQ(workspace.exit_code, kExitOk) << workspace.err;
    EXPECT_EQ(plain_version.exit_code, kExitOk) << plain_version.err;
    EXPECT_TRUE(plain_version.out.starts_with("0.2.0 -> 0.3.0\n")) << plain_version.out;
}

// Parity without --json

TEST_F(MainProjectEndToEndTest, WithoutJsonMainChangesNothingInVersionOutputOrFiles) {
    addProject("axon", "axon", "0.2.0");
    commit("feat: improve kernel", "axon");
    const std::string feat_head = head("");

    // Without --release, changing notch.toml in place keeps the commit history identical.
    const Result without_main = runIn(root() / "axon", {"version"});
    const std::string without_version = versionIn("axon");
    const std::string without_changelog = changelogIn("axon");
    const std::string without_tags = git("", {"tag", "--sort=refname"});

    discardChanges();
    work_.write("axon/notch.toml", projectFileText("axon", "0.2.0", "axon@{version}") + "main = true\n");

    const Result with_main = runIn(root() / "axon", {"version"});

    EXPECT_EQ(with_main.exit_code, without_main.exit_code);
    EXPECT_EQ(with_main.out, without_main.out);
    EXPECT_EQ(with_main.err, without_main.err);
    EXPECT_EQ(versionIn("axon"), without_version);
    EXPECT_EQ(changelogIn("axon"), without_changelog);
    EXPECT_EQ(git("", {"tag", "--sort=refname"}), without_tags);

    // With --release, tag names, Version, Changelog and stderr are identical; only the
    // release commit hash changes because main = true is in an extra chore commit.
    discardChanges();
    const Result release_without = runIn(root() / "axon", {"version", "--release"});
    const std::string release_without_version = versionIn("axon");
    const std::string release_without_changelog = changelogIn("axon");
    const std::string release_without_tags = git("", {"tag", "--sort=refname"});
    const std::string release_without_hash = hash7(taggedCommit("axon@0.3.0"));

    git("", {"tag", "--delete", "axon@0.3.0"});
    git("", {"reset", "--hard", "--quiet", feat_head});
    work_.write("axon/notch.toml", projectFileText("axon", "0.2.0", "axon@{version}") + "main = true\n");
    git("", {"add", "--", "axon/notch.toml"});
    git("", {"commit", "--quiet", "-m", "mark main"});

    const Result release_with = runIn(root() / "axon", {"version", "--release"});

    EXPECT_EQ(release_with.exit_code, kExitOk) << release_with.err;
    EXPECT_EQ(release_with.err, release_without.err);
    EXPECT_EQ(versionIn("axon"), release_without_version);
    EXPECT_EQ(changelogIn("axon"), release_without_changelog);
    EXPECT_EQ(git("", {"tag", "--sort=refname"}), release_without_tags);
    EXPECT_EQ(release_without.out,
              "0.2.0 -> 0.3.0\n"
              "committed " +
                      release_without_hash +
                      " chore(release): axon@0.3.0\n"
                      "tagged axon@0.3.0\n");
    EXPECT_EQ(release_with.out,
              "0.2.0 -> 0.3.0\n"
              "committed " +
                      hash7(taggedCommit("axon@0.3.0")) +
                      " chore(release): axon@0.3.0\n"
                      "tagged axon@0.3.0\n");
}

}  // namespace
}  // namespace notch
