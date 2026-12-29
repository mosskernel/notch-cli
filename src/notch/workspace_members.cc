#include "notch/workspace_members.h"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "notch/project.h"
#include "notch/project_rules.h"
#include "notch/star_pattern.h"

namespace notch {
namespace {

// Folder names are compared as the platform stores them, since converting one
// to std::string can throw on Windows.
using NativeChar = std::filesystem::path::value_type;
using NativeString = std::filesystem::path::string_type;

constexpr NativeChar kDot = '.';

// True when folder holds a Project file: a regular file, or a symlink to one.
bool holdsProjectFile(const std::filesystem::path &folder) {
    std::error_code error;
    return std::filesystem::is_regular_file(folder / kProjectFileName, error);
}

// True when part, one part of a pattern, matches a folder's name. As in a
// shell, only a part that starts with '.' matches a name that does.
bool matchesPart(const NativeString &part, const NativeString &name) {
    if (name.starts_with(kDot) && !part.starts_with(kDot)) return false;

    return matchesStars(part, name);
}

// The names in folder that part matches, of files too. None when folder can't
// be listed.
std::vector<std::filesystem::path> matchingNames(const std::filesystem::path &folder, const NativeString &part) {
    std::vector<std::filesystem::path> names;
    std::error_code error;
    std::filesystem::directory_iterator entry(folder, error);
    for (; !error && entry != std::filesystem::directory_iterator(); entry.increment(error)) {
        const std::filesystem::path name = entry->path().filename();
        if (matchesPart(part, name.native())) {
            names.push_back(name);
        }
    }

    if (error) return {};

    return names;
}

// The folders below root that pattern, a normalized relative path, matches and
// that hold a Project file, sorted folder name by folder name.
std::vector<std::filesystem::path> matchingFolders(const std::filesystem::path &root, const std::filesystem::path &pattern) {
    std::vector<std::filesystem::path> folders = {std::filesystem::path()};
    for (const std::filesystem::path &part : pattern) {
        std::vector<std::filesystem::path> deeper;
        for (const std::filesystem::path &folder : folders) {
            // A part without '*' needs no listing, so its parent may be unlistable.
            if (part.native().find(kStar) == NativeString::npos) {
                deeper.push_back(folder / part);
                continue;
            }

            for (const std::filesystem::path &name : matchingNames(root / folder, part.native())) {
                deeper.push_back(folder / name);
            }
        }

        folders = std::move(deeper);
    }

    std::erase_if(folders, [&root](const std::filesystem::path &folder) { return !holdsProjectFile(root / folder); });

    // Paths compare part by part, not as text.
    std::sort(folders.begin(), folders.end());

    return folders;
}

// A MemberFolders without folders, for an invalid entry.
MemberFolders invalidMember(std::string_view entry, std::string_view reason) {
    return MemberFolders{{}, "member '" + std::string(entry) + "' " + std::string(reason)};
}

}  // namespace

MemberFolders memberFolders(const std::filesystem::path &root, std::string_view entry) {
    const std::optional<std::filesystem::path> path = normalizeCwd(entry);
    if (entry.empty() || !path) return invalidMember(entry, "must be a relative path inside the workspace root");
    if (entry.find("**") != std::string_view::npos) return invalidMember(entry, "must not contain '**'");
    if (entry.find('*') != std::string_view::npos) return MemberFolders{matchingFolders(root, *path), ""};
    if (!holdsProjectFile(root / *path)) return invalidMember(entry, "has no notch.toml");

    return MemberFolders{{*path}, ""};
}

}  // namespace notch
