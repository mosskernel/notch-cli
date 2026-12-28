// notch/workspace.h is this file's own header. clang-format would move it
// into the project group, since its name differs from this file's.
// clang-format off
#include "notch/workspace.h"
// clang-format on

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <toml++/toml.hpp>

#include "notch/dependency_graph.h"
#include "notch/project.h"
#include "notch/qualified_name.h"
#include "notch/toml_reader.h"
#include "notch/workspace_members.h"

namespace notch {
namespace {

// Appends diagnostics to all, in order.
void append(std::vector<Diagnostic> &all, std::vector<Diagnostic> diagnostics) {
    std::ranges::move(diagnostics, std::back_inserter(all));
}

// Ends the stage that found problems, when it found any.
void throwIfAny(std::vector<Diagnostic> problems) {
    if (!problems.empty()) throw WorkspaceError(std::move(problems));
}

// The problem of dependency, an entry in project's file.
Diagnostic atDependency(const Project &project, const TargetReference &dependency, std::string message) {
    return Diagnostic{project.file, dependency.line, dependency.column, std::move(message)};
}

// The problem of relationship, an entry in project's file.
Diagnostic atRelationship(const Project &project, const Relationship &relationship, std::string message) {
    return Diagnostic{project.file, relationship.line, relationship.column, std::move(message)};
}

// Reads the [workspace] table. Returns the folder of every Member, relative to
// root, in Member order. The same folder can be in it more than once.
std::vector<std::filesystem::path> readWorkspaceTable(const toml::table &document, const std::filesystem::path &root, Problems &problems) {
    const toml::node *node = document.get("workspace");
    if (node == nullptr) {
        problems.addWithoutPosition("missing required table [workspace]");
        return {};
    }

    const toml::table *table = node->as_table();
    if (table == nullptr) {
        problems.add(node->source().begin, "workspace must be a table");
        return {};
    }

    checkKnownKeys(*table, {"members"}, "[workspace]", problems);
    requireKey(*table, "members", "[workspace]", problems);

    const toml::node *members = table->get("members");
    if (members == nullptr) return {};

    if (!isArrayOfStrings(*members)) {
        problems.add(members->source().begin, "members must be an array of strings");
        return {};
    }

    std::vector<std::filesystem::path> folders;
    for (const toml::node &entry : *members->as_array()) {
        MemberFolders found = memberFolders(root, entry.as_string()->get());
        if (!found.problem.empty()) {
            problems.add(entry.source().begin, std::move(found.problem));
        }
        std::ranges::move(found.folders, std::back_inserter(folders));
    }

    return folders;
}

// Stage 1: reads the Workspace file at file into workspace. Returns the
// Members' folders as readWorkspaceTable does.
std::vector<std::filesystem::path> readWorkspaceFile(const std::filesystem::path &file, Workspace &workspace) {
    ParsedFile parsed = parseTomlFile(file);
    throwIfAny(std::move(parsed.problems));

    workspace.file = parsed.file;
    workspace.root = workspace.file.parent_path();

    Problems problems(workspace.file);
    checkKnownKeys(parsed.document, {"workspace"}, "the top level", problems);
    std::vector<std::filesystem::path> folders = readWorkspaceTable(parsed.document, workspace.root, problems);

    std::vector<Diagnostic> found = problems.take();
    sortByPosition(found);
    throwIfAny(std::move(found));

    return folders;
}

// Returns the absolute path of every folder in folders, which are relative to
// root, without the ones that are the same on disk as an earlier one.
std::vector<std::filesystem::path> distinctFolders(const std::filesystem::path &root, const std::vector<std::filesystem::path> &folders) {
    std::vector<std::filesystem::path> distinct;
    std::set<std::filesystem::path> seen;
    for (const std::filesystem::path &folder : folders) {
        const std::filesystem::path absolute = root / folder;

        // A folder that can't be resolved is known by its spelling. Loading
        // its Project file then reports what is wrong.
        std::error_code error;
        const std::filesystem::path resolved = std::filesystem::canonical(absolute, error);
        if (seen.insert(error ? absolute : resolved).second) {
            distinct.push_back(absolute);
        }
    }

    return distinct;
}

// Stage 2: loads the Project in every folder.
std::vector<Project> loadMembers(const std::vector<std::filesystem::path> &folders) {
    std::vector<Project> projects;
    std::vector<Diagnostic> problems;
    for (const std::filesystem::path &folder : folders) {
        try {
            projects.push_back(loadProject((folder / kProjectFileName).lexically_normal()));
        } catch (const ProjectError &error) {
            append(problems, error.diagnostics());
        }
    }
    throwIfAny(std::move(problems));

    return projects;
}

// Stage 3: checks that every Project has its own name.
void checkNames(const std::vector<Project> &projects) {
    std::vector<Diagnostic> problems;
    for (const Project &project : projects) {
        const Project *first = projectNamed(projects, project.name);
        if (first != &project) {
            problems.push_back(Diagnostic{project.file, 0, 0, "project name '" + project.name + "' is already used by " + first->file.string()});
        }
    }
    throwIfAny(std::move(problems));
}

// Adds a problem for each entry of relationships, the table called table in
// project's file, that no Project in projects has the name of.
void addUnknownProjects(const std::vector<Project> &projects, const Project &project, std::string_view table, const std::vector<Relationship> &relationships, std::vector<Diagnostic> &problems) {
    for (const Relationship &relationship : relationships) {
        if (projectNamed(projects, relationship.project) != nullptr) continue;

        problems.push_back(atRelationship(project, relationship, std::string(table) + " names unknown project '" + relationship.project + "'"));
    }
}

// Stage 4: checks that every Dependency in another Project exists, and every
// Project that another one bundles or uses.
void checkReferences(const std::vector<Project> &projects) {
    std::vector<Diagnostic> problems;
    for (const Project &project : projects) {
        std::vector<Diagnostic> in_project;
        for (const auto &[name, target] : project.targets) {
            for (const TargetReference &dependency : target.depends_on) {
                if (dependency.project.empty()) continue;

                const Project *other = projectNamed(projects, dependency.project);
                if (other == nullptr) {
                    in_project.push_back(atDependency(project, dependency, "depends_on names unknown project '" + dependency.project + "'"));
                } else if (!other->targets.contains(dependency.target)) {
                    in_project.push_back(atDependency(project, dependency, "depends_on names unknown target '" + formatQualifiedName({dependency.project, dependency.target}) + "'"));
                }
            }
        }
        addUnknownProjects(projects, project, "bundles", project.bundles, in_project);
        addUnknownProjects(projects, project, "uses", project.uses, in_project);

        sortByPosition(in_project);
        append(problems, std::move(in_project));
    }
    throwIfAny(std::move(problems));
}

// The qualified name, as text, of the Target that dependency, an entry in
// project's file, names.
std::string dependencyName(const Project &project, const TargetReference &dependency) {
    return formatQualifiedName({dependency.project.empty() ? project.name : dependency.project, dependency.target});
}

// The part of a cycle that its problem needs, besides the name it starts with.
struct Cycle {
    std::string second;  // the name that the first one leads to
    std::string path;    // the whole cycle, as "a -> b -> a"
};

// The cycles of graph, by the name each starts with. findDependencyCycles gives
// at most one per name.
std::map<std::string, Cycle> cyclesByFirstName(const std::map<std::string, std::vector<std::string>> &graph) {
    std::map<std::string, Cycle> cycles;
    for (const std::vector<std::string> &cycle : findDependencyCycles(graph)) {
        std::string path = cycle.front();
        for (std::size_t i = 1; i < cycle.size(); ++i) {
            path += " -> " + cycle[i];
        }
        cycles[cycle.front()] = Cycle{cycle[1], std::move(path)};
    }

    return cycles;
}

// The cycles of Dependencies, by the qualified name of their first Target. The
// names are compared as text, because that decides which Target a cycle starts
// with.
std::map<std::string, Cycle> dependencyCycles(const std::vector<Project> &projects) {
    std::map<std::string, std::vector<std::string>> graph;
    for (const Project &project : projects) {
        for (const auto &[name, target] : project.targets) {
            std::vector<std::string> &edges = graph[formatQualifiedName({project.name, name})];
            for (const TargetReference &dependency : target.depends_on) {
                edges.push_back(dependencyName(project, dependency));
            }
        }
    }

    return cyclesByFirstName(graph);
}

// The cycles of Projects that bundle each other, by the name of their first
// Project.
std::map<std::string, Cycle> bundleCycles(const std::vector<Project> &projects) {
    std::map<std::string, std::vector<std::string>> graph;
    for (const Project &project : projects) {
        std::vector<std::string> &edges = graph[project.name];
        for (const Relationship &bundled : project.bundles) {
            edges.push_back(bundled.project);
        }
    }

    return cyclesByFirstName(graph);
}

// Adds a problem for each of cycles that starts with a Target of project.
void addDependencyCycles(const Project &project, const std::map<std::string, Cycle> &cycles, std::vector<Diagnostic> &problems) {
    for (const auto &[name, target] : project.targets) {
        const auto cycle = cycles.find(formatQualifiedName({project.name, name}));
        if (cycle == cycles.end()) continue;

        for (const TargetReference &dependency : target.depends_on) {
            if (dependencyName(project, dependency) == cycle->second.second) {
                problems.push_back(atDependency(project, dependency, "dependency cycle: " + cycle->second.path));
                break;
            }
        }
    }
}

// Adds a problem when one of cycles starts with project.
void addBundleCycle(const Project &project, const std::map<std::string, Cycle> &cycles, std::vector<Diagnostic> &problems) {
    const auto cycle = cycles.find(project.name);
    if (cycle == cycles.end()) return;

    for (const Relationship &bundled : project.bundles) {
        if (bundled.project == cycle->second.second) {
            problems.push_back(atRelationship(project, bundled, "bundle cycle: " + cycle->second.path));
        }
    }
}

// Stage 5: checks that no Dependencies form a cycle, and no Projects bundle each
// other. Every Dependency and every bundled Project must exist.
void checkCycles(const std::vector<Project> &projects) {
    const std::map<std::string, Cycle> dependency_cycles = dependencyCycles(projects);
    const std::map<std::string, Cycle> bundle_cycles = bundleCycles(projects);

    std::vector<Diagnostic> problems;
    for (const Project &project : projects) {
        std::vector<Diagnostic> in_project;
        addDependencyCycles(project, dependency_cycles, in_project);
        addBundleCycle(project, bundle_cycles, in_project);

        sortByPosition(in_project);
        append(problems, std::move(in_project));
    }
    throwIfAny(std::move(problems));
}

}  // namespace

Workspace loadWorkspace(const std::filesystem::path &file) {
    Workspace workspace;
    const std::vector<std::filesystem::path> folders = readWorkspaceFile(file, workspace);
    workspace.projects = loadMembers(distinctFolders(workspace.root, folders));

    checkNames(workspace.projects);
    checkReferences(workspace.projects);
    checkCycles(workspace.projects);

    return workspace;
}

}  // namespace notch
