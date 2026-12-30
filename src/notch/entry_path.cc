#include "notch/entry_path.h"

#include <algorithm>
#include <filesystem>
#include <string>
#include <string_view>

namespace notch {
namespace {

// path without the separator at its end, unless it is the root of the filesystem.
std::filesystem::path withoutFinalSeparator(const std::filesystem::path &path) {
    return path.has_relative_path() && !path.has_filename() ? path.parent_path() : path;
}

}  // namespace

std::filesystem::path resolveEntry(const std::filesystem::path &root, std::string_view entry) {
    // A path made from a plain string would be read in the ANSI code page on Windows.
    const std::filesystem::path relative(std::u8string(entry.begin(), entry.end()));

    return withoutFinalSeparator((root / relative).lexically_normal());
}

bool isSameOrInside(const std::filesystem::path &path, const std::filesystem::path &folder) {
    const std::filesystem::path outer = withoutFinalSeparator(folder);

    return std::mismatch(outer.begin(), outer.end(), path.begin(), path.end()).first == outer.end();
}

std::string relativeText(const std::filesystem::path &path, const std::filesystem::path &root) {
    const std::filesystem::path relative = withoutFinalSeparator(path).lexically_relative(withoutFinalSeparator(root));
    const std::u8string text = relative.generic_u8string();

    return std::string(text.begin(), text.end());
}

}  // namespace notch
