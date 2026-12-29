#ifndef NOTCH_PROJECT_RULES_H_
#define NOTCH_PROJECT_RULES_H_

// Internal to notch_core: the value rules of the Project file format.

#include <filesystem>
#include <optional>
#include <string_view>

namespace notch {

// Returns true when name is a valid project name: ^[a-z0-9][a-z0-9_-]*$.
bool isValidProjectName(std::string_view name);

// Returns true when name is a valid Target name: ^[a-z0-9][a-z0-9_:-]*$.
bool isValidTargetName(std::string_view name);

// Returns true when version is a SemVer 2.0.0 version, with no leading v.
bool isValidVersion(std::string_view version);

// Returns true when major is a major Version: digits without a leading zero, or
// "0". It may have any length.
bool isValidMajorVersion(std::string_view major);

// Returns true when pattern is a valid Tag pattern: it holds {version} exactly
// once, and everything else in it is ASCII letters, digits and . _ - / @ +. With
// Version 1.2.0 filled in, it must also be a name git accepts for a tag, by the
// rules of git check-ref-format, and not start with '-'. Doesn't run git.
bool isValidTagPattern(std::string_view pattern);

// Returns true when name is a valid environment variable name:
// ^[A-Za-z_][A-Za-z0-9_]*$.
bool isValidEnvName(std::string_view name);

// Returns true when step holds no non-whitespace character.
bool isBlankStep(std::string_view step);

// Normalizes a Target's cwd, or an entry of workspace.members, given in UTF-8.
// Returns the lexically normal relative path (empty for "." and the like), or
// std::nullopt when cwd has a root (absolute, or a root name such as C:) or
// climbs above the root.
std::optional<std::filesystem::path> normalizeCwd(std::string_view cwd);

// Returns true when path, an entry of a Target's inputs or outputs in UTF-8 and without
// the '!' of an entry that excludes, isn't empty, has no root (absolute, or a root name
// such as C:), and has ".." only after parts that are "." or ".." too. A '*' has no
// meaning here.
bool isValidEntryPath(std::string_view path);

// Returns true when every part of pattern, an entry of a Target's inputs in UTF-8, that
// holds "**" is exactly that.
bool hasOnlyWholeDoubleStars(std::string_view pattern);

}  // namespace notch

#endif  // NOTCH_PROJECT_RULES_H_
