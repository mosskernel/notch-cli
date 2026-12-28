// notch/project.h is this file's own header. clang-format would move it
// into the project group, since its name differs from this file's.
// clang-format off
#include "notch/project.h"
// clang-format on

#include <filesystem>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <toml++/toml.hpp>

#include "notch/dependency_graph.h"
#include "notch/project_rules.h"
#include "notch/qualified_name.h"
#include "notch/toml_reader.h"

namespace notch {
namespace {

// The two tables of relationships in [project].
enum class RelationshipKind {
    kBundles,
    kUses,
};

std::string invalidProjectName(const std::string &name) {
    return "invalid project name '" + name + "': use lowercase letters, digits, '-' and '_', starting with a letter or digit";
}

std::string invalidVersion(const std::string &version) {
    return "invalid version '" + version + "': expected a SemVer version such as 1.2.0";
}

// Returns the first problem with name, the key of an entry of the given kind, or
// std::nullopt when there is none. table is [project], and project_name is empty
// when the file doesn't give a name.
std::optional<std::string> relationshipNameProblem(const std::string &name, RelationshipKind kind, const toml::table &table, const std::string &project_name) {
    if (!isValidProjectName(name)) return invalidProjectName(name);

    // name is valid and so not empty: it never equals the name of a nameless Project.
    const bool is_bundle = kind == RelationshipKind::kBundles;
    if (name == project_name) return "project '" + name + "' cannot " + (is_bundle ? "bundle" : "use") + " itself";
    if (is_bundle) return std::nullopt;

    const toml::table *bundles = table["bundles"].as_table();
    if (bundles != nullptr && bundles->contains(name)) return "project '" + name + "' is in both bundles and uses";

    return std::nullopt;
}

// Returns the problem with version, the value of an entry of the given kind, or
// std::nullopt when there is none.
std::optional<std::string> relationshipVersionProblem(const std::string &version, RelationshipKind kind) {
    if (kind == RelationshipKind::kBundles) {
        if (isValidVersion(version)) return std::nullopt;

        return invalidVersion(version);
    }

    if (isValidMajorVersion(version)) return std::nullopt;

    return "invalid major version '" + version + "': expected a number such as 2";
}

// Reads the relationships of the given kind in table, which is [project], sorted
// by name, since toml++ keeps a table sorted by key. Reports a wrong type, and
// every problem with an entry's name or value, which are checked separately.
// project_name is empty when the file doesn't give a name.
std::vector<Relationship> readRelationships(const toml::table &table, RelationshipKind kind, const std::string &project_name, Problems &problems) {
    const std::string key = kind == RelationshipKind::kBundles ? "bundles" : "uses";
    const toml::node *node = table.get(key);
    if (node == nullptr) return {};

    const toml::table *entries = node->as_table();
    if (entries == nullptr) {
        problems.add(node->source().begin, key + " must be a table");
        return {};
    }

    std::vector<Relationship> relationships;
    for (const auto &[entry_key, value] : *entries) {
        const std::string name(entry_key.str());
        const toml::source_position &position = entry_key.source().begin;
        if (std::optional<std::string> problem = relationshipNameProblem(name, kind, table, project_name)) {
            problems.add(position, std::move(*problem));
        }

        const std::optional<std::string> version = readString(*entries, name, problems);
        if (!version) continue;

        if (std::optional<std::string> problem = relationshipVersionProblem(*version, kind)) {
            problems.add(value.source().begin, std::move(*problem));
        }
        relationships.push_back(Relationship{name, *version, static_cast<int>(position.line), static_cast<int>(position.column)});
    }

    return relationships;
}

// Reads the [project] table into project.
void readProjectTable(const toml::table &document, Project &project, Problems &problems) {
    const toml::node *node = document.get("project");
    if (node == nullptr) {
        problems.addWithoutPosition("missing required table [project]");
        return;
    }

    const toml::table *table = node->as_table();
    if (table == nullptr) {
        problems.add(node->source().begin, "project must be a table");
        return;
    }

    checkKnownKeys(*table, {"name", "version", "tag", "description", "bundles", "uses"}, "[project]", problems);
    requireKey(*table, "name", "[project]", problems);
    requireKey(*table, "version", "[project]", problems);

    if (const std::optional<std::string> name = readString(*table, "name", problems)) {
        if (!isValidProjectName(*name)) {
            problems.add(table->get("name")->source().begin, invalidProjectName(*name));
        }
        project.name = *name;
    }

    if (const std::optional<std::string> version = readString(*table, "version", problems)) {
        if (!isValidVersion(*version)) {
            problems.add(table->get("version")->source().begin, invalidVersion(*version));
        }
        project.version = *version;
    }

    if (const std::optional<std::string> tag = readString(*table, "tag", problems)) {
        if (!isValidTagPattern(*tag)) {
            problems.add(table->get("tag")->source().begin, "invalid tag '" + *tag + "': expected a git tag name with {version} in it, such as core@{version}");
        }
        project.tag_pattern = *tag;
        project.sets_tag_pattern = true;
    }

    project.description = readString(*table, "description", problems).value_or("");
    project.bundles = readRelationships(*table, RelationshipKind::kBundles, project.name, problems);
    project.uses = readRelationships(*table, RelationshipKind::kUses, project.name, problems);
}

// Reads command into Steps. Reports a wrong type, an empty array and every
// blank Step.
std::vector<std::string> readSteps(const toml::node &command, Problems &problems) {
    constexpr std::string_view kEmpty = "command must not be empty";

    if (const auto *step = command.as_string()) {
        if (isBlankStep(step->get())) {
            problems.add(command.source().begin, std::string(kEmpty));
        }
        return {step->get()};
    }

    if (!isArrayOfStrings(command)) {
        problems.add(command.source().begin, "command must be a string or an array of strings");
        return {};
    }

    const toml::array *array = command.as_array();
    if (array->empty()) {
        problems.add(command.source().begin, std::string(kEmpty));
    }

    std::vector<std::string> steps;
    for (const toml::node &entry : *array) {
        const std::string &step = entry.as_string()->get();
        if (isBlankStep(step)) {
            problems.add(entry.source().begin, std::string(kEmpty));
        }
        steps.push_back(step);
    }

    return steps;
}

// Reads a Target's cwd, normalized. Reports a value that leaves the Project root.
std::filesystem::path readCwd(const toml::node &cwd, Problems &problems) {
    const auto *value = cwd.as_string();
    if (value == nullptr) {
        problems.add(cwd.source().begin, "cwd must be a string");
        return {};
    }

    const std::optional<std::filesystem::path> normal = normalizeCwd(value->get());
    if (!normal) {
        problems.add(cwd.source().begin, "cwd must be a relative path inside the project root");
        return {};
    }

    return *normal;
}

// Reads a Target's env. Reports a wrong type, and every bad name or value.
std::map<std::string, std::string> readEnv(const toml::node &env, Problems &problems) {
    const toml::table *table = env.as_table();
    if (table == nullptr) {
        problems.add(env.source().begin, "env must be a table of strings");
        return {};
    }

    std::map<std::string, std::string> variables;
    for (const auto &[key, node] : *table) {
        const std::string name(key.str());
        if (!isValidEnvName(name)) {
            problems.add(key.source().begin, "invalid environment variable name '" + name + "'");
        }

        if (const auto *value = node.as_string()) {
            variables[name] = value->get();
        } else {
            problems.add(node.source().begin, name + " must be a string");
        }
    }

    return variables;
}

// Reads the depends_on of the Target named target, in the Project named
// project, which is empty when the file doesn't give a name. Returns every
// valid entry, in file order, and adds the ones in the same Project to edges,
// since only those can be part of a cycle here. Reports a wrong type, and the
// first problem of every entry: a self or repeated Dependency, a malformed
// qualified name, one that names this Project, or an unknown Target.
std::vector<TargetReference> readDependsOn(const toml::node &depends_on, const std::string &project, const std::string &target, const std::set<std::string> &declared, std::vector<std::string> &edges, Problems &problems) {
    if (!isArrayOfStrings(depends_on)) {
        problems.add(depends_on.source().begin, "depends_on must be an array of strings");
        return {};
    }

    std::vector<TargetReference> dependencies;
    std::set<std::string> seen;
    for (const toml::node &node : *depends_on.as_array()) {
        const std::string &entry = node.as_string()->get();
        const toml::source_position &position = node.source().begin;
        const int line = static_cast<int>(position.line);
        const int column = static_cast<int>(position.column);
        const bool repeated = !seen.insert(entry).second;

        if (entry == target) {
            problems.add(position, "target '" + entry + "' cannot depend on itself");
        } else if (repeated) {
            problems.add(position, "depends_on lists '" + entry + "' more than once");
        } else if (entry.find('/') != std::string::npos) {
            const std::optional<QualifiedName> name = parseQualifiedName(entry);
            if (!name) {
                problems.add(position, "invalid dependency '" + entry + "': expected <target> or <project>/<target>");
            } else if (name->project == project) {
                problems.add(position, "depends_on names this project's own target '" + entry + "': write '" + name->target + "'");
            } else {
                dependencies.push_back(TargetReference{name->project, name->target, line, column});
            }
        } else if (!declared.contains(entry)) {
            problems.add(position, "depends_on names unknown target '" + entry + "'");
        } else {
            dependencies.push_back(TargetReference{"", entry, line, column});
            edges.push_back(entry);
        }
    }

    return dependencies;
}

// Reads the targets table into project, whose name must already be read, then
// reports every Dependency cycle.
void readTargets(const toml::table &document, Project &project, Problems &problems) {
    const toml::node *node = document.get("targets");
    if (node == nullptr) return;

    const toml::table *targets = node->as_table();
    if (targets == nullptr) {
        problems.add(node->source().begin, "targets must be a table");
        return;
    }

    std::set<std::string> declared;
    for (const auto &[key, value] : *targets) {
        declared.emplace(key.str());
    }

    std::map<std::string, std::vector<std::string>> graph;
    std::map<std::string, toml::source_position> depends_on_positions;

    for (const auto &[key, value] : *targets) {
        const std::string name(key.str());
        if (!isValidTargetName(name)) {
            problems.add(key.source().begin, "invalid target name '" + name + "': use lowercase letters, digits, '-', '_' and ':', starting with a letter or digit");
        }

        const toml::table *table = value.as_table();
        if (table == nullptr) {
            problems.add(value.source().begin, name + " must be a table");
            continue;
        }

        const std::string table_name = "[targets." + name + "]";
        checkKnownKeys(*table, {"command", "description", "cwd", "env", "depends_on"}, table_name, problems);
        requireKey(*table, "command", table_name, problems);

        Target target;
        target.name = name;
        target.description = readString(*table, "description", problems).value_or("");
        if (const toml::node *command = table->get("command")) {
            target.steps = readSteps(*command, problems);
        }
        if (const toml::node *cwd = table->get("cwd")) {
            target.cwd = readCwd(*cwd, problems);
        }
        if (const toml::node *env = table->get("env")) {
            target.env = readEnv(*env, problems);
        }

        std::vector<std::string> &edges = graph[name];
        if (const toml::node *depends_on = table->get("depends_on")) {
            target.depends_on = readDependsOn(*depends_on, project.name, name, declared, edges, problems);
            depends_on_positions[name] = depends_on->source().begin;
        }

        project.targets[name] = std::move(target);
    }

    for (const auto &cycle : findDependencyCycles(graph)) {
        std::string path = cycle.front();
        for (auto step = std::next(cycle.begin()); step != cycle.end(); ++step) {
            path += " -> " + *step;
        }
        problems.add(depends_on_positions.at(cycle.front()), "dependency cycle: " + path);
    }
}

}  // namespace

Project loadProject(const std::filesystem::path &file) {
    ParsedFile parsed = parseTomlFile(file);
    if (!parsed.problems.empty()) throw ProjectError(std::move(parsed.problems));

    Project project;
    project.file = parsed.file;
    project.root = project.file.parent_path();

    const toml::table &document = parsed.document;
    Problems problems(project.file);
    checkKnownKeys(document, {"project", "targets"}, "the top level", problems);
    readProjectTable(document, project, problems);
    readTargets(document, project, problems);

    if (!problems.empty()) throw ProjectError(problems.take());

    return project;
}

}  // namespace notch
