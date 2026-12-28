#include "notch/prefixed_output.h"

#include <cstddef>
#include <ostream>
#include <string_view>

namespace notch {

PrefixedOutput::PrefixedOutput(std::string_view /*name*/, std::size_t /*name_width*/, std::ostream &stream)
    : stream_(stream) {
}

void PrefixedOutput::write(std::string_view /*bytes*/) {
    // Not built yet. Clang rejects a private member that nothing uses.
    static_cast<void>(stream_);
}

void PrefixedOutput::finish() {
}

}  // namespace notch
