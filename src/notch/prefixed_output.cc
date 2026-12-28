#include "notch/prefixed_output.h"

#include <cstddef>
#include <ostream>
#include <string>
#include <string_view>

namespace notch {
namespace {

// Writes text as one prefixed line, in a single write.
void writeLine(std::ostream &stream, std::string_view prefix, std::string_view text) {
    std::string line;
    line.reserve(prefix.size() + text.size() + 1);
    line.append(prefix).append(text).push_back('\n');

    stream.write(line.data(), static_cast<std::streamsize>(line.size()));
}

}  // namespace

PrefixedOutput::PrefixedOutput(std::string_view name, std::size_t name_width, std::ostream &stream)
    : prefix_(name), stream_(stream) {
    if (prefix_.size() < name_width) {
        prefix_.resize(name_width, ' ');
    }

    prefix_ += " | ";
}

void PrefixedOutput::write(std::string_view bytes) {
    while (!bytes.empty()) {
        const std::size_t newline = bytes.find('\n');
        std::string_view text = bytes.substr(0, newline);

        // Only a byte that doesn't fit splits the line: a newline may still follow a full one.
        while (held_back_.size() + text.size() > kMaxLineSize) {
            const std::size_t room = kMaxLineSize - held_back_.size();
            held_back_.append(text.substr(0, room));
            text.remove_prefix(room);

            writeLine(stream_, prefix_, held_back_);
            held_back_.clear();
        }

        held_back_.append(text);
        if (newline == std::string_view::npos) return;

        writeLine(stream_, prefix_, held_back_);
        held_back_.clear();
        bytes.remove_prefix(newline + 1);
    }
}

void PrefixedOutput::finish() {
    if (held_back_.empty()) return;

    writeLine(stream_, prefix_, held_back_);
    held_back_.clear();
}

}  // namespace notch
