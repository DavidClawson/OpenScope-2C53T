/*
 * Scope softkeys -- softkey UI P2 (docs/specs/platform/softkey-ui.md).
 *
 * The four buttons under the screen (MOVE, SELECT, TRIGGER, PRM) do what the
 * bar above them says. In the time view:
 *
 *   Arrows   what UP/DOWN/LEFT/RIGHT adjust: V/div+time, trigger level,
 *            position, mask tolerance (the old MOVE cycle)
 *   Measure  opens Cursors / Mask / Stop-on-fail
 *   Trigger  opens Mode / Edge / Level (press = 50%); arrows set the level
 *   View     Time -> FFT -> Split -> Waterfall -> X-Y
 *
 * CH1/CH2: off -> on, selected, its menu (Coupling / Probe) open; on -> its
 * menu; pressed again with its menu open -> off. Inside any menu the
 * rightmost key is "< Back".
 *
 * This module owns the menu state and the tables. The actions that touch
 * hardware or the mask mailbox live in input_handler.c (scope_key_* below),
 * which already has the helpers; keeping them out of here lets a host test
 * link the tables against stubs and check the label-has-a-handler rule.
 */
#ifndef SCOPE_SOFTKEY_H
#define SCOPE_SOFTKEY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "softkey.h"

typedef enum {
    SCOPE_MENU_MAIN = 0,
    SCOPE_MENU_TRIGGER,
    SCOPE_MENU_MEASURE,
    SCOPE_MENU_CHANNEL,     /* the channel in active_channel */
    SCOPE_MENU_COUNT
} scope_menu_t;

scope_menu_t         scope_menu_get(void);
void                 scope_menu_reset(void);       /* back to the main bar, arrows to V/div */
const softkey_bar_t *scope_softkey_bar(void);      /* the bar for the current view and menu */
bool                 scope_softkey_press(int8_t slot);
/* The bar's hold time ran out (scope_layout.h): close the menu. The arrows
 * keep what they adjust (since 2026-12-30); scope_arrows_tag shows it. */
void                 scope_softkeys_timeout(void);
/* What the arrows adjust when it is not V/div, as a short tag for the top
 * bar ("Cur", "Tol", "Lvl", "Pos"), in the same order the Arrows key's value
 * reads it; NULL on V/div. *ch (if given) is the channel box it goes in, 0 =
 * CH1: always the selected channel's, the box the underline marks. The
 * level's tag went in the trigger source's box at first, and on unit #1
 * (2026-12-30) cycling Arrows with CH2 selected made it jump from CH1's box
 * to CH2's, which read as a channel switch. The source is on the right of
 * the top bar ("1^"), and the dotted line is denser while the arrows are on
 * the level. */
const char          *scope_arrows_tag(uint8_t *ch);
void                 scope_softkeys_draw(void);
uint32_t             scope_softkeys_epoch(void);

/* The CH1/CH2 button (ch = 0 or 1). Writes the popup text into pb. */
void scope_channel_key(uint8_t ch, char *pb, size_t n);

/* Every bar this module can show, for the host test (NULL-terminated). */
const softkey_bar_t *const *scope_softkey_all_bars(void);

/* ── Actions, implemented in input_handler.c. Each shows its own popup. ── */
void    scope_key_arrows(void);      /* cycle what the arrows adjust */
void    scope_key_coupling(void);    /* active channel: DC <-> AC on the relay */
void    scope_key_probe(void);       /* active channel: 1X <-> 10X */
void    scope_key_acquire(void);     /* both channels: Normal -> Peak detect -> Average */
void    scope_key_trig_mode(void);   /* Auto -> Normal -> Single */
void    scope_key_trig_slope(void);  /* CH1 ^ -> CH1 v -> CH2 ^ -> CH2 v (source + edge) */
void    scope_key_trig_50(void);     /* level to the middle of the CH1 record */
void    scope_key_cursors(void);     /* Off -> Time -> Volt -> Both */
void    scope_key_mask(void);        /* teach / cancel / clear */
void    scope_key_readout(void);     /* measurement strip preset: Basic -> Levels -> Timing */
void    scope_key_view(void);        /* next view */
void    scope_key_fft_window(void);  /* next FFT window */
bool    scope_key_acq_supported(void);   /* this build's FPGA has the modes below */
uint8_t scope_key_acq_mode(void);        /* the setting: 0 normal, 1 peak detect, 2 average */
uint8_t scope_key_acq_active(void);      /* what the FPGA was told (the wire) */
int32_t scope_key_trig_q4(void);     /* level in force, 1/16 ADC codes (the wire, not the setter) */
int32_t scope_key_trig_zero_q4(void);  /* where the source's 0 V is, same units (vertical position) */
float   scope_key_trig_v_per_count(void); /* volts per count of the trigger source in force (reg 0x06), probe
                                          * included; 0 = no gain for its range, show the code */

#endif /* SCOPE_SOFTKEY_H */
