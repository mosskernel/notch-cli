#ifndef NOTCH_TESTS_WORKSPACE_TEST_SUPPORT_H_
#define NOTCH_TESTS_WORKSPACE_TEST_SUPPORT_H_

// Header-only helpers for end-to-end tests that version the Projects of a
// Workspace through run, on real folders and repositories.

#include <algorithm>
#include <filesystem>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "git_test_support.h"
#include "notch/cli.h"
#include "notch/files.h"
#include "notch/project.h"
#include "notch/version_command.h"
#include "test_support.h"

namespace notch {

using Args = std::vector<std::string_view>;

// What one run of notch gave.
struct Result {
    int exit_code;
    std::string out;
    std::string err;
};

// Runs notch with args, started in folder.
inline Result runIn(const std::filesystem::path &folder, const Args &args) {
    const ScopedCurrentPath current(folder);
    std::ostringstream out;
    std::ostringstream err;
    const int exit_code = run(args, out, err);

    return {exit_code, out.str(), err.str()};
}

// The start of hash that notch prints.
inline std::string hash7(const std::string &hash) {
    return hash.substr(0, 7);
}

// The text of a Project file without Targets, which ends in the [project] table.
inline std::string projectFileText(const std::string &name, const std::string &version, const std::string &tag_pattern) {
    return "[project]\nname = \"" + name + "\"\nversion = \"" + version + "\"\ntag = \"" + tag_pattern + "\"\n";
}

// Each test gets an empty folder outside any repository, which is the Workspace
// root. Tests create repositories in it: one in the root itself for Projects
// that share it, or one in each of several subfolders. Every folder that a method
// takes is relative to the Workspace root; "" is the root itself.
class WorkspaceFolderTest : public testing::Test {
protected:
    WorkspaceFolderTest()
        : today_(localDate()) {}

    const std::filesystem::path &root() const { return work_.path(); }

    // folder inside the Workspace root, as notch prints it.
    std::string pathOf(const std::filesystem::path &folder) const { return (root() / folder).make_preferred().string(); }

    // Runs notch in the Workspace root.
    Result notch(const Args &args) const { return runIn(root(), args); }

    // Writes the Workspace file. members is the inside of its TOML array.
    void writeWorkspace(const std::string &members) const {
        work_.write("notch-workspace.toml", "[workspace]\nmembers = [" + members + "]\n");
    }

    // Runs git in folder and returns its stdout. Throws when it fails.
    std::string git(const std::filesystem::path &folder, std::vector<std::string> args) const {
        args.insert(args.begin(), {"-C", (root() / folder).string()});
        return git_.git(args);
    }

    // As git, without the final newlines.
    std::string gitLine(const std::filesystem::path &folder, const std::vector<std::string> &args) const {
        std::string line = git(folder, args);
        while (line.ends_with('\n')) {
            line.pop_back();
        }

        return line;
    }

    // The full hash of HEAD's commit in the repository of folder.
    std::string head(const std::filesystem::path &folder) const { return gitLine(folder, {"rev-parse", "HEAD"}); }

    // The files that HEAD's commit changes, one per line.
    std::string filesInHead(const std::filesystem::path &folder) const {
        return git(folder, {"diff-tree", "--no-commit-id", "--name-only", "--no-renames", "-r", "HEAD"});
    }

    // Creates a repository in folder.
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

        return head(folder);
    }

    // Commits text as the Project file in folder, which asks for no Bump.
    void commitProjectFile(const std::filesystem::path &folder, std::string_view text) const {
        work_.write(folder / "notch.toml", text);
        git(folder, {"add", "--", "notch.toml"});
        commit("chore: add a project", folder);
    }

    // Makes script, without its "#!" line, the hook called name of repository.
    void addHook(const std::filesystem::path &repository, const std::string &name, const std::string &script) const {
        const std::filesystem::path hook = work_.write(repository / ".git/hooks" / name, "#!/bin/sh\n" + script);
        std::filesystem::permissions(hook, std::filesystem::perms::owner_exec, std::filesystem::perm_options::add);
    }

    // Adds a pre-commit hook to repository that rejects every commit.
    void addRejectingHook(const std::filesystem::path &repository) const {
        addHook(repository, "pre-commit", "echo 'rejected by hook' >&2\nexit 1\n");
    }

    // What a run can change in folder: every file outside .git, and the branch,
    // refs and index of the repositories in it.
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

            text += git(repository, {"worktree", "list", "--porcelain"}) +
                    git(repository, {"for-each-ref", "--format=%(refname) %(objectname)"}) +
                    git(repository, {"ls-files", "--stage"});
        }

        return text;
    }

    // The Version in the Project file in folder.
    std::string versionIn(const std::filesystem::path &folder) const {
        return loadProject(root() / folder / "notch.toml").version;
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

}  // namespace notch

#endif  // NOTCH_TESTS_WORKSPACE_TEST_SUPPORT_H_
