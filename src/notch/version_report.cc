#include "notch/version_report.h"

#include <cstddef>
#include <filesystem>
#include <optional>
#include <ostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "notch/cli.h"
#include "notch/project.h"
#include "notch/version_command.h"
#include "notch/version_steps.h"
#include "notch/versioning.h"

namespace notch {
namespace {

// Printed for a byte that isn't valid UTF-8: U+FFFD.
constexpr std::string_view kReplacementCharacter = "\xEF\xBF\xBD";

// The absolute path of root with symlinks resolved, or root itself when that fails.
std::filesystem::path resolvedRoot(const std::filesystem::path &root) {
    std::error_code error;
    std::filesystem::path resolved = std::filesystem::weakly_canonical(root, error);
    if (error || resolved.empty()) return root;

    return resolved;
}

// root relative to the current folder, or absolute when there is no such path.
std::filesystem::path folderFromCurrent(const std::filesystem::path &root) {
    std::error_code error;
    const std::filesystem::path current = std::filesystem::current_path(error);
    if (error) return resolvedRoot(root);

    std::filesystem::path relative = std::filesystem::relative(root, current, error);
    if (error || relative.empty()) return resolvedRoot(root);

    return relative;
}

// The number of bytes of the valid UTF-8 sequence that text, which isn't empty,
// starts with, or 0 when it starts with none.
std::size_t sequenceLength(std::string_view text) {
    const auto byte_at = [text](std::size_t index) { return static_cast<unsigned char>(text[index]); };
    const unsigned char first = byte_at(0);
    if (first < 0x80) return 1;
    if (first < 0xC2 || first > 0xF4) return 0;

    std::size_t length = 4;
    if (first < 0xE0) {
        length = 2;
    } else if (first < 0xF0) {
        length = 3;
    }
    if (text.size() < length) return 0;

    const unsigned char second = byte_at(1);
    if (second < 0x80 || second > 0xBF) return 0;
    if (first == 0xE0 && second < 0xA0) return 0;  // overlong
    if (first == 0xF0 && second < 0x90) return 0;  // overlong
    if (first == 0xED && second > 0x9F) return 0;  // a surrogate
    if (first == 0xF4 && second > 0x8F) return 0;  // above U+10FFFF

    for (std::size_t index = 2; index < length; ++index) {
        if (byte_at(index) < 0x80 || byte_at(index) > 0xBF) return 0;
    }

    return length;
}

// character, an ASCII one, as it stands in a JSON string.
std::string escaped(char character) {
    switch (character) {
        case '"':
            return "\\\"";
        case '\\':
            return "\\\\";
        case '\b':
            return "\\b";
        case '\t':
            return "\\t";
        case '\n':
            return "\\n";
        case '\f':
            return "\\f";
        case '\r':
            return "\\r";
        default:
            break;
    }

    if (character >= 0x20) return std::string(1, character);

    constexpr std::string_view kDigits = "0123456789abcdef";
    const auto code = static_cast<std::size_t>(character);
    return std::string("\\u00") + kDigits[code / 16] + kDigits[code % 16];
}

// text as a JSON string, quotes included.
std::string jsonString(std::string_view text) {
    std::string json = "\"";
    while (!text.empty()) {
        const std::size_t length = sequenceLength(text);
        if (length == 0) {
            json += kReplacementCharacter;
            text.remove_prefix(1);
            continue;
        }

        if (length == 1) {
            json += escaped(text.front());
        } else {
            json += text.substr(0, length);
        }
        text.remove_prefix(length);
    }

    return json + '"';
}

// text as a JSON string, or null when it is empty.
std::string jsonStringOrNull(std::string_view text) {
    return text.empty() ? "null" : jsonString(text);
}

std::string jsonBoolean(bool value) {
    return value ? "true" : "false";
}

// items as a JSON array, each written by to_json.
template <typename Item, typename ToJson>
std::string jsonArray(const std::vector<Item> &items, const ToJson &to_json) {
    std::string json = "[";
    for (const Item &item : items) {
        if (json.size() > 1) {
            json += ',';
        }
        json += to_json(item);
    }

    return json + ']';
}

// Throws std::invalid_argument for kNone.
std::string_view bumpName(Bump bump) {
    switch (bump) {
        case Bump::kMajor:
            return "major";
        case Bump::kMinor:
            return "minor";
        case Bump::kPatch:
            return "patch";
        case Bump::kNone:
            break;
    }

    throw std::invalid_argument("a reported project must have a bump");
}

std::string commitJson(const ConventionalCommit &commit) {
    return "{\"hash\":" + jsonString(commit.hash) +
           ",\"type\":" + jsonString(commit.type) +
           ",\"scope\":" + jsonStringOrNull(commit.scope) +
           ",\"subject\":" + jsonString(commit.subject) +
           ",\"breaking\":" + jsonBoolean(commit.breaking) +
           ",\"breaking_note\":" + jsonStringOrNull(commit.breaking_note) + '}';
}

std::string bundleJson(const BundledVersion &bundled) {
    return "{\"name\":" + jsonString(bundled.name) +
           ",\"previous_version\":" + jsonString(bundled.recorded) +
           ",\"version\":" + jsonString(bundled.current) + '}';
}

std::string projectJson(const ReportedProject &project) {
    const PendingVersion &pending = project.pending;

    return "{\"name\":" + jsonString(project.name) +
           ",\"folder\":" + jsonString(project.folder) +
           ",\"previous_version\":" + jsonString(project.previous_version) +
           ",\"version\":" + jsonString(pending.version) +
           ",\"bump\":" + jsonString(bumpName(pending.bump)) +
           ",\"tag\":" + jsonString(pending.tag) +
           ",\"main\":" + jsonBoolean(project.is_main) +
           ",\"changelog\":" + jsonString(pending.section) +
           ",\"commits\":" + jsonArray(pending.commits, commitJson) +
           ",\"bundles\":" + jsonArray(pending.raised, bundleJson) +
           ",\"release_commit\":" + (project.release_commit ? jsonString(*project.release_commit) : "null") +
           ",\"tagged\":" + jsonBoolean(project.tagged) + '}';
}

}  // namespace

ReportedProject reportedProject(const Project &project, const PendingVersion &pending) {
    const std::u8string folder = folderFromCurrent(project.root).generic_u8string();

    return {project.name, std::string(folder.begin(), folder.end()), project.version, pending, project.is_main, std::nullopt, false};
}

void printVersionReport(const VersionReport &report, std::ostream &out) {
    // Built first, so that nothing is printed when it throws.
    const std::string document = "{\"projects\":" + jsonArray(report.projects, projectJson) + "}\n";
    out << document;
}

int runWithReport(const VersionOptions &options, std::ostream &out, const VersionRun &steps) {
    VersionReport report;
    if (!options.json) return steps(report, out);

    std::ostream discard(nullptr);
    const int exit_code = steps(report, discard);
    const bool finished = exit_code == kExitOk || exit_code == kExitNothingToRelease;
    if (finished || (options.release && !report.projects.empty())) {
        printVersionReport(report, out);
    }

    return exit_code;
}

}  // namespace notch
