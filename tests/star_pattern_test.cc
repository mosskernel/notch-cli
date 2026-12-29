#include "notch/star_pattern.h"

#include <filesystem>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace notch {
namespace {

bool matches(const std::string &pattern, const std::string &name) {
    return matchesStars(std::filesystem::path(pattern).native(), std::filesystem::path(name).native());
}

struct Case {
    std::string pattern;
    std::string name;
};

TEST(StarPatternTest, AStarStandsForAnyRunOfCharactersAlsoNone) {
    const std::vector<Case> cases = {
            {"*", ""},
            {"*", "a"},
            {"a*", "a"},
            {"*.ts", "a.b.ts"},
            {"a*c", "abcbc"},
            {"*ab*ab", "aabbabab"},
            {"a**b", "ab"},
            {"name", "name"},
    };
    for (const Case &tested : cases) {
        EXPECT_TRUE(matches(tested.pattern, tested.name)) << tested.pattern << ' ' << tested.name;
    }
}

TEST(StarPatternTest, ThePatternHasToMatchTheWholeName) {
    const std::vector<Case> cases = {
            {"", "a"},
            {"name", "names"},
            {"names", "name"},
            {"*.ts", "a.tsx"},
            {"a*c", "ab"},
            {"a*", "ba"},
            {"*ab*ab", "ab"},
            {"Name", "name"},
    };
    for (const Case &tested : cases) {
        EXPECT_FALSE(matches(tested.pattern, tested.name)) << tested.pattern << ' ' << tested.name;
    }
}

TEST(StarPatternTest, AStarMatchesADotAtTheStart) {
    EXPECT_TRUE(matches("*", ".hidden"));
}

}  // namespace
}  // namespace notch
