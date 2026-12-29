#include "notch/project_rules.h"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include "notch/versioning.h"

namespace notch {
namespace {

bool isLowerOrDigit(char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

bool isDigit(char c) {
    return c >= '0' && c <= '9';
}

bool isLetter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool isWhitespace(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

// Returns true when name starts with a lowercase letter or digit and every
// later character is a lowercase letter, a digit or one of extra.
bool isValidLowercaseName(std::string_view name, std::string_view extra) {
    if (name.empty() || !isLowerOrDigit(name.front())) return false;

    return std::all_of(name.begin() + 1, name.end(), [extra](char c) {
        return isLowerOrDigit(c) || extra.find(c) != std::string_view::npos;
    });
}

bool isAllDigits(std::string_view text) {
    return !text.empty() && std::all_of(text.begin(), text.end(), isDigit);
}

// A SemVer numeric identifier: "0", or digits without a leading zero.
bool isNumericIdentifier(std::string_view text) {
    return isAllDigits(text) && (text.size() == 1 || text.front() != '0');
}

// A SemVer identifier: one or more ASCII letters, digits and hyphens.
bool isIdentifier(std::string_view text) {
    return !text.empty() && std::all_of(text.begin(), text.end(), [](char c) {
        return isLetter(c) || isDigit(c) || c == '-';
    });
}

// Calls accept on each part of text between separators, and returns true when
// every call does.
template <typename Accept>
bool allSeparated(std::string_view text, char separator, Accept accept) {
    while (true) {
        const std::size_t end = text.find(separator);
        if (!accept(text.substr(0, end))) return false;
        if (end == std::string_view::npos) return true;

        text.remove_prefix(end + 1);
    }
}

bool isVersionCore(std::string_view core) {
    if (std::count(core.begin(), core.end(), '.') != 2) return false;

    return allSeparated(core, '.', isNumericIdentifier);
}

bool isPreRelease(std::string_view pre_release) {
    return allSeparated(pre_release, '.', [](std::string_view identifier) {
        return isIdentifier(identifier) && (!isAllDigits(identifier) || isNumericIdentifier(identifier));
    });
}

bool isBuild(std::string_view build) {
    return allSeparated(build, '.', isIdentifier);
}

bool isTagCharacter(char c) {
    constexpr std::string_view kPunctuation = "._-/@+";

    return isLetter(c) || isDigit(c) || kPunctuation.find(c) != std::string_view::npos;
}

// Returns true when git accepts tag as a tag name and it doesn't start with '-'.
// Every character of tag must be a tag character: git's rules about others
// aren't checked.
bool isTagName(std::string_view tag) {
    if (tag.starts_with('-') || tag.ends_with('.')) return false;
    if (tag.find("..") != std::string_view::npos) return false;

    // An empty part is a leading, trailing or double slash.
    return allSeparated(tag, '/', [](std::string_view part) {
        return !part.empty() && !part.starts_with('.') && !part.ends_with(".lock");
    });
}

// A path made from a plain string would be read in the ANSI code page on Windows.
std::filesystem::path pathFromUtf8(std::string_view text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

}  // namespace

bool isValidProjectName(std::string_view name) {
    return isValidLowercaseName(name, "_-");
}

bool isValidTargetName(std::string_view name) {
    return isValidLowercaseName(name, "_:-");
}

bool isValidVersion(std::string_view version) {
    const std::size_t plus = version.find('+');
    if (plus != std::string_view::npos) {
        if (!isBuild(version.substr(plus + 1))) return false;

        version = version.substr(0, plus);
    }

    const std::size_t dash = version.find('-');
    if (dash != std::string_view::npos) {
        if (!isPreRelease(version.substr(dash + 1))) return false;

        version = version.substr(0, dash);
    }

    return isVersionCore(version);
}

bool isValidMajorVersion(std::string_view major) {
    return isNumericIdentifier(major);
}

bool isValidTagPattern(std::string_view pattern) {
    constexpr std::string_view kPlaceholder = "{version}";
    if (pattern.find(kPlaceholder) == std::string_view::npos) return false;

    // A second placeholder stays in the tag, and its braces aren't tag characters.
    const std::string tag = versionTag(pattern, "1.2.0");

    return std::all_of(tag.begin(), tag.end(), isTagCharacter) && isTagName(tag);
}

bool isValidEnvName(std::string_view name) {
    if (name.empty() || isDigit(name.front())) return false;

    return std::all_of(name.begin(), name.end(), [](char c) {
        return isLetter(c) || isDigit(c) || c == '_';
    });
}

bool isBlankStep(std::string_view step) {
    return std::all_of(step.begin(), step.end(), isWhitespace);
}

std::optional<std::filesystem::path> normalizeCwd(std::string_view cwd) {
    const std::filesystem::path path = pathFromUtf8(cwd);
    if (path.has_root_path()) return std::nullopt;

    std::filesystem::path normal = path.lexically_normal();
    if (!normal.empty() && normal.filename().empty()) {
        normal = normal.parent_path();
    }

    if (normal == ".") return std::filesystem::path();
    if (!normal.empty() && *normal.begin() == "..") return std::nullopt;

    return normal;
}

bool isValidEntryPath(std::string_view path) {
    const std::filesystem::path parts = pathFromUtf8(path);
    if (parts.empty() || parts.has_root_path()) return false;

    const auto first_name = std::find_if(parts.begin(), parts.end(), [](const std::filesystem::path &part) {
        return part != "." && part != "..";
    });

    return std::find(first_name, parts.end(), std::filesystem::path("..")) == parts.end();
}

bool hasOnlyWholeDoubleStars(std::string_view pattern) {
    const std::filesystem::path parts = pathFromUtf8(pattern);

    return std::all_of(parts.begin(), parts.end(), [](const std::filesystem::path &part) {
        const std::u8string name = part.u8string();
        return name == u8"**" || name.find(u8"**") == std::u8string::npos;
    });
}

}  // namespace notch
