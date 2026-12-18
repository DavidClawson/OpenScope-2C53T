/*
 * Scope layout (scope_layout.c): the Softkeys setting Always / Auto-hide / Off.
 *
 *   1. Always is exactly the layout before the setting existed.
 *   2. Auto-hide: a press with the bar hidden acts on nothing; the next acts.
 *   3. Off: a press always acts; only a menu brings the bar up.
 *   4. The bar goes away after the hold time, and any key restarts it.
 *   5. Leaving a menu hides the bar at once.
 *   6. The time view's plot never changes height while the bar moves.
 *   7. Both heights: 8 divisions of 32 counts, grid exact, on the screen.
 *   8. The tick counter may wrap during the hold.
 *   9. The setting sits in old padding: record size and checksum offset are
 *      unchanged, so saved settings survive the update.
 */
#include "scope_layout.h"
#include "scope_geom.h"
#include "config.h"
#include <stddef.h>
#include <stdio.h>

static int failures, checks;
#define CHECK(c) do { checks++; if (!(c)) { failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define OV SCOPE_LAYOUT_OVERLAY

static void expect(scope_layout_kind_t k, bool shown, int h, int vis)
{
    (void)scope_layout_latch(k);
    CHECK(scope_bars_shown() == shown);
    CHECK(SCOPE_PLOT_H == h);
    CHECK(SCOPE_VIS_BOT == vis);
    CHECK(SCOPE_GRID_PX * SCOPE_GRID_DIVS == SCOPE_PLOT_H);
    CHECK((SCOPE_GRID_PX * 256 + h / 2) / h == 32);
    CHECK(SCOPE_PLOT_BOT <= LCD_HEIGHT);
    CHECK(!scope_layout_latch(k));          /* a second latch is not a change */
}

int main(void)
{
    /* 1 */
    CHECK(scope_bars_mode_get() == SCOPE_BARS_ALWAYS);
    for (int k = 0; k < 3; k++) expect((scope_layout_kind_t)k, true, 168, 186);
    CHECK(scope_bars_softkey(100));
    scope_bars_after_key(true, false, 100);
    expect(OV, true, 168, 186);
    CHECK(!scope_bars_expired(100000));     /* never closes a menu by itself */

    /* 2, 4, 6 */
    scope_bars_mode_set(SCOPE_BARS_AUTO);
    CHECK(scope_layout_latch(OV));
    expect(OV, false, 216, 234);
    CHECK(!scope_bars_softkey(1000));       /* brings the bar up, does not act */
    expect(OV, true, 216, 186);
    CHECK(scope_bars_softkey(2000));        /* acts */
    scope_bars_after_key(false, false, 2000);
    expect(OV, true, 216, 186);
    CHECK(!scope_bars_expired(2000 + SCOPE_BARS_HOLD_MS - 1));
    scope_bars_after_key(false, false, 6000);               /* an arrow key */
    CHECK(!scope_bars_expired(2000 + SCOPE_BARS_HOLD_MS));
    CHECK(scope_bars_expired(6000 + SCOPE_BARS_HOLD_MS));
    CHECK(!scope_bars_expired(6001 + SCOPE_BARS_HOLD_MS));  /* once */
    expect(OV, false, 216, 234);

    /* 5: CH1 opens a menu from hidden; Back hides */
    scope_bars_after_key(false, true, 20000);
    expect(OV, true, 216, 186);
    CHECK(scope_bars_softkey(20100));
    scope_bars_after_key(true, false, 20100);
    expect(OV, false, 216, 234);

    /* the other views resize; the waterfall keeps its bar */
    expect(SCOPE_LAYOUT_RESIZE, false, 216, 234);
    CHECK(!scope_bars_softkey(21000));
    expect(SCOPE_LAYOUT_RESIZE, true, 168, 186);
    scope_bars_hide();
    expect(SCOPE_LAYOUT_FIXED, true, 168, 186);

    /* 3 */
    scope_bars_mode_set(SCOPE_BARS_OFF);
    expect(OV, false, 216, 234);
    CHECK(scope_bars_softkey(30000));       /* Arrows: acts, no bar */
    scope_bars_after_key(false, false, 30000);
    expect(OV, false, 216, 234);
    CHECK(scope_bars_expired(30000 + SCOPE_BARS_HOLD_MS));  /* the arrows still go home */
    CHECK(scope_bars_softkey(40000));       /* Trigger: acts, its menu shows */
    scope_bars_after_key(false, true, 40000);
    expect(OV, true, 216, 186);
    CHECK(scope_bars_expired(40000 + SCOPE_BARS_HOLD_MS));
    expect(OV, false, 216, 234);

    /* 8 */
    scope_bars_mode_set(SCOPE_BARS_AUTO);
    CHECK(!scope_bars_softkey(0xFFFFFF00u));
    CHECK(!scope_bars_expired(0x10u));
    CHECK(scope_bars_expired(0xFFFFFF00u + SCOPE_BARS_HOLD_MS));

    /* out of range -> Always */
    scope_bars_mode_set((scope_bars_mode_t)99);
    CHECK(scope_bars_mode_get() == SCOPE_BARS_ALWAYS);

    /* 9: offsets of the v3 record before the field was added */
    CHECK(offsetof(device_config_t, siggen_waveform) == 21);
    CHECK(offsetof(device_config_t, scope_bars_mode) == 22);
    CHECK(offsetof(device_config_t, siggen_frequency) == 24);

    printf("test_scope_layout: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
