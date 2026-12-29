#ifndef NOTCH_SHA256_H_
#define NOTCH_SHA256_H_

// Internal to notch_core: SHA-256 as in FIPS 180-4, to notice changes and not for
// security (ADR 0006). Pure: no I/O, and the same result on every platform.

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace notch {

// A SHA-256 hash, its first byte first, as the 64 hexadecimal digits of sha256sum show
// it from left to right.
using Sha256Digest = std::array<std::uint8_t, 32>;

// Works out the SHA-256 of bytes that come in pieces, without keeping them.
class Sha256 {
public:
    // Adds bytes after those of the earlier calls. How the input is split over calls
    // makes no difference. bytes may be empty and may hold NUL bytes. Throws nothing.
    void update(std::string_view bytes);

    // Returns the hash of all bytes added, that of the empty input when there are none.
    // The object isn't used again after this. Throws nothing.
    Sha256Digest finish();

private:
    // The hash value so far, which starts as the standard's H(0).
    std::array<std::uint32_t, 8> state_ = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                           0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    std::array<std::uint8_t, 64> block_ = {};  // starts with the bytes that don't fill a block yet
    std::size_t block_size_ = 0;               // how many bytes that is, less than 64 between calls
    std::uint64_t length_ = 0;                 // of the whole input so far, in bytes
};

}  // namespace notch

#endif  // NOTCH_SHA256_H_
