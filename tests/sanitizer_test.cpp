#include <gtest/gtest.h>

#include <cstddef>
#include <limits>
#include <vector>

// These tests commit real bugs on purpose and expect the sanitizers to stop the
// program. If the asan preset ever loses its flags, they fail. EXPECT_DEATH runs
// the bug in a child process, so the test program itself survives.
// They are only compiled into the asan build.

TEST(SanitizerDeathTest, AddressSanitizerCatchesHeapOverflow) {
    std::vector<int> values(4);
    // volatile stops the compiler from spotting or removing the bad read.
    volatile std::size_t past_end = 4;
    volatile int sink = 0;
    EXPECT_DEATH(sink = values.data()[past_end], "heap-buffer-overflow");
    (void)sink;
}

TEST(SanitizerDeathTest, UndefinedBehaviorSanitizerCatchesSignedOverflow) {
    volatile int largest = std::numeric_limits<int>::max();
    volatile int sink = 0;
    EXPECT_DEATH(sink = largest + 1, "signed integer overflow");
    (void)sink;
}
