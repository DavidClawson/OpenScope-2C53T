/*
 * Host test for the auto power-off timer (src/util/auto_off.c).
 *
 * Covers: no power-off before the interval, the 30 s warning window, the
 * power-off at the interval, a kick restarting it, Off never expiring, a
 * pause (USB host) holding the timer at a fresh start, the 32-bit tick
 * wrap, and the option list (snapping, stepping, labels).
 */

#include "auto_off.h"

#include <stdio.h>
#include <string.h>

static int g_fail;

#define CHECK(cond, msg) do { \
    if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); g_fail++; } \
} while (0)

#define MIN_MS 60000u

static void test_interval_and_warning(void)
{
    auto_off_set_mins(5);
    auto_off_kick(1000u);
    uint32_t left = 0;

    CHECK(auto_off_check(1000u, false, &left) == AUTO_OFF_RUN, "fresh start runs");
    CHECK(left == 5u * MIN_MS, "full interval left");

    const uint32_t warn_at = 1000u + 5u * MIN_MS - AUTO_OFF_WARN_MS;
    CHECK(auto_off_check(warn_at - 1u, false, NULL) == AUTO_OFF_RUN, "1 ms before warning");
    CHECK(auto_off_check(warn_at, false, &left) == AUTO_OFF_WARN, "warning starts at T-30 s");
    CHECK(left == AUTO_OFF_WARN_MS, "30 s left at warning start");

    const uint32_t off_at = 1000u + 5u * MIN_MS;
    CHECK(auto_off_check(off_at - 1u, false, &left) == AUTO_OFF_WARN, "still warning at T-1 ms");
    CHECK(left == 1u, "1 ms left");
    CHECK(auto_off_check(off_at, false, &left) == AUTO_OFF_NOW, "off at T");
    CHECK(left == 0u, "nothing left at T");
    CHECK(auto_off_check(off_at + 10u * MIN_MS, false, NULL) == AUTO_OFF_NOW, "still off later");
}

static void test_kick(void)
{
    auto_off_set_mins(10);
    auto_off_kick(0u);
    CHECK(!auto_off_kick(5u * MIN_MS), "kick mid-interval is not a cancelled warning");
    CHECK(auto_off_check(5u * MIN_MS + 10u * MIN_MS - 1u, false, NULL) == AUTO_OFF_WARN,
          "the kick restarted the interval");
    CHECK(auto_off_check(5u * MIN_MS + 10u * MIN_MS, false, NULL) == AUTO_OFF_NOW,
          "and it expires a full interval after the kick");

    auto_off_kick(0u);
    CHECK(auto_off_kick(10u * MIN_MS - 5000u), "kick inside the warning cancels it");
    CHECK(auto_off_check(10u * MIN_MS, false, NULL) == AUTO_OFF_RUN, "and the timer restarts");

    auto_off_kick(0u);
    CHECK(auto_off_kick(11u * MIN_MS), "kick after expiry (not yet acted) counts as warning");
}

static void test_off_setting(void)
{
    auto_off_set_mins(0);
    auto_off_kick(0u);
    uint32_t left = 123u;
    CHECK(auto_off_check(1000u * MIN_MS, false, &left) == AUTO_OFF_RUN, "Off never expires");
    CHECK(left == 0u, "Off reports nothing left");
    CHECK(!auto_off_kick(1000u * MIN_MS), "Off never warns");
}

static void test_pause(void)
{
    auto_off_set_mins(5);
    auto_off_kick(0u);
    CHECK(auto_off_check(60u * MIN_MS, true, NULL) == AUTO_OFF_RUN, "paused never expires");
    /* Unplugged at 60 min: a full interval from there, not an instant off. */
    CHECK(auto_off_check(60u * MIN_MS + 1u, false, NULL) == AUTO_OFF_RUN,
          "unpause starts a fresh interval");
    CHECK(auto_off_check(65u * MIN_MS, false, NULL) == AUTO_OFF_NOW,
          "and expires a full interval after the unpause");

    /* Negative control: the same timeline without the pause expires. */
    auto_off_kick(0u);
    CHECK(auto_off_check(60u * MIN_MS + 1u, false, NULL) == AUTO_OFF_NOW,
          "without the pause it would have expired");
}

static void test_tick_wrap(void)
{
    auto_off_set_mins(5);
    const uint32_t start = 0xFFFFFFFFu - 1000u;
    auto_off_kick(start);
    CHECK(auto_off_check(start + 2000u, false, NULL) == AUTO_OFF_RUN, "no off just after wrap");
    CHECK(auto_off_check(start + 5u * MIN_MS, false, NULL) == AUTO_OFF_NOW,
          "expires on time across the wrap");
}

static void test_options(void)
{
    CHECK(auto_off_option_count() == 6u, "six options");
    static const uint8_t want[] = { 0, 5, 10, 15, 30, 60 };
    for (uint8_t i = 0; i < 6; i++) CHECK(auto_off_option(i) == want[i], "option list");

    auto_off_set_mins(15);
    CHECK(auto_off_mins() == 15u && strcmp(auto_off_label(), "15 min") == 0, "set 15");

    auto_off_set_mins(7);
    CHECK(auto_off_mins() == AUTO_OFF_DEFAULT_MINS, "unknown value snaps to the default, not Off");
    auto_off_set_mins(255);
    CHECK(auto_off_mins() == AUTO_OFF_DEFAULT_MINS, "erased byte snaps to the default");

    auto_off_set_mins(60);
    auto_off_step(+1);
    CHECK(auto_off_mins() == 0u && strcmp(auto_off_label(), "Off") == 0, "60 -> Off wraps");
    auto_off_step(-1);
    CHECK(auto_off_mins() == 60u, "Off <- 60 wraps back");
    auto_off_step(-1);
    CHECK(auto_off_mins() == 30u && auto_off_index() == 4u, "60 -> 30 stepping down");
}

int main(void)
{
    test_interval_and_warning();
    test_kick();
    test_off_setting();
    test_pause();
    test_tick_wrap();
    test_options();

    if (g_fail) {
        printf("test_auto_off: %d FAILED\n", g_fail);
        return 1;
    }
    printf("test_auto_off: all passed\n");
    return 0;
}
