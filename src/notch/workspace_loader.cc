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

// The problem of reference, an entry in project's file.
Diagnostic atReference(const Project &project, const TargetReference &reference, std::string message) {
    return Diagnostic{project.file, reference.line, reference.column, std::move(message)};
}

// The problem of relationship, an entry in project's file.
Diagnostic atRelationship(const Project &project, const Relationship &relationship, std::string message) {
    return Diagnostic{project.file, relationship.line, relationship.column, std::move(message)};
}

// The problem of input, an entry in project's file.
Diagnostic atInput(const Project &project, const PathEntry &input, std::string message) {
    return Diagnostic{project.file, input.line, input.column, std::move(message)};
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
// project's file, that names a Project that doesn't exist or that is private.
void addUnusableRelationships(const std::vector<Project> &projects, const Project &project, const std::string &table, const std::vector<Relationship> &relationships, std::vector<Diagnostic> &problems) {
    for (const Relationship &relationship : relationships) {
        const Project *other = projectNamed(projects, relationship.project);
        if (other == nullptr) {
            problems.push_back(atRelationship(project, relationship, table + " names unknown project '" + relationship.project + "'"));
        } else if (other->isPrivate()) {
            problems.push_back(atRelationship(project, relationship, table + " names project '" + relationship.project + "', which is private and has no version"));
        }
    }
}

// Adds a problem for each entry of references, the list called key of a Target in
// project's file, that names a Project or a Target in another one that doesn't
// exist.
void addUnknownTargets(const std::vector<Project> &projects, const Project &project, const std::string &key, const std::vector<TargetReference> &references, std::vector<Diagnostic> &problems) {
    for (const TargetReference &reference : references) {
        if (reference.project.empty()) continue;

        const Project *other = projectNamed(projects, reference.project);
        if (other == nullptr) {
            problems.push_back(atReference(project, reference, key + " names unknown project '" + reference.project + "'"));
        } else if (!other->targets.contains(reference.target)) {
            problems.push_back(atReference(project, reference, key + " names unknown target '" + formatQualifiedName({reference.project, reference.target}) + "'"));
        }
    }
}

// Adds a problem for each entry of inputs, a list in project's file, that names a
// Project that doesn't exist or that has no Shared Inputs.
void addUnusableInputs(const std::vector<Project> &projects, const Project &project, const std::vector<PathEntry> &inputs, std::vector<Diagnostic> &problems) {
    for (const PathEntry &input : inputs) {
        const std::string name(namedProject(input));
        if (name.empty()) continue;

        const Project *other = projectNamed(projects, name);
        if (other == nullptr) {
            problems.push_back(atInput(project, input, "inputs names unknown project '" + name + "'"));
        } else if (other->inputs.empty()) {
            problems.push_back(atInput(project, input, "inputs names project '" + name + "', which has no inputs"));
        }
    }
}

// Stage 4: checks that every Target in another Project that depends_on or
// parallel names exists, every Project that another one bundles or uses, which
// must not be private, and every Project that inputs names, which must have
// Shared Inputs too.
void checkReferences(const std::vector<Project> &projects) {
    std::vector<Diagnostic> problems;
    for (const Project &project : projects) {
        std::vector<Diagnostic> in_project;
        for (const auto &[name, target] : project.targets) {
            addUnknownTargets(projects, project, "depends_on", target.depends_on, in_project);
            addUnknownTargets(projects, project, "parallel", target.parallel, in_project);
            addUnusableInputs(projects, project, target.inputs, in_project);
        }
        addUnusableRelationships(projects, project, "bundles", project.bundles, in_project);
        addUnusableRelationships(projects, project, "uses", project.uses, in_project);
        addUnusableInputs(projects, project, project.inputs, in_project);

        sortByPosition(in_project);
        append(problems, std::move(in_project));
    }
    throwIfAny(std::move(problems));
}

// The qualified name, as text, of the Target that reference, an entry in
// project's file, names.
std::string referencedName(const Project &project, const TargetReference &reference) {
    return formatQualifiedName({reference.project.empty() ? project.name : reference.project, reference.target});
}

// The qualified names, as text, of the Targets that references, a list in
// project's file, names.
std::vector<std::string> referencedNames(const Project &project, const std::vector<TargetReference> &references) {
    std::vector<std::string> names;
    for (const TargetReference &reference : references) {
        names.push_back(referencedName(project, reference));
    }

    return names;
}

// reference as the Project file writes it: plain for a Target of the same Project.
std::string asWritten(const TargetReference &reference) {
    return reference.project.empty() ? reference.target : formatQualifiedName({reference.project, reference.target});
}

// What every Target of projects leads to, by qualified name as text.
std::map<std::string, TargetEdges> targetGraph(const std::vector<Project> &projects) {
    std::map<std::string, TargetEdges> graph;
    for (const Project &project : projects) {
        for (const auto &[name, target] : project.targets) {
            graph[formatQualifiedName({project.name, name})] = TargetEdges{referencedNames(project, target.depends_on), referencedNames(project, target.parallel), !target.ready.empty()};
        }
    }

    return graph;
}

// Adds a problem for each entry of a parallel list in project's file that is a
// Parallel Target itself or that has to finish before the list starts. graph is
// what targetGraph gives.
void addUnrunnableEntries(const Project &project, const std::map<std::string, TargetEdges> &graph, std::vector<Diagnostic> &problems) {
    for (const auto &[name, target] : project.targets) {
        if (target.parallel.empty()) continue;

        std::map<std::size_t, std::string> dependents;
        for (const BlockedEntry &blocked : findBlockedEntries(graph, formatQualifiedName({project.name, name}))) {
            dependents[blocked.entry] = blocked.dependent ? asWritten(target.parallel[*blocked.dependent]) : name;
        }

        for (std::size_t index = 0; index < target.parallel.size(); ++index) {
            const TargetReference &entry = target.parallel[index];
            const auto dependent = dependents.find(index);

            if (!graph.at(referencedName(project, entry)).parallel.empty()) {
                problems.push_back(atReference(project, entry, "parallel lists '" + asWritten(entry) + "', which has a 'parallel' list itself"));
            } else if (dependent != dependents.end()) {
                problems.push_back(atReference(project, entry, "parallel lists '" + asWritten(entry) + "', but '" + dependent->second + "' depends on it"));
            }
        }
    }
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

// The cycles of Targets in graph, which is what targetGraph gives, by the
// qualified name of their first Target. The names are compared as text, because
// that decides which Target a cycle starts with.
std::map<std::string, Cycle> dependencyCycles(const std::map<std::string, TargetEdges> &graph) {
    std::map<std::string, std::vector<std::string>> all_edges;
    for (const auto &[name, edges] : graph) {
        std::vector<std::string> &names = all_edges[name];
        names = edges.depends_on;
        names.insert(names.end(), edges.parallel.begin(), edges.parallel.end());
    }

    return cyclesByFirstName(all_edges);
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

// The cycles of Projects whose Shared Inputs include each other, by the name of
// their first Project.
std::map<std::string, Cycle> inputsCycles(const std::vector<Project> &projects) {
    std::map<std::string, std::vector<std::string>> graph;
    for (const Project &project : projects) {
        std::vector<std::string> &edges = graph[project.name];
        for (const PathEntry &input : project.inputs) {
            const std::string_view name = namedProject(input);
            if (name.empty()) continue;

            edges.emplace_back(name);
        }
    }

    return cyclesByFirstName(graph);
}

// Adds a problem for each of cycles that starts with a Target of project, at the
// entry that leads to its second Target: the one in depends_on when both lists
// have it.
void addDependencyCycles(const Project &project, const std::map<std::string, Cycle> &cycles, std::vector<Diagnostic> &problems) {
    for (const auto &[name, target] : project.targets) {
        const auto cycle = cycles.find(formatQualifiedName({project.name, name}));
        if (cycle == cycles.end()) continue;

        std::vector<TargetReference> entries = target.depends_on;
        entries.insert(entries.end(), target.parallel.begin(), target.parallel.end());

        for (const TargetReference &entry : entries) {
            if (referencedName(project, entry) == cycle->second.second) {
                problems.push_back(atReference(project, entry, "dependency cycle: " + cycle->second.path));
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

// Adds a problem when one of cycles, which is what inputsCycles gives, starts
// with project.
void addInputsCycle(const Project &project, const std::map<std::string, Cycle> &cycles, std::vector<Diagnostic> &problems) {
    const auto cycle = cycles.find(project.name);
    if (cycle == cycles.end()) return;

    for (const PathEntry &input : project.inputs) {
        if (namedProject(input) == cycle->second.second) {
            problems.push_back(atInput(project, input, "inputs cycle: " + cycle->second.path));
        }
    }
}

// Stage 5: checks that every parallel list can run, that no Targets form a cycle
// through depends_on and parallel, that no Projects bundle each other, and that no
// Shared Inputs include each other. Every Target, every bundled Project and every
// Project in inputs that is named must exist.
void checkListsAndCycles(const std::vector<Project> &projects) {
    const std::map<std::string, TargetEdges> graph = targetGraph(projects);
    const std::map<std::string, Cycle> dependency_cycles = dependencyCycles(graph);
    const std::map<std::string, Cycle> bundle_cycles = bundleCycles(projects);
    const std::map<std::string, Cycle> inputs_cycles = inputsCycles(projects);

    std::vector<Diagnostic> problems;
    for (const Project &project : projects) {
        std::vector<Diagnostic> in_project;
        addUnrunnableEntries(project, graph, in_project);
        addDependencyCycles(project, dependency_cycles, in_project);
        addBundleCycle(project, bundle_cycles, in_project);
        addInputsCycle(project, inputs_cycles, in_project);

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
    checkListsAndCycles(workspace.projects);

    return workspace;
}

}  // namespace notch
