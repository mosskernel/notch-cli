#include "notch/toml_reader.h"

#include <algorithm>
#include <filesystem>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

#include <toml++/toml.hpp>

#include "notch/files.h"
#include "notch/project.h"

namespace notch {
namespace {

// The problem of a file that cannot be read, named as it was passed.
Diagnostic cannotRead(const std::filesystem::path &file, const std::error_code &reason) {
    return Diagnostic{{}, 0, 0, "cannot read " + file.string() + ": " + reason.message()};
}

}  // namespace

ParsedFile parseTomlFile(const std::filesystem::path &file) {
    ParsedFile parsed;
    std::error_code absolute_error;
    parsed.file = std::filesystem::absolute(file, absolute_error).lexically_normal();

    std::string content;
    try {
        content = readFile(file);
    } catch (const std::system_error &error) {
        parsed.problems.push_back(cannotRead(file, error.code()));
        return parsed;
    }

    if (absolute_error) {
        parsed.problems.push_back(cannotRead(file, absolute_error));
        return parsed;
    }

    try {
        parsed.document = toml::parse(content, parsed.file.string());
    } catch (const toml::parse_error &error) {
        Problems problems(parsed.file);
        problems.add(error.source().begin, std::string(error.description()));
        parsed.problems = problems.take();
    }

    return parsed;
}

void checkKnownKeys(const toml::table &table, std::initializer_list<std::string_view> known, std::string_view table_name, Problems &problems) {
    for (const auto &[key, node] : table) {
        const bool is_known = std::find(known.begin(), known.end(), key.str()) != known.end();
        if (!is_known) {
            problems.add(key.source().begin, "unknown key '" + std::string(key.str()) + "' in " + std::string(table_name));
        }
    }
}

void requireKey(const toml::table &table, std::string_view key, std::string_view table_name, Problems &problems) {
    if (table.contains(key)) return;

    problems.add(table.source().begin, std::string(table_name) + " is missing required key '" + std::string(key) + "'");
}

std::optional<std::string> readString(const toml::table &table, std::string_view key, Problems &problems) {
    const toml::node *node = table.get(key);
    if (node == nullptr) return std::nullopt;

    if (const auto *value = node->as_string()) return value->get();

    problems.add(node->source().begin, std::string(key) + " must be a string");
    return std::nullopt;
}

bool isArrayOfStrings(const toml::node &node) {
    const toml::array *array = node.as_array();
    return array != nullptr && (array->empty() || array->is_homogeneous(toml::node_type::string));
}

}  // namespace notch
