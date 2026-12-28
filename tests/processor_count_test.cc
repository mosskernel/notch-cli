#include "notch/processor_count.h"

#include <gtest/gtest.h>

namespace notch {
namespace {

TEST(ProcessorCountTest, IsAtLeastOne) {
    EXPECT_GE(processorCount(), 1U);
}

}  // namespace
}  // namespace notch
