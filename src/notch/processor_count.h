#ifndef NOTCH_PROCESSOR_COUNT_H_
#define NOTCH_PROCESSOR_COUNT_H_

// Internal to notch_core: how many Jobs `-j auto` stands for.

#include <cstddef>

namespace notch {

// The number of logical processors that notch may run on, or 1 when that isn't
// known. Never 0. On Linux and Windows, processors that notch is kept from, for
// example by taskset, don't count; macOS has no such limit, so there all of them do.
// Doesn't look at the CPU quota of a container. There is no upper limit: the caller
// applies the 1024 of `-j`. Throws nothing.
std::size_t processorCount();

}  // namespace notch

#endif  // NOTCH_PROCESSOR_COUNT_H_
