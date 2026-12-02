#include "unity.h"
#include "../src/input_seat.c"

static void only_verified_input_on_the_current_seat_is_admitted(void)
{
    TEST_ASSERT_TRUE(matches_metadata("seat0", TRUE, "input", NULL));
    TEST_ASSERT_TRUE(matches_metadata("seat-studio", TRUE, "input", "seat-studio"));
    TEST_ASSERT_FALSE(matches_metadata("seat0", TRUE, "input", "seat-studio"));
    TEST_ASSERT_FALSE(matches_metadata("seat-studio", TRUE, "input", NULL));
    TEST_ASSERT_FALSE(matches_metadata("seat0", FALSE, "input", NULL));
    TEST_ASSERT_FALSE(matches_metadata("seat0", TRUE, NULL, NULL));
    TEST_ASSERT_FALSE(matches_metadata("seat0", TRUE, "drm", "seat0"));
    TEST_ASSERT_FALSE(seekey_input_seat_matches(NULL, 0));
}

int run_input_seat_tests(void)
{
    UnityBegin("test_input_seat.c");
    RUN_TEST(only_verified_input_on_the_current_seat_is_admitted);
    return UnityEnd();
}
