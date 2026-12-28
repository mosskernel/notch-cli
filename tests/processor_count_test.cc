#include "notch/processor_count.h"

#ifdef __linux__
#include <sched.h>
#endif

#include <cstddef>

#include <gtest/gtest.h>

namespace notch {
namespace {

TEST(ProcessorCountTest, IsAtLeastOne) {
    EXPECT_GE(processorCount(), 1U);
}

#ifdef __linux__

// Puts the calling thread's affinity back when it goes out of scope.
class ScopedAffinity {
public:
    ScopedAffinity() {
        CPU_ZERO(&original_);
        ok_ = sched_getaffinity(0, sizeof(original_), &original_) == 0;
    }

    ScopedAffinity(const ScopedAffinity &) = delete;
    ScopedAffinity &operator=(const ScopedAffinity &) = delete;

    ~ScopedAffinity() {
        if (ok_) sched_setaffinity(0, sizeof(original_), &original_);
    }

    // Whether the original affinity could be read.
    bool ok() const { return ok_; }

    // How many processors the original affinity allows.
    std::size_t size() const { return static_cast<std::size_t>(CPU_COUNT(&original_)); }

    // Limits the thread to the first count processors of the original affinity.
    // Returns false when that fails.
    bool limitTo(std::size_t count) {
        cpu_set_t limited;
        CPU_ZERO(&limited);
        std::size_t added = 0;
        for (std::size_t cpu = 0; cpu < CPU_SETSIZE && added < count; ++cpu) {
            if (!CPU_ISSET(cpu, &original_)) continue;

            CPU_SET(cpu, &limited);
            ++added;
        }

        return sched_setaffinity(0, sizeof(limited), &limited) == 0;
    }

private:
    cpu_set_t original_;
    bool ok_ = false;
};

TEST(ProcessorCountTest, CountsOnlyTheProcessorsThatNotchMayRunOn) {
    ScopedAffinity affinity;
    if (!affinity.ok()) GTEST_SKIP() << "the affinity can't be read";

    EXPECT_EQ(processorCount(), affinity.size());

    for (std::size_t count = 1; count <= affinity.size() && count <= 3; ++count) {
        ASSERT_TRUE(affinity.limitTo(count));

        EXPECT_EQ(processorCount(), count);
    }
}

#endif

}  // namespace
}  // namespace notch
