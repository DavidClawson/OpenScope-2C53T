/*
 * Host unit test for soundlight.c: brightness floor (25%), ceiling (100%),
 * step/wrap in both directions (including LEFT at 100%), sound gate, and
 * config apply/capture clamping.
 */

#include "soundlight.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    /* Clamping: 0 and values < 25 clamp to 25; > 100 clamps to 100. */
    soundlight_set_brightness(0);
    assert(soundlight_get_brightness() == SOUNDLIGHT_BRIGHTNESS_MIN);
    soundlight_set_brightness(10);
    assert(soundlight_get_brightness() == SOUNDLIGHT_BRIGHTNESS_MIN);
    soundlight_set_brightness(24);
    assert(soundlight_get_brightness() == SOUNDLIGHT_BRIGHTNESS_MIN);
    soundlight_set_brightness(25);
    assert(soundlight_get_brightness() == 25u);
    soundlight_set_brightness(255);
    assert(soundlight_get_brightness() == 100u);

    /* LEFT at 100% must step down (regression check for review point 2). */
    soundlight_adjust(0, -1);
    assert(soundlight_get_brightness() == 80u);
    soundlight_adjust(0, -1);
    assert(soundlight_get_brightness() == 60u);
    soundlight_adjust(0, -1);
    assert(soundlight_get_brightness() == 40u);
    soundlight_adjust(0, -1);
    assert(soundlight_get_brightness() == 25u);
    /* LEFT at 25% wraps to 100%, never 0%. */
    soundlight_adjust(0, -1);
    assert(soundlight_get_brightness() == 100u);

    /* RIGHT wraps 100 -> 25 -> 40 -> 60 -> 80 -> 100. */
    soundlight_adjust(0, +1);
    assert(soundlight_get_brightness() == 25u);
    soundlight_adjust(0, +1);
    assert(soundlight_get_brightness() == 40u);
    soundlight_adjust(0, +1);
    assert(soundlight_get_brightness() == 60u);
    soundlight_adjust(0, +1);
    assert(soundlight_get_brightness() == 80u);
    soundlight_adjust(0, +1);
    assert(soundlight_get_brightness() == 100u);

    /* Arbitrary shell-set value steps cleanly to adjacent stop. */
    soundlight_set_brightness(50);
    soundlight_adjust(0, +1);
    assert(soundlight_get_brightness() == 60u);
    soundlight_set_brightness(50);
    soundlight_adjust(0, -1);
    assert(soundlight_get_brightness() == 40u);

    /* Sound toggle + beep_ok gate. */
    soundlight_set_sound(true);
    assert(soundlight_get_sound() && soundlight_beep_ok());
    soundlight_adjust(1, +1);
    assert(!soundlight_get_sound() && !soundlight_beep_ok());
    soundlight_adjust(1, -1);
    assert(soundlight_get_sound() && soundlight_beep_ok());

    /* Persisted record with 0% brightness restores clamped to 25%. */
    device_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.display_brightness = 0;
    cfg.sound_enabled = 0;
    soundlight_apply(&cfg);
    assert(soundlight_get_brightness() == SOUNDLIGHT_BRIGHTNESS_MIN);
    assert(!soundlight_get_sound());

    device_config_t out;
    memset(&out, 0, sizeof(out));
    soundlight_capture(&out);
    assert(out.display_brightness == SOUNDLIGHT_BRIGHTNESS_MIN);
    assert(out.sound_enabled == 0);

    printf("test_soundlight: ALL PASS\n");
    return 0;
}
