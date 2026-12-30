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
#include "notch/shared_inputs.h"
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
    bool has_shared_inputs = false;  // whether entries has those of its Shared Inputs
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

// Appends entry to entries when path, its text without the '!' of an exclusion, starts
// with "..".
void addWhenOutside(const PathEntry &entry, std::string_view path, std::vector<OutsideEntry> &entries) {
    std::string climb = climbOf(path);
    if (climb.empty()) return;

    entries.push_back({&entry, std::move(climb)});
}

// Appends the entries of inputs, of a Target or a Project, that start with ".." to entries.
void addOutsideInputs(std::span<const PathEntry> inputs, std::vector<OutsideEntry> &entries) {
    for (const PathEntry &input : inputs) {
        const std::string_view text = input.text;
        addWhenOutside(input, text.starts_with('!') ? text.substr(1) : text, entries);
    }
}

// Appends the entries of target that start with ".." to entries.
void addOutsideEntries(const Target &target, std::vector<OutsideEntry> &entries) {
    addOutsideInputs(target.inputs, entries);

    // In outputs, a '!' is part of the name.
    for (const PathEntry &output : target.outputs) {
        addWhenOutside(output, output.text, entries);
    }
}

// The group of project in groups, added at the end when it isn't there yet. The reference
// is valid until the next call.
ProjectEntries &groupOf(const Project *project, std::vector<ProjectEntries> &groups) {
    const auto group = std::ranges::find(groups, project, &ProjectEntries::project);
    if (group != groups.end()) return *group;

    return groups.emplace_back(ProjectEntries{.project = project, .entries = {}});
}

// The entries that start with ".." of every Target in the Run order for targets, and of
// the Shared Inputs that these reach, by Project, in the order in which that reaches the
// Projects.
std::vector<ProjectEntries> outsideEntriesByProject(std::span<const Project> projects, std::span<const QualifiedName> targets) {
    std::vector<ProjectEntries> found;
    const auto visit = [&projects, &found](const QualifiedName &name) {
        const Project *project = projectNamed(projects, name.project);
        const Target &target = project->targets.at(name.target);
        addOutsideEntries(target, groupOf(project, found).entries);

        for (const Project *reached : reachedInputs(projects, target.inputs).projects) {
            ProjectEntries &group = groupOf(reached, found);
            if (group.has_shared_inputs) continue;

            addOutsideInputs(reached->inputs, group.entries);
            group.has_shared_inputs = true;
        }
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
