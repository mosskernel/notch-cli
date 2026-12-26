// notch/project.h is this file's own header. clang-format would move it
// into the project group, since its name differs from this file's.
// clang-format off
#include "notch/project.h"
// clang-format on

#include <algorithm>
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
#include "notch/toml_reader.h"

namespace notch {
namespace {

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

    checkKnownKeys(*table, {"name", "version", "description"}, "[project]", problems);
    requireKey(*table, "name", "[project]", problems);
    requireKey(*table, "version", "[project]", problems);

    if (const std::optional<std::string> name = readString(*table, "name", problems)) {
        if (!isValidProjectName(*name)) {
            problems.add(table->get("name")->source().begin, "invalid project name '" + *name + "': use lowercase letters, digits, '-' and '_', starting with a letter or digit");
        }
        project.name = *name;
    }

    if (const std::optional<std::string> version = readString(*table, "version", problems)) {
        if (!isValidVersion(*version)) {
            problems.add(table->get("version")->source().begin, "invalid version '" + *version + "': expected a SemVer version such as 1.2.0");
        }
        project.version = *version;
    }

    project.description = readString(*table, "description", problems).value_or("");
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

// Reads the depends_on of the Target named target. Returns every entry, in
// file order, and adds the ones that can be part of a cycle to edges.
// Reports a wrong type, and every self, repeated or unknown Dependency.
std::vector<Dependency> readDependsOn(const toml::node &depends_on, const std::string &target, const std::set<std::string> &declared, std::vector<std::string> &edges, Problems &problems) {
    if (!isArrayOfStrings(depends_on)) {
        problems.add(depends_on.source().begin, "depends_on must be an array of strings");
        return {};
    }

    const toml::array *array = depends_on.as_array();
    std::vector<Dependency> entries;
    for (const toml::node &entry : *array) {
        const std::string &name = entry.as_string()->get();
        const toml::source_position &position = entry.source().begin;
        const bool repeated = std::ranges::find(entries, name, &Dependency::target) != entries.end();
        entries.push_back(Dependency{"", name, static_cast<int>(position.line), static_cast<int>(position.column)});

        if (name == target) {
            problems.add(position, "target '" + name + "' cannot depend on itself");
        } else if (repeated) {
            problems.add(position, "depends_on lists '" + name + "' more than once");
        } else if (!declared.contains(name)) {
            problems.add(position, "depends_on names unknown target '" + name + "'");
        } else {
            edges.push_back(name);
        }
    }

    return entries;
}

// Reads the targets table into project, then reports every Dependency cycle.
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
            target.depends_on = readDependsOn(*depends_on, name, declared, edges, problems);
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
