#define DMOD_ENABLE_REGISTRATION ON
#include "dmod_test.h"
#include "dmdsi_sequence.h"
#include <errno.h>

void dmod_test_setup(void)
{
}

void dmod_test_teardown(void)
{
}

DMOD_TEST_STEP(commands_with_and_without_parameters)
{
    const char *at = "11 E0:00 2A:00,01,02,1F";
    dmdsi_step_t step;
    DMOD_TEST_EXPECT_EQ(dmdsi_next_step(&at, &step), 1);
    DMOD_TEST_EXPECT_EQ(step.command, 0x11);
    DMOD_TEST_EXPECT_EQ(step.count, 0);
    DMOD_TEST_EXPECT_EQ(dmdsi_next_step(&at, &step), 1);
    DMOD_TEST_EXPECT_EQ(step.command, 0xE0);
    DMOD_TEST_EXPECT_EQ(step.count, 1);
    DMOD_TEST_EXPECT_EQ(dmdsi_next_step(&at, &step), 1);
    DMOD_TEST_EXPECT_EQ(step.count, 4);
    DMOD_TEST_EXPECT_EQ(step.params[3], 0x1F);
    DMOD_TEST_EXPECT_EQ(dmdsi_next_step(&at, &step), 0);
}

DMOD_TEST_STEP(pauses)
{
    const char *at = "  ~120  29 ";
    dmdsi_step_t step;
    DMOD_TEST_EXPECT_EQ(dmdsi_next_step(&at, &step), 1);
    DMOD_TEST_EXPECT_EQ(step.pause_ms, 120);
    DMOD_TEST_EXPECT_EQ(dmdsi_next_step(&at, &step), 1);
    DMOD_TEST_EXPECT_EQ(step.command, 0x29);
    DMOD_TEST_EXPECT_EQ(dmdsi_next_step(&at, &step), 0);
}

DMOD_TEST_STEP(wrong_lines_are_refused)
{
    static const char *const wrong[] = { "xx", "100", "E0:", "E0:1G", "~", "~0", "11;29" };
    for (unsigned i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++)
    {
        const char *at = wrong[i];
        dmdsi_step_t step;
        DMOD_TEST_EXPECT_EQ(dmdsi_next_step(&at, &step), -EINVAL);
    }
}
