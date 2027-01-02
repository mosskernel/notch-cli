// notch/project.h is this file's own header. clang-format would move it
// into the project group, since its name differs from this file's.
// clang-format off
#include "notch/project.h"
// clang-format on

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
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
#include "notch/entry_path.h"
#include "notch/project_rules.h"
#include "notch/qualified_name.h"
#include "notch/toml_reader.h"

namespace notch {
namespace {

// The highest ready_timeout, in seconds: a day.
constexpr std::int64_t kMaxReadyTimeout = 86400;

// The two tables of relationships in [project].
enum class RelationshipKind {
    kBundles,
    kUses,
};

std::string invalidProjectName(const std::string &name) {
    return "invalid project name '" + name + "': use lowercase letters, digits, '-' and '_', starting with a letter or digit";
}

std::string invalidEnvName(const std::string &name) {
    return "invalid environment variable name '" + name + "'";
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
            problems.add(key.source().begin, invalidEnvName(name));
        }

        if (const auto *value = node.as_string()) {
            variables[name] = value->get();
        } else {
            problems.add(node.source().begin, name + " must be a string");
        }
    }

    return variables;
}

// What an entry of inputs that names this Project itself means.
struct OwnProjectEntry {
    std::string text;                    // the entry: "@" and the Project's name, or only "@" when the file doesn't give one
    std::optional<std::string> problem;  // what is wrong with it in this list, or std::nullopt when it is allowed
};

// Returns the first problem with entry, one of the inputs of a Target or a Project, or
// std::nullopt when there is none. Doesn't check whether another Project exists.
std::optional<std::string> inputProblem(const std::string &entry, const OwnProjectEntry &own) {
    if (entry.starts_with('@')) {
        if (!isValidProjectName(std::string_view(entry).substr(1))) return "invalid input '" + entry + "': expected @<project>, or './@...' for a path";

        // The name is valid, so entry never equals that of a nameless Project.
        return entry == own.text ? own.problem : std::nullopt;
    }
    if (entry.starts_with("!@")) return "invalid input '" + entry + "': '!' cannot exclude a project, write '!./@...' for a path";

    const std::string_view pattern = std::string_view(entry).substr(entry.starts_with('!') ? 1 : 0);
    if (!isValidEntryPath(pattern)) return "invalid input '" + entry + "': expected a relative path or pattern, with '..' only at the start";
    if (!hasOnlyWholeDoubleStars(pattern)) return "invalid input '" + entry + "': '**' must be a whole folder name";

    return std::nullopt;
}

// Returns the first problem with entry, one of the outputs of a Target in the Project
// at root, or std::nullopt when there is none.
std::optional<std::string> outputProblem(const std::string &entry, const std::filesystem::path &root) {
    if (!isValidEntryPath(entry) || entry.find('*') != std::string::npos) {
        return "invalid output '" + entry + "': expected a relative path without '*', with '..' only at the start";
    }
    if (isSameOrInside(root, resolveEntry(root, entry))) return "invalid output '" + entry + "': it holds the whole project";

    return std::nullopt;
}

// Returns the problem with name, an entry of a Target's inputs_env, or std::nullopt when
// there is none.
std::optional<std::string> inputsEnvProblem(const std::string &name) {
    if (isValidEnvName(name)) return std::nullopt;

    return invalidEnvName(name);
}

// Reads list, the value of key, which is inputs, inputs_env or outputs. Returns every
// entry, in file order. Reports a wrong type, and the first problem of every entry: that
// it is repeated, or what problem_of returns for its text.
template <typename ProblemOf>
std::vector<PathEntry> readEntries(const toml::node &list, const std::string &key, ProblemOf problem_of, Problems &problems) {
    if (!isArrayOfStrings(list)) {
        problems.add(list.source().begin, key + " must be an array of strings");
        return {};
    }

    std::vector<PathEntry> entries;
    std::set<std::string> seen;
    for (const toml::node &node : *list.as_array()) {
        const std::string &text = node.as_string()->get();
        const toml::source_position &position = node.source().begin;

        if (!seen.insert(text).second) {
            problems.add(position, key + " lists '" + text + "' more than once");
        } else if (std::optional<std::string> problem = problem_of(text)) {
            problems.add(position, std::move(*problem));
        }
        entries.push_back(PathEntry{text, static_cast<int>(position.line), static_cast<int>(position.column)});
    }

    return entries;
}

// Reads the inputs of a Target or a Project. Reports what readEntries does, and a list
// that is empty or only excludes.
std::vector<PathEntry> readInputs(const toml::node &inputs, const OwnProjectEntry &own, Problems &problems) {
    const auto problem_of = [&own](const std::string &entry) { return inputProblem(entry, own); };
    std::vector<PathEntry> entries = readEntries(inputs, "inputs", problem_of, problems);
    if (!isArrayOfStrings(inputs)) return entries;

    if (entries.empty()) {
        problems.add(inputs.source().begin, "inputs must not be empty");
    } else if (std::ranges::all_of(entries, [](const PathEntry &entry) { return entry.text.starts_with('!'); })) {
        problems.add(inputs.source().begin, "inputs needs an entry without '!'");
    }

    return entries;
}

// Reports key, which a private Project can't have, when table, which is [project], holds
// it. Its value isn't looked at. reason is why the key makes no sense there.
void rejectInPrivateProject(const toml::table &table, std::string_view key, const std::string &reason, Problems &problems) {
    const auto entry = table.find(key);
    if (entry == table.end()) return;

    problems.add(entry->first.source().begin, std::string(key) + " cannot be used in a private project, which has " + reason);
}

// Reads the keys of [project] that only a Project with a Version can have: tag,
// main and bundles, into project, whose name is already read.
void readVersioningKeys(const toml::table &table, Project &project, Problems &problems) {
    if (const std::optional<std::string> tag = readString(table, "tag", problems)) {
        if (!isValidTagPattern(*tag)) {
            problems.add(table.get("tag")->source().begin, "invalid tag '" + *tag + "': expected a git tag name with {version} in it, such as core@{version}");
        }
        project.tag_pattern = *tag;
        project.sets_tag_pattern = true;
    }

    if (const toml::node *main = table.get("main")) {
        if (const auto *value = main->as_boolean()) {
            project.is_main = value->get();
        } else {
            problems.add(main->source().begin, "main must be true or false");
        }
    }

    project.bundles = readRelationships(table, RelationshipKind::kBundles, project.name, problems);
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

    checkKnownKeys(*table, {"name", "version", "tag", "main", "description", "bundles", "uses", "inputs"}, "[project]", problems);
    requireKey(*table, "name", "[project]", problems);
    requireKey(*table, "version", "[project]", problems);

    if (const std::optional<std::string> name = readString(*table, "name", problems)) {
        if (!isValidProjectName(*name)) {
            problems.add(table->get("name")->source().begin, invalidProjectName(*name));
        }
        project.name = *name;
    }

    if (const std::optional<std::string> version = readString(*table, "version", problems)) {
        if (!isValidVersion(*version) && *version != kPrivateVersion) {
            problems.add(table->get("version")->source().begin, invalidVersion(*version) + ", or 'private'");
        }
        project.version = *version;
    }

    if (project.isPrivate()) {
        rejectInPrivateProject(*table, "tag", "no version tags", problems);
        rejectInPrivateProject(*table, "main", "no releases", problems);
        rejectInPrivateProject(*table, "bundles", "no version to raise", problems);
    } else {
        readVersioningKeys(*table, project, problems);
    }

    project.description = readString(*table, "description", problems).value_or("");
    project.uses = readRelationships(*table, RelationshipKind::kUses, project.name, problems);
    if (const toml::node *inputs = table->get("inputs")) {
        const OwnProjectEntry own{"@" + project.name, "project '" + project.name + "' cannot include its own inputs"};
        project.inputs = readInputs(*inputs, own, problems);
    }
}

// Reads the inputs, inputs_env and outputs in table into target, a Target of the
// Project at root. table_name is the header of table, such as "[targets.build]", and own
// is the entry of inputs that names the Project.
void readInputsAndOutputs(const toml::table &table, const std::string &table_name, const std::filesystem::path &root, const OwnProjectEntry &own, Target &target, Problems &problems) {
    if (const toml::node *inputs = table.get("inputs")) {
        target.inputs = readInputs(*inputs, own, problems);
    }

    const auto inputs_env = table.find("inputs_env");
    if (inputs_env != table.end()) {
        // Next to parallel, the key itself is the problem.
        if (!table.contains("inputs") && !table.contains("parallel")) {
            problems.add(inputs_env->first.source().begin, "'inputs_env' needs 'inputs' in " + table_name);
        }
        for (PathEntry &entry : readEntries(inputs_env->second, "inputs_env", inputsEnvProblem, problems)) {
            target.inputs_env.push_back(std::move(entry.text));
        }
    }

    if (const toml::node *outputs = table.get("outputs")) {
        const auto problem_of = [&root](const std::string &entry) { return outputProblem(entry, root); };
        target.outputs = readEntries(*outputs, "outputs", problem_of, problems);
    }
}

// Reads the ready and ready_timeout in table into target. Reports a bad value of each, a
// ready_timeout without ready, and inputs next to ready. table_name is the header of table,
// such as "[targets.mail]".
void readService(const toml::table &table, const std::string &table_name, Target &target, Problems &problems) {
    // Next to parallel, the keys themselves are the problem.
    const bool is_parallel = table.contains("parallel");
    const bool is_service = table.contains("ready");

    if (const std::optional<std::string> ready = readString(table, "ready", problems)) {
        if (isBlankStep(*ready)) {
            problems.add(table.get("ready")->source().begin, "ready must not be empty");
        }
        target.ready = *ready;
    }

    const auto inputs = table.find("inputs");
    if (is_service && !is_parallel && inputs != table.end()) {
        problems.add(inputs->first.source().begin, "'inputs' cannot be used with 'ready' in " + table_name + ": a service is never up to date");
    }

    const auto timeout = table.find("ready_timeout");
    if (timeout == table.end()) return;

    if (!is_service && !is_parallel) {
        problems.add(timeout->first.source().begin, "'ready_timeout' needs 'ready' in " + table_name);
    }

    const auto *seconds = timeout->second.as_integer();
    if (seconds == nullptr || seconds->get() < 1 || seconds->get() > kMaxReadyTimeout) {
        problems.add(timeout->second.source().begin, "ready_timeout must be a whole number of seconds from 1 to " + std::to_string(kMaxReadyTimeout));
        return;
    }
    target.ready_timeout = std::chrono::seconds(seconds->get());
}

// The two lists of a Target that name other Targets.
enum class ReferenceKind {
    kDependsOn,
    kParallel,
};

std::string keyOf(ReferenceKind kind) {
    return kind == ReferenceKind::kDependsOn ? "depends_on" : "parallel";
}

// Reads list, the depends_on or parallel of the Target named target, in the
// Project named project, which is empty when the file doesn't give a name.
// Returns every valid entry, in file order. Reports a wrong type, an empty
// parallel, and the first problem of every entry: the Target itself, a repeated
// entry, a malformed qualified name, one that names this Project, or an unknown
// Target.
std::vector<TargetReference> readReferences(const toml::node &list, ReferenceKind kind, const std::string &project, const std::string &target, const std::set<std::string> &declared, Problems &problems) {
    const std::string key = keyOf(kind);
    const bool is_parallel = kind == ReferenceKind::kParallel;
    if (!isArrayOfStrings(list)) {
        problems.add(list.source().begin, key + " must be an array of strings");
        return {};
    }

    const toml::array &entries = *list.as_array();
    if (is_parallel && entries.empty()) {
        problems.add(list.source().begin, "parallel must not be empty");
    }

    std::vector<TargetReference> references;
    std::set<std::string> seen;
    for (const toml::node &node : entries) {
        const std::string &entry = node.as_string()->get();
        const toml::source_position &position = node.source().begin;
        const int line = static_cast<int>(position.line);
        const int column = static_cast<int>(position.column);
        const bool repeated = !seen.insert(entry).second;

        if (entry == target) {
            problems.add(position, "target '" + entry + "' cannot " + (is_parallel ? "run itself in parallel" : "depend on itself"));
        } else if (repeated) {
            problems.add(position, key + " lists '" + entry + "' more than once");
        } else if (entry.find('/') != std::string::npos) {
            const std::optional<QualifiedName> name = parseQualifiedName(entry);
            if (!name) {
                problems.add(position, std::string("invalid ") + (is_parallel ? "parallel target" : "dependency") + " '" + entry + "': expected <target> or <project>/<target>");
            } else if (name->project == project) {
                problems.add(position, key + " names this project's own target '" + entry + "': write '" + name->target + "'");
            } else {
                references.push_back(TargetReference{name->project, name->target, line, column});
            }
        } else if (!declared.contains(entry)) {
            problems.add(position, key + " names unknown target '" + entry + "'");
        } else {
            references.push_back(TargetReference{"", entry, line, column});
        }
    }

    return references;
}

// Reports what a Target with the parallel key can't have next to it: Steps, a cwd,
// an env, Inputs, Outputs or a ready check. table_name is its header, such as
// "[targets.dev]".
void checkKeysNextToParallel(const toml::table &table, const std::string &table_name, Problems &problems) {
    if (table.contains("command")) {
        problems.add(table.find("parallel")->first.source().begin, table_name + " has both 'command' and 'parallel': use one of them");
    }

    for (const std::string key : {"cwd", "env", "inputs", "inputs_env", "outputs", "ready", "ready_timeout"}) {
        const auto found = table.find(key);
        if (found != table.end()) {
            problems.add(found->first.source().begin, "'" + key + "' cannot be used with 'parallel' in " + table_name + ": set it on the targets it lists");
        }
    }
}

// The entries of references that name a Target in the same Project, in order.
std::vector<TargetReference> ownReferences(const std::vector<TargetReference> &references) {
    std::vector<TargetReference> own;
    std::ranges::copy_if(references, std::back_inserter(own), [](const TargetReference &reference) { return reference.project.empty(); });

    return own;
}

// The Target names of the entries that ownReferences returns.
std::vector<std::string> ownNames(const std::vector<TargetReference> &references) {
    std::vector<std::string> names;
    for (const TargetReference &reference : ownReferences(references)) {
        names.push_back(reference.target);
    }

    return names;
}

// Reports every entry of a parallel list that is a Parallel Target itself or
// that has to finish before the list starts, which a Service never has to.
// graph holds the Targets of project.
void checkListedTargets(const Project &project, const std::set<std::string> &parallel_targets, const std::map<std::string, TargetEdges> &graph, Problems &problems) {
    for (const auto &[name, target] : project.targets) {
        const std::vector<TargetReference> entries = ownReferences(target.parallel);
        if (entries.empty()) continue;

        std::map<std::size_t, std::string> dependents;
        for (const BlockedEntry &blocked : findBlockedEntries(graph, name)) {
            dependents[blocked.entry] = blocked.dependent ? entries[*blocked.dependent].target : name;
        }

        for (std::size_t index = 0; index < entries.size(); ++index) {
            const TargetReference &entry = entries[index];
            const toml::source_position position{static_cast<toml::source_index>(entry.line), static_cast<toml::source_index>(entry.column)};
            const auto dependent = dependents.find(index);

            if (parallel_targets.contains(entry.target)) {
                problems.add(position, "parallel lists '" + entry.target + "', which has a 'parallel' list itself");
            } else if (dependent != dependents.end()) {
                problems.add(position, "parallel lists '" + entry.target + "', but '" + dependent->second + "' depends on it");
            }
        }
    }
}

// Reports every cycle in graph, which holds the Targets in the table targets, at
// the value of the key through which the cycle leaves its first Target.
void checkCycles(const toml::table &targets, const std::map<std::string, TargetEdges> &graph, Problems &problems) {
    std::map<std::string, std::vector<std::string>> all_edges;
    for (const auto &[name, edges] : graph) {
        std::vector<std::string> &names = all_edges[name];
        names = edges.depends_on;
        names.insert(names.end(), edges.parallel.begin(), edges.parallel.end());
    }

    for (const auto &cycle : findDependencyCycles(all_edges)) {
        std::string path = cycle.front();
        for (auto step = std::next(cycle.begin()); step != cycle.end(); ++step) {
            path += " -> " + *step;
        }

        const std::vector<std::string> &depends_on = graph.at(cycle.front()).depends_on;
        const bool by_dependency = std::ranges::find(depends_on, cycle[1]) != depends_on.end();
        const std::string key = keyOf(by_dependency ? ReferenceKind::kDependsOn : ReferenceKind::kParallel);
        problems.add(targets[cycle.front()][key].node()->source().begin, "dependency cycle: " + path);
    }
}

// Reads the targets table into project, whose name must already be read, then
// reports the problems that need every Target: with what a parallel lists, and
// cycles.
void readTargets(const toml::table &document, Project &project, Problems &problems) {
    const toml::node *node = document.get("targets");
    if (node == nullptr) return;

    const toml::table *targets = node->as_table();
    if (targets == nullptr) {
        problems.add(node->source().begin, "targets must be a table");
        return;
    }

    // The key counts, not project.inputs: that is also empty when the value is wrong.
    OwnProjectEntry own{"@" + project.name, std::nullopt};
    if (!document["project"]["inputs"]) {
        own.problem = "inputs names project '" + project.name + "', which has no inputs";
    }

    std::set<std::string> declared;
    for (const auto &[key, value] : *targets) {
        declared.emplace(key.str());
    }

    std::set<std::string> parallel_targets;
    std::map<std::string, TargetEdges> graph;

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
        checkKnownKeys(*table, {"command", "description", "cwd", "env", "inputs", "inputs_env", "outputs", "ready", "ready_timeout", "depends_on", "parallel"}, table_name, problems);
        if (table->contains("parallel")) {
            parallel_targets.insert(name);
            checkKeysNextToParallel(*table, table_name, problems);
        } else {
            requireKey(*table, "command", table_name, problems);
        }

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
        readInputsAndOutputs(*table, table_name, project.root, own, target, problems);
        readService(*table, table_name, target, problems);

        if (const toml::node *depends_on = table->get("depends_on")) {
            target.depends_on = readReferences(*depends_on, ReferenceKind::kDependsOn, project.name, name, declared, problems);
        }
        if (const toml::node *parallel = table->get("parallel")) {
            target.parallel = readReferences(*parallel, ReferenceKind::kParallel, project.name, name, declared, problems);
        }

        graph[name] = TargetEdges{ownNames(target.depends_on), ownNames(target.parallel), table->contains("ready")};
        project.targets[name] = std::move(target);
    }

    checkListedTargets(project, parallel_targets, graph, problems);
    checkCycles(*targets, graph, problems);
}

}  // namespace

bool declaresPrivateProject(const std::filesystem::path &file) {
    const ParsedFile parsed = parseTomlFile(file);
    return parsed.document["project"]["version"].value<std::string_view>() == kPrivateVersion;
}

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
