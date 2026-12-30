#include "notch/outside_entries.h"

#include <algorithm>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "notch/entry_path.h"
#include "notch/project.h"
#include "notch/qualified_name.h"
#include "notch/runner.h"
#include "notch/workspace.h"

namespace notch {
namespace {

// An entry that starts with "..".
struct OutsideEntry {
    const PathEntry *entry;
    std::string climb;  // only its ".." parts, such as "../../"
};

// The entries of one Project that start with "..".
struct ProjectEntries {
    const Project *project;
    std::vector<OutsideEntry> entries;
};

// The ".." parts at the start of path, an entry without its '!', each followed by a
// '/'. Skips "." parts. Empty when path starts with a name.
std::string climbOf(std::string_view path) {
    // A path made from a plain string would be read in the ANSI code page on Windows.
    const std::filesystem::path parts(std::u8string(path.begin(), path.end()));

    std::string climb;
    for (const std::filesystem::path &part : parts) {
        if (part == ".") continue;
        if (part != "..") break;

        climb += "../";
    }

    return climb;
}

// Appends the entries of target that start with ".." to entries.
void addOutsideEntries(const Target &target, std::vector<OutsideEntry> &entries) {
    const auto add = [&entries](const PathEntry &entry, std::string_view path) {
        std::string climb = climbOf(path);
        if (!climb.empty()) {
            entries.push_back({&entry, std::move(climb)});
        }
    };

    for (const PathEntry &input : target.inputs) {
        const std::string_view text = input.text;
        add(input, text.starts_with('!') ? text.substr(1) : text);
    }

    // In outputs, a '!' is part of the name.
    for (const PathEntry &output : target.outputs) {
        add(output, output.text);
    }
}

// The entries that start with ".." of every Target in the Run order for targets, by
// Project, in the order in which that reaches the Projects.
std::vector<ProjectEntries> outsideEntriesByProject(std::span<const Project> projects, std::span<const QualifiedName> targets) {
    std::vector<ProjectEntries> found;
    const auto visit = [&projects, &found](const QualifiedName &name) {
        const Project *project = projectNamed(projects, name.project);
        auto group = std::ranges::find(found, project, &ProjectEntries::project);
        if (group == found.end()) {
            group = found.insert(found.end(), {project, {}});
        }

        addOutsideEntries(project->targets.at(name.target), group->entries);
    };

    for (const RunStage &stage : runOrder(projects, targets)) {
        visit(stage.target);
        for (const QualifiedName &listed : stage.listed) {
            visit(listed);
        }
    }

    return found;
}

// The problems of entries, which are all of project, sorted by position. Searches for
// the Workspace file.
std::vector<Diagnostic> problemsOf(const Project &project, std::span<const OutsideEntry> entries) {
    const std::optional<std::filesystem::path> workspace_file = findWorkspaceFile(project.root);

    std::vector<Diagnostic> problems;
    for (const OutsideEntry &outside : entries) {
        const PathEntry &entry = *outside.entry;
        std::string message = "'" + entry.text + "' is outside the ";

        if (!workspace_file) {
            message += "project, but there is no " + std::string(kWorkspaceFileName) + " in " + project.root.string() + " or its parents";
        } else {
            const std::filesystem::path workspace_root = workspace_file->parent_path();
            if (isSameOrInside(resolveEntry(project.root, outside.climb), workspace_root)) continue;

            message += "workspace root " + workspace_root.string();
        }

        problems.push_back({project.file, entry.line, entry.column, message});
    }
    sortByPosition(problems);

    return problems;
}

}  // namespace

std::vector<Diagnostic> findOutsideEntries(std::span<const Project> projects, std::span<const QualifiedName> targets) {
    std::vector<Diagnostic> problems;
    for (const ProjectEntries &group : outsideEntriesByProject(projects, targets)) {
        if (group.entries.empty()) continue;

        const std::vector<Diagnostic> found = problemsOf(*group.project, group.entries);
        problems.insert(problems.end(), found.begin(), found.end());
    }

    return problems;
}

}  // namespace notch
