#include <gtest/gtest.h>

// Proves the toolchain works: compile as C++20, link GoogleTest, run under CTest.
TEST(Smoke, BuildsAsCpp20) { EXPECT_GE(__cplusplus, 202002L); }
