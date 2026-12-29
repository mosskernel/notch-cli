#include "notch/processor_count.h"

#include <cstddef>

#include <gtest/gtest.h>

#ifdef __linux__
#include "affinity_test_support.h"
#endif

namespace notch {
namespace {

TEST(ProcessorCountTest, IsAtLeastOne) {
    EXPECT_GE(processorCount(), 1U);
}

#ifdef __linux__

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
