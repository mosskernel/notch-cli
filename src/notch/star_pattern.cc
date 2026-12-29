#include "notch/star_pattern.h"

#include <cstddef>
#include <filesystem>

namespace notch {

// On a mismatch, the last '*' takes one more character.
bool matchesStars(const std::filesystem::path::string_type &pattern, const std::filesystem::path::string_type &name) {
    std::size_t p = 0;
    std::size_t n = 0;
    std::size_t last_star = std::filesystem::path::string_type::npos;
    std::size_t star_end = 0;  // where in name the run of the last '*' ends

    while (n < name.size()) {
        if (p < pattern.size() && pattern[p] == kStar) {
            last_star = p++;
            star_end = n;
        } else if (p < pattern.size() && pattern[p] == name[n]) {
            ++p;
            ++n;
        } else if (last_star != std::filesystem::path::string_type::npos) {
            p = last_star + 1;
            n = ++star_end;
        } else {
            return false;
        }
    }

    return pattern.find_first_not_of(kStar, p) == std::filesystem::path::string_type::npos;
}

}  // namespace notch
