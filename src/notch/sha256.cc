#include "notch/sha256.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace notch {
namespace {

using State = std::array<std::uint32_t, 8>;
using Block = std::array<std::uint8_t, 64>;

// Where the length of the input starts in the last block.
constexpr std::size_t kLengthStart = 56;

// The constants K of the standard, section 4.2.2.
constexpr std::array<std::uint32_t, 64> kRoundConstants = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

// The block as big-endian words, followed by those that the standard derives from them.
std::array<std::uint32_t, 64> messageSchedule(const Block &block) {
    std::array<std::uint32_t, 64> words = {};

    for (std::size_t i = 0; i < block.size(); ++i) {
        words[i / 4] = (words[i / 4] << 8) | block[i];
    }

    for (std::size_t i = 16; i < words.size(); ++i) {
        const std::uint32_t early = words[i - 15];
        const std::uint32_t late = words[i - 2];
        const std::uint32_t sigma0 = std::rotr(early, 7) ^ std::rotr(early, 18) ^ (early >> 3);
        const std::uint32_t sigma1 = std::rotr(late, 17) ^ std::rotr(late, 19) ^ (late >> 10);

        words[i] = words[i - 16] + sigma0 + words[i - 7] + sigma1;
    }

    return words;
}

// Works a full block into state, as in section 6.2.2 of the standard, with its names.
void addBlock(State &state, const Block &block) {
    const std::array<std::uint32_t, 64> words = messageSchedule(block);
    auto [a, b, c, d, e, f, g, h] = state;

    for (std::size_t i = 0; i < words.size(); ++i) {
        const std::uint32_t sum1 = std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25);
        const std::uint32_t choice = (e & f) ^ (~e & g);
        const std::uint32_t t1 = h + sum1 + choice + kRoundConstants[i] + words[i];
        const std::uint32_t sum0 = std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22);
        const std::uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
        const std::uint32_t t2 = sum0 + majority;

        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }

    const State worked = {a, b, c, d, e, f, g, h};
    for (std::size_t i = 0; i < state.size(); ++i) {
        state[i] += worked[i];
    }
}

}  // namespace

void Sha256::update(std::string_view bytes) {
    length_ += bytes.size();

    while (!bytes.empty()) {
        const std::size_t taken = std::min(bytes.size(), block_.size() - block_size_);
        for (std::size_t i = 0; i < taken; ++i) {
            block_[block_size_ + i] = static_cast<std::uint8_t>(bytes[i]);
        }

        block_size_ += taken;
        bytes.remove_prefix(taken);

        if (block_size_ == block_.size()) {
            addBlock(state_, block_);
            block_size_ = 0;
        }
    }
}

Sha256Digest Sha256::finish() {
    // A 1 bit, zeros to the end of a block, and in its last 8 bytes the length in bits.
    block_[block_size_++] = 0x80;
    std::fill(block_.begin() + static_cast<std::ptrdiff_t>(block_size_), block_.end(), std::uint8_t{0});

    if (block_size_ > kLengthStart) {
        addBlock(state_, block_);
        block_.fill(0);
    }

    const std::uint64_t bits = length_ * 8;
    for (std::size_t i = 0; i < 8; ++i) {
        block_[kLengthStart + i] = static_cast<std::uint8_t>(bits >> (56 - 8 * i));
    }
    addBlock(state_, block_);

    Sha256Digest digest = {};
    for (std::size_t i = 0; i < digest.size(); ++i) {
        digest[i] = static_cast<std::uint8_t>(state_[i / 4] >> (24 - 8 * (i % 4)));
    }

    return digest;
}

}  // namespace notch
