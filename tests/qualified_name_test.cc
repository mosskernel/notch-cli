#include "notch/qualified_name.h"

#include <optional>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

namespace notch {
namespace {

TEST(QualifiedNameTest, ParsesAProjectAndATarget) {
    const std::optional<QualifiedName> name = parseQualifiedName("core/build");

    EXPECT_EQ(name, (QualifiedName{"core", "build"}));
}

TEST(QualifiedNameTest, ParsesEveryCharacterThatNamesMayHold) {
    const std::optional<QualifiedName> name = parseQualifiedName("0my_lib-2/test:unit_a-1");

    EXPECT_EQ(name, (QualifiedName{"0my_lib-2", "test:unit_a-1"}));
}

TEST(QualifiedNameTest, APlainNameIsNotAQualifiedName) {
    EXPECT_EQ(parseQualifiedName("build"), std::nullopt);
    EXPECT_EQ(parseQualifiedName(""), std::nullopt);
}

TEST(QualifiedNameTest, AnEmptyPartIsRejected) {
    EXPECT_EQ(parseQualifiedName("/build"), std::nullopt);
    EXPECT_EQ(parseQualifiedName("core/"), std::nullopt);
    EXPECT_EQ(parseQualifiedName("/"), std::nullopt);
}

TEST(QualifiedNameTest, MoreThanOneSlashIsRejected) {
    EXPECT_EQ(parseQualifiedName("a/b/c"), std::nullopt);
    EXPECT_EQ(parseQualifiedName("core//build"), std::nullopt);
    EXPECT_EQ(parseQualifiedName("core/build/"), std::nullopt);
}

TEST(QualifiedNameTest, AnInvalidProjectNameIsRejected) {
    EXPECT_EQ(parseQualifiedName("Core/build"), std::nullopt);
    EXPECT_EQ(parseQualifiedName("../build"), std::nullopt);
    // ':' is allowed in a Target name only.
    EXPECT_EQ(parseQualifiedName("core:x/build"), std::nullopt);
}

TEST(QualifiedNameTest, AnInvalidTargetNameIsRejected) {
    EXPECT_EQ(parseQualifiedName("core/Build"), std::nullopt);
    EXPECT_EQ(parseQualifiedName("core/ build"), std::nullopt);
    EXPECT_EQ(parseQualifiedName("core/:build"), std::nullopt);
}

TEST(QualifiedNameTest, FormatsAsProjectSlashTarget) {
    EXPECT_EQ(formatQualifiedName({"core", "test:unit"}), "core/test:unit");
}

TEST(QualifiedNameTest, OrdersByProjectThenTarget) {
    EXPECT_LT((QualifiedName{"app", "test"}), (QualifiedName{"core", "build"}));
    EXPECT_LT((QualifiedName{"core", "build"}), (QualifiedName{"core", "test"}));
    EXPECT_LT((QualifiedName{"a", "x"}), (QualifiedName{"a-b", "x"}));
}

}  // namespace
}  // namespace notch
