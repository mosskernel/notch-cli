#ifndef NOTCH_WORKSPACE_MEMBERS_H_
#define NOTCH_WORKSPACE_MEMBERS_H_

// Internal to notch_core: finds the folders that the entries of
// workspace.members stand for.

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace notch {

// What one entry of workspace.members stands for.
struct MemberFolders {
    std::vector<std::filesystem::path> folders;  // relative to the Workspace root, normalized, in order; an empty path is the root itself
    std::string problem;                         // the diagnostic message; empty when the entry is valid
};

// Returns the folders that entry, one string of workspace.members, stands for.
// root is the absolute Workspace root. Every folder returned holds a
// notch.toml that is a regular file or a symlink to one; its content isn't
// read.
//
// An entry is a relative path with '/' separators. Without '*' it is a path,
// and stands for that one folder; "." is the root. With '*' it is a pattern,
// and stands for every matching folder that holds a notch.toml, which may be
// none. '*' matches any run of characters, also an empty one, within one folder
// name, and may stand in any part of the entry. As in a shell, a name that
// starts with '.' matches only a part that itself starts with '.'. Matching is
// case-sensitive and follows symlinks to folders. A folder that is missing or
// can't be listed matches nothing. Matches are sorted folder name by folder
// name. Two of them can be the same folder on disk through a symlink; the
// caller drops those.
//
// An invalid entry gives no folders and the first of these problems that
// applies:
// - it is empty, absolute, or, normalized, outside the root: "member '<entry>'
//   must be a relative path inside the workspace root"
// - it holds "**": "member '<entry>' must not contain '**'"
// - it is a path whose folder holds no notch.toml, or doesn't exist:
//   "member '<entry>' has no notch.toml"
MemberFolders memberFolders(const std::filesystem::path &root, std::string_view entry);

}  // namespace notch

#endif  // NOTCH_WORKSPACE_MEMBERS_H_
