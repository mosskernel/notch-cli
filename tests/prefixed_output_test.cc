#include "notch/prefixed_output.h"

#include <cstddef>
#include <sstream>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

namespace notch {
namespace {

using namespace std::string_view_literals;

TEST(PrefixedOutputTest, EveryLineGetsTheNameInFront) {
    std::ostringstream stream;
    PrefixedOutput output("api", 3, stream);

    output.write("one\ntwo\n");

    EXPECT_EQ(stream.str(), "api | one\napi | two\n");
}

TEST(PrefixedOutputTest, NameIsPaddedToTheWidth) {
    std::ostringstream stream;
    PrefixedOutput output("api", 8, stream);

    output.write("one\n");

    EXPECT_EQ(stream.str(), "api      | one\n");
}

TEST(PrefixedOutputTest, NameLongerThanTheWidthIsWrittenWhole) {
    std::ostringstream stream;
    PrefixedOutput output("frontend", 3, stream);

    output.write("one\n");

    EXPECT_EQ(stream.str(), "frontend | one\n");
}

TEST(PrefixedOutputTest, NameIsCopied) {
    std::ostringstream stream;
    std::string name = "api";
    PrefixedOutput output(name, 3, stream);

    name = "web";
    output.write("one\n");

    EXPECT_EQ(stream.str(), "api | one\n");
}

TEST(PrefixedOutputTest, EmptyLineIsJustThePrefix) {
    std::ostringstream stream;
    PrefixedOutput output("api", 3, stream);

    output.write("\n\none\n");

    EXPECT_EQ(stream.str(), "api | \napi | \napi | one\n");
}

TEST(PrefixedOutputTest, CarriageReturnsAndNulBytesAreKept) {
    std::ostringstream stream;
    PrefixedOutput output("api", 3, stream);

    output.write("one\r\n\0t\0wo\0\n"sv);

    EXPECT_EQ(stream.str(), "api | one\r\napi | \0t\0wo\0\n"sv);
}

TEST(PrefixedOutputTest, IncompleteLineIsHeldBackUntilItsNewline) {
    std::ostringstream stream;
    PrefixedOutput output("api", 3, stream);

    output.write("one\ntw");
    output.write("");
    EXPECT_EQ(stream.str(), "api | one\n");

    output.write("o");
    output.write("\nthree");
    EXPECT_EQ(stream.str(), "api | one\napi | two\n");
}

TEST(PrefixedOutputTest, LinesOfObjectsThatShareAStreamDoNotMix) {
    std::ostringstream stream;
    PrefixedOutput api("api", 3, stream);
    PrefixedOutput web("web", 3, stream);

    api.write("on");
    web.write("tw");
    api.write("e\n");
    web.write("o\n");

    EXPECT_EQ(stream.str(), "api | one\nweb | two\n");
}

TEST(PrefixedOutputTest, FinishEndsTheHeldBackTextWithANewline) {
    std::ostringstream stream;
    PrefixedOutput output("api", 3, stream);

    output.write("one\ntwo");
    output.finish();

    EXPECT_EQ(stream.str(), "api | one\napi | two\n");
}

TEST(PrefixedOutputTest, FinishWritesNothingWhenNothingIsHeldBack) {
    std::ostringstream stream;
    PrefixedOutput output("api", 3, stream);

    output.finish();
    EXPECT_EQ(stream.str(), "");

    output.write("one\n");
    output.finish();
    EXPECT_EQ(stream.str(), "api | one\n");
}

TEST(PrefixedOutputTest, FinishMayBeRepeatedAndFollowedByANewLine) {
    std::ostringstream stream;
    PrefixedOutput output("api", 3, stream);

    output.write("one");
    output.finish();
    output.finish();
    output.write("two\n");

    EXPECT_EQ(stream.str(), "api | one\napi | two\n");
}

// Compares with EXPECT_TRUE where the text is long, to keep a failure readable.

TEST(PrefixedOutputTest, LineJustBelowAndOfTheLongestSizeIsOneLine) {
    for (const std::size_t size : {kMaxLineSize - 1, kMaxLineSize}) {
        std::ostringstream stream;
        PrefixedOutput output("api", 3, stream);
        const std::string text(size, 'x');

        output.write(text + "\n");

        EXPECT_TRUE(stream.str() == "api | " + text + "\n") << size;
    }
}

TEST(PrefixedOutputTest, LineOfTheLongestSizeIsOneLineHoweverItIsSplit) {
    const std::string text(kMaxLineSize, 'x');
    const std::string bytes = text + "\n";

    for (const std::size_t split : {std::size_t{1}, kMaxLineSize - 1, kMaxLineSize}) {
        std::ostringstream stream;
        PrefixedOutput output("api", 3, stream);

        output.write(std::string_view(bytes).substr(0, split));
        EXPECT_EQ(stream.str().size(), 0U) << split;

        output.write(std::string_view(bytes).substr(split));
        EXPECT_TRUE(stream.str() == "api | " + bytes) << split;
    }
}

TEST(PrefixedOutputTest, TextOfTheLongestSizeIsOneLineAfterFinish) {
    std::ostringstream stream;
    PrefixedOutput output("api", 3, stream);
    const std::string text(kMaxLineSize, 'x');

    output.write(text);
    output.finish();

    EXPECT_TRUE(stream.str() == "api | " + text + "\n");
}

TEST(PrefixedOutputTest, OneByteMoreThanTheLongestSizeGivesTwoLines) {
    const std::string text(kMaxLineSize, 'x');
    const std::string bytes = text + "y\n";

    for (const std::size_t split : {std::size_t{0}, std::size_t{1}, kMaxLineSize, kMaxLineSize + 1}) {
        std::ostringstream stream;
        PrefixedOutput output("api", 3, stream);

        output.write(std::string_view(bytes).substr(0, split));
        output.write(std::string_view(bytes).substr(split));

        EXPECT_TRUE(stream.str() == "api | " + text + "\napi | y\n") << split;
    }
}

TEST(PrefixedOutputTest, FullLineIsWrittenAsSoonAsOneMoreByteArrives) {
    std::ostringstream stream;
    PrefixedOutput output("api", 3, stream);
    const std::string text(kMaxLineSize, 'x');

    output.write(text);
    EXPECT_EQ(stream.str().size(), 0U);

    output.write("y");
    EXPECT_TRUE(stream.str() == "api | " + text + "\n");
}

TEST(PrefixedOutputTest, ThreeTimesTheLongestSizeInOneCallGivesThreeLines) {
    std::ostringstream stream;
    PrefixedOutput output("api", 3, stream);
    const std::string first(kMaxLineSize, 'a');
    const std::string second(kMaxLineSize, 'b');
    const std::string third(kMaxLineSize, 'c');

    output.write(first + second + third + "\n");

    EXPECT_TRUE(stream.str() == "api | " + first + "\napi | " + second + "\napi | " + third + "\n");
}

}  // namespace
}  // namespace notch
