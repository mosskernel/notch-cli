// notch/project.h is this file's own header. clang-format would move it
// into the project group, since its name differs from this file's.
// clang-format off
#include "notch/project.h"
// clang-format on

#include <filesystem>
#include <optional>
#include <system_error>

#include "notch/workspace.h"

namespace notch {
namespace {

// True when path is a regular file, or a symlink to one. An error, such as a
// folder notch may not read, counts as not there.
bool isDeclarationFile(const std::filesystem::path &path) {
    std::error_code error;
    return std::filesystem::is_regular_file(path, error);
}

// True when path exists with any type. .git is a directory in a repository
// and a file in a worktree or submodule.
bool isGitMarker(const std::filesystem::path &path) {
    std::error_code error;
    return std::filesystem::exists(std::filesystem::symlink_status(path, error));
}

}  // namespace

std::optional<std::filesystem::path> findProjectFile(const std::filesystem::path &start) {
    for (std::filesystem::path folder = start;; folder = folder.parent_path()) {
        const std::filesystem::path candidate = folder / kProjectFileName;
        if (isDeclarationFile(candidate)) return candidate;
        if (isGitMarker(folder / ".git")) return std::nullopt;
        if (folder.parent_path() == folder) return std::nullopt;
    }
}

std::optional<std::filesystem::path> findWorkspaceFile(const std::filesystem::path &start) {
    for (std::filesystem::path folder = start;; folder = folder.parent_path()) {
        const std::filesystem::path candidate = folder / kWorkspaceFileName;
        if (isDeclarationFile(candidate)) return candidate;
        if (folder.parent_path() == folder) return std::nullopt;
    }
}

}  // namespace notch
