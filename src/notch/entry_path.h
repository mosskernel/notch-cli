#ifndef NOTCH_ENTRY_PATH_H_
#define NOTCH_ENTRY_PATH_H_

// Internal to notch_core: what the entries of a Target's inputs and outputs mean as
// paths. Everything here works on the text of a path: nothing looks at the disk or
// follows a symlink, so "..", also after a symlink, just drops the part before it.
// Comparing is case-sensitive on every platform.

#include <filesystem>
#include <string>
#include <string_view>

namespace notch {

// Returns the absolute, lexically normal path that entry stands for: entry below root,
// without empty parts, "." and "..", with native separators and without a separator
// at the end, unless it is the root of the filesystem. root is absolute.
//
// entry is UTF-8, relative, and written as in the Project file. Take the '!' off an
// excluding entry of inputs before the call: a '!' has no meaning here, since "!a" in
// outputs names a file. Nor has '*', so the parts of a pattern stay as they are, after
// those of root. "" and "." give root itself. The ".." of an entry may lead out of root.
std::filesystem::path resolveEntry(const std::filesystem::path &root, std::string_view entry);

// Returns whether path is folder itself or lies in it, at any depth. Compares part by
// part, so "dist2" isn't inside "dist". Both are absolute and lexically normal, such
// as resolveEntry gives; a separator at the end makes no difference.
//
// Two paths overlap when this holds for them in one order or the other.
bool isSameOrInside(const std::filesystem::path &path, const std::filesystem::path &folder);

// Returns path as it is written from root: UTF-8 with '/' between the parts, such as
// "src/a.ts", or "../../libs/a.ts" for one outside root, without a '/' at the end.
// Returns "." for root itself. Both are absolute and lexically normal, and on Windows on
// the same drive, which paths that start at the same root always are.
//
// Throws std::system_error on Windows when a name in path isn't valid Unicode. On Unix,
// the bytes of a name are given as they are.
std::string relativeText(const std::filesystem::path &path, const std::filesystem::path &root);

}  // namespace notch

#endif  // NOTCH_ENTRY_PATH_H_
