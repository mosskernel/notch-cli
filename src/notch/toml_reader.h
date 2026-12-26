#ifndef NOTCH_TOML_READER_H_
#define NOTCH_TOML_READER_H_

// Internal to notch_core: reads a TOML file and checks its keys and types,
// with the messages of spec 0001. The loaders of the Project file and the
// Workspace file share it. It is the only header that shows toml++ types, so
// no public header may include it (ADR 0001).

#include <filesystem>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <toml++/toml.hpp>

#include "notch/project.h"

namespace notch {

// The problems found in one file, all about that file, in the order they were
// added.
class Problems {
public:
    // file is the path every Diagnostic gets.
    explicit Problems(std::filesystem::path file)
        : file_(std::move(file)) {}

    // Records a problem at position.
    void add(const toml::source_position &position, std::string message) {
        found_.push_back(Diagnostic{file_, static_cast<int>(position.line), static_cast<int>(position.column), std::move(message)});
    }

    // Records a problem that has no position in the file.
    void addWithoutPosition(std::string message) {
        found_.push_back(Diagnostic{file_, 0, 0, std::move(message)});
    }

    // Returns true when no problem was recorded.
    bool empty() const { return found_.empty(); }

    // Moves every problem found out, to throw them.
    std::vector<Diagnostic> take() { return std::move(found_); }

private:
    std::filesystem::path file_;
    std::vector<Diagnostic> found_;
};

// A TOML file as parseTomlFile read it.
struct ParsedFile {
    std::filesystem::path file;        // absolute, normalized; empty only when it can't be made absolute, which is a problem
    toml::table document;              // the whole file; its nodes know their positions
    std::vector<Diagnostic> problems;  // the read or syntax error; document is empty then
};

// Reads and parses file, which may be relative to the current folder. Never
// throws for a problem with the file, but returns it as the one entry of
// problems:
// - A file that can't be read, also because it is a folder, gives
//   "cannot read <file>: <reason>", with file as it was passed. The
//   Diagnostic's own file is empty and it has no position.
// - A file that isn't TOML gives the parser's description of the first syntax
//   error, at its position in ParsedFile::file.
// problems is empty when the file parsed.
ParsedFile parseTomlFile(const std::filesystem::path &file);

// Adds "unknown key '<key>' in <table_name>" to problems, at the key, for
// every key of table that isn't in known. table_name is written as it is:
// "the top level", or a header such as "[project]".
void checkKnownKeys(const toml::table &table, std::initializer_list<std::string_view> known, std::string_view table_name, Problems &problems);

// Adds "<table_name> is missing required key '<key>'" to problems, at table's
// header, when table has no key. The type of its value doesn't matter.
void requireKey(const toml::table &table, std::string_view key, std::string_view table_name, Problems &problems);

// Returns the string at key in table. Returns std::nullopt when key is absent,
// which it doesn't report, or when its value isn't a string, for which it adds
// "<key> must be a string" to problems, at the value.
std::optional<std::string> readString(const toml::table &table, std::string_view key, Problems &problems);

// Returns true when node is an array, empty or holding only strings.
bool isArrayOfStrings(const toml::node &node);

}  // namespace notch

#endif  // NOTCH_TOML_READER_H_
