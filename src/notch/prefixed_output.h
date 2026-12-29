#ifndef NOTCH_PREFIXED_OUTPUT_H_
#define NOTCH_PREFIXED_OUTPUT_H_

// Internal to notch_core: how output that goes through notch is shown: that of the
// Targets that a Parallel Target lists, of every Target in a run with -j or that needs a
// Service, and of the last ready check of a Service that wasn't ready in time.

#include <cstddef>
#include <ostream>
#include <string>
#include <string_view>

namespace notch {

// The longest text that is written as one line, in bytes, without its prefix and
// its newline.
constexpr std::size_t kMaxLineSize = 64 * 1024;

// Turns the bytes of the stdout or stderr of one Step or ready check into prefixed
// lines: "<name>", spaces up to name_width, " | ", the text and a newline.
//
// The text is kept byte for byte, NUL bytes and a '\r' before the newline
// included. An empty line is just the prefix, which then ends in a space. A line is
// written once it is complete, in one go, so lines of different objects that share
// a stream never mix. At most kMaxLineSize bytes are held back: a longer line is
// split into lines of kMaxLineSize bytes, and one with what is left. Exactly
// kMaxLineSize bytes and then a newline are one line, however the bytes are split
// over calls.
//
// Failing to write isn't reported here: look at the state of the stream.
class PrefixedOutput {
public:
    // name is the Target's name as the run shows it, and is copied. name_width is
    // the width to pad it to, in bytes; a longer name is written whole. stream must
    // outlive this object.
    PrefixedOutput(std::string_view name, std::size_t name_width, std::ostream &stream);

    // Takes the next bytes, which may be empty and may end anywhere in a line.
    // Writes every line that is complete, and holds the rest back. Doesn't flush.
    void write(std::string_view bytes);

    // Writes the text that is held back as a line, with a newline added, or nothing
    // when there is none. Doesn't flush. May be repeated, and write may be called
    // after it: that starts a new line.
    void finish();

private:
    std::string prefix_;  // "<name>", padding and " | "
    std::ostream &stream_;
    std::string held_back_;  // the start of a line that isn't complete, at most kMaxLineSize bytes
};

}  // namespace notch

#endif  // NOTCH_PREFIXED_OUTPUT_H_
