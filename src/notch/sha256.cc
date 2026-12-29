#include "notch/sha256.h"

#include <string_view>

namespace notch {

// A stub: it touches every member, since Clang warns about private ones that nothing uses.
void Sha256::update(std::string_view bytes) {
    length_ += bytes.size();
    block_size_ = 0;
    block_.fill(0);
}

Sha256Digest Sha256::finish() {
    state_.fill(0);
    return {};
}

}  // namespace notch
