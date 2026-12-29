#ifndef NOTCH_STAR_PATTERN_H_
#define NOTCH_STAR_PATTERN_H_

// Internal to notch_core: matches one name, of a file or folder, against a pattern with
// '*'. Names are compared as the platform stores them, since converting one to
// std::string can throw on Windows.

#include <filesystem>

namespace notch {

// The character that stands for any run of characters in a pattern, also for none.
constexpr std::filesystem::path::value_type kStar = '*';

// Returns whether pattern matches all of name. A '.' at the start of name is a character
// like any other: a caller for which '*' leaves out hidden names checks that itself.
bool matchesStars(const std::filesystem::path::string_type &pattern, const std::filesystem::path::string_type &name);

}  // namespace notch

#endif  // NOTCH_STAR_PATTERN_H_
