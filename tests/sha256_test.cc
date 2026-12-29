#include "notch/sha256.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

namespace notch {
namespace {

// As sha256sum writes it.
std::string toHex(const Sha256Digest &digest) {
    constexpr std::string_view kDigits = "0123456789abcdef";
    std::string hex;

    for (const std::uint8_t byte : digest) {
        hex += kDigits[byte >> 4];
        hex += kDigits[byte & 0xf];
    }

    return hex;
}

std::string hashOf(std::string_view bytes) {
    Sha256 sha256;
    sha256.update(bytes);

    return toHex(sha256.finish());
}

// Every byte value once, from 0 to 255.
std::string everyByte() {
    std::string bytes;

    for (int value = 0; value < 256; ++value) {
        bytes += static_cast<char>(value);
    }

    return bytes;
}

// The expected values are the published ones of NIST, or come from sha256sum.

constexpr std::string_view kHashOfNothing = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";
constexpr std::string_view kHashOfEveryByte = "40aff2e9d2d8922e47afd4648e6967497158785fbd1da870e7110266bf944880";

TEST(Sha256Test, ThePublishedVectorsAreRight) {
    EXPECT_EQ(hashOf("abc"), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    EXPECT_EQ(hashOf("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
              "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    EXPECT_EQ(hashOf("abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu"),
              "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1");
}

TEST(Sha256Test, TheEmptyInputHasAHash) {
    EXPECT_EQ(toHex(Sha256().finish()), kHashOfNothing);
    EXPECT_EQ(hashOf(""), kHashOfNothing);
}

// The padding and length fit in the last block up to 55 bytes, and take one more from 56.
TEST(Sha256Test, LengthsAroundTheEndOfABlockAreRight) {
    EXPECT_EQ(hashOf(std::string(55, 'a')), "9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318");
    EXPECT_EQ(hashOf(std::string(56, 'a')), "b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a");
    EXPECT_EQ(hashOf(std::string(63, 'a')), "7d3e74a05d7db15bce4ad9ec0658ea98e3f06eeecf16b4c6fff2da457ddc2f34");
    EXPECT_EQ(hashOf(std::string(64, 'a')), "ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb");
    EXPECT_EQ(hashOf(std::string(65, 'a')), "635361c48bb9eab14198e76ea8ab7f1a41685d6ad62aa9146d301d4f17eb0ae0");
}

TEST(Sha256Test, AMillionBytesAreRight) {
    EXPECT_EQ(hashOf(std::string(1'000'000, 'a')), "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

TEST(Sha256Test, EveryByteValueCounts) {
    EXPECT_EQ(hashOf(everyByte()), kHashOfEveryByte);
    EXPECT_EQ(hashOf(std::string_view("a\0b", 3)), "59b271ae1bbcb1d31d41929817f4b16fb439eb4f31520b5ad1d5ce98920a7138");
}

TEST(Sha256Test, PiecesOfOneSizeGiveTheSameHash) {
    const std::string bytes = everyByte();

    for (std::size_t size = 1; size <= bytes.size(); ++size) {
        Sha256 sha256;

        for (std::size_t start = 0; start < bytes.size(); start += size) {
            sha256.update(std::string_view(bytes).substr(start, size));
        }

        EXPECT_EQ(toHex(sha256.finish()), kHashOfEveryByte) << "in pieces of " << size;
    }
}

TEST(Sha256Test, PiecesOfDifferentSizesAndEmptyOnesGiveTheSameHash) {
    const std::string bytes = everyByte();
    std::string_view rest = bytes;
    Sha256 sha256;

    for (const std::size_t size : {0u, 1u, 62u, 0u, 1u, 0u, 65u, 3u, 124u, 0u}) {
        sha256.update(rest.substr(0, size));
        rest.remove_prefix(size);
    }

    ASSERT_TRUE(rest.empty());
    EXPECT_EQ(toHex(sha256.finish()), kHashOfEveryByte);
}

}  // namespace
}  // namespace notch
