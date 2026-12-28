#include "notch/processor_count.h"

#if defined(__linux__)
#include <sched.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <bit>
#include <cstddef>
#include <thread>

namespace notch {
namespace {

// The number of processors in notch's affinity, or 0 when that can't be read.
// std::thread::hardware_concurrency() may count processors outside it.
std::size_t allowedProcessorCount() {
#if defined(__linux__)
    // Fails with EINVAL when the kernel supports more processors than fit in the set.
    cpu_set_t allowed;
    CPU_ZERO(&allowed);
    if (sched_getaffinity(0, sizeof(allowed), &allowed) != 0) return 0;

    return static_cast<std::size_t>(CPU_COUNT(&allowed));
#elif defined(_WIN32)
    // Gives masks of 0 when notch's threads are in more than one processor group.
    DWORD_PTR allowed = 0;
    DWORD_PTR system_wide = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &allowed, &system_wide) == 0) return 0;

    return static_cast<std::size_t>(std::popcount(allowed));
#else
    return 0;
#endif
}

}  // namespace

std::size_t processorCount() {
    const std::size_t allowed = allowedProcessorCount();
    if (allowed != 0) return allowed;

    return std::max<std::size_t>(std::thread::hardware_concurrency(), 1);
}

}  // namespace notch
