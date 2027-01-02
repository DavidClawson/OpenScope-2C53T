/*
 * OpenScope 2C53T - FPGA Communication Driver
 *
 * Implements the complete FPGA interface as reverse-engineered from
 * the stock firmware's FPGA task (FUN_08036934, 11.6KB).
 *
 * Boot sequence follows FPGA_BOOT_SEQUENCE.md (53 steps):
 *   1. AFIO remap to free PB3/4/5 from JTAG
 *   2. USART2 init at 9600 baud
 *   3. USART2 init; stock post-H2 boot bytes are SPI3 queue triggers
 *   4. SPI3 init and enable (Mode 3, /2 prescaler = 60MHz)
 *   5. PC6 HIGH after SPI3 is enabled (FPGA SPI enable)
 *   6. SysTick delays for FPGA timing
 *   7. SPI3 handshake + H2 table upload
 *   8. Queue stock post-H2 SPI3 triggers
 *   9. Apply DCV frontend projection, driving PB11 HIGH before meter activation
 *
 * Runtime architecture (3 FreeRTOS tasks):
 *   - fpga_usart_tx_task: Sends 10-byte command frames via USART2
 *   - fpga_usart_rx_task: Processes received meter/status data
 *   - fpga_acquisition_task: SPI3 bulk ADC data reads (9 modes)
 */

#include "fpga.h"
#include "acq_gate.h"
#include "acq_force.h"
#include "acq_seek.h"
#include "avg_sample.h"
#include "fpga_payload.h"
#ifdef FPGA_SWITCH_BENCH
#include "fpga_design.h"
#include "fw_loader.h"
#include "settings_store.h"
#include "signal_gen.h"
#endif
#include "fpga_meter_plan.h"
#include "meter_data.h"
#include "scope_trigger.h"
#include "../dsp/trig_edge.h"
#include "../dsp/trig_pos.h"
#include "../dsp/trig_level.h"
#include "../ui/ui.h"
#include "../ui/scope_state.h"
#include "../ui/scope_timebase.h"
#include "../ui/scope_mask.h"
#include "../ui/meter_voltage_wave.h"
#include "at32f403a_407.h"
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include <string.h>

/* ═══════════════════════════════════════════════════════════════════
 * Hardware Register Access
 * ═══════════════════════════════════════════════════════════════════ */

/*
 * SPI3 register access.
 * AT32F403A SPI3 is at APB1 + 0x3C00 (same address as GD32's SPI2/STM32 SPI3).
 * PB3/PB4/PB5 map here after JTAG remap. SPI4 is a DIFFERENT peripheral
 * at APB1 + 0x4000 — do not confuse them.
 */
#define FPGA_SPI       ((spi_type *)SPI3_BASE)

/* USART ctrl1 bit masks (AT32 HAL uses MAKE_VALUE macros, we need raw bits) */
#define USART_CTRL1_RDBFIEN   (1 << 5)   /* RX buffer full interrupt enable */
#define USART_CTRL1_TDBEIEN   (1 << 7)   /* TX buffer empty interrupt enable */
#define USART_CTRL1_UEN       (1 << 13)  /* USART enable */

/* GPIO bit operations */
#define PB6_MASK        (1 << 6)   /* SPI3 CS */
#define PB11_MASK       (1 << 11)  /* FPGA active mode */
#define PC6_MASK        (1 << 6)   /* FPGA SPI enable */

/* CS control macros */
#define SPI3_CS_ASSERT()    (GPIOB->clr = PB6_MASK)   /* PB6 LOW */
#define SPI3_CS_DEASSERT()  (GPIOB->scr = PB6_MASK)   /* PB6 HIGH */

static void fpga_send_meter_mode_sequence(uint8_t submode);

/* ═══════════════════════════════════════════════════════════════════
 * Global State
 * ═══════════════════════════════════════════════════════════════════ */

fpga_state_t fpga;

volatile bool     fpga_meter_adc_sampler_enabled;
volatile bool     fpga_meter_adc_use_preacq;
volatile int16_t  fpga_meter_adc_selector_override = -1;
volatile int16_t  fpga_meter_adc_preacq_override = -1;
volatile int16_t  fpga_meter_probe_tail_override = -1;
volatile uint32_t fpga_meter_adc_enqueue_attempts;
volatile uint32_t fpga_meter_adc_enqueue_success;
volatile uint32_t fpga_meter_adc_enqueue_drops;
volatile uint32_t fpga_meter_adc_samples;
volatile uint32_t fpga_meter_adc_ff_samples;
volatile uint32_t fpga_meter_adc_zero_samples;
volatile uint32_t fpga_meter_adc_transition_skips;
volatile uint32_t fpga_meter_adc_not_voltage_skips;
volatile uint32_t fpga_meter_adc_reset_generation;
volatile uint32_t fpga_meter_adc_last_reset_generation;
volatile uint8_t  fpga_meter_adc_last_preacq;
volatile uint8_t  fpga_meter_adc_last_preacq_rx;
volatile uint8_t  fpga_meter_adc_last_selector;
volatile uint8_t  fpga_meter_adc_last_sample;
volatile uint8_t  fpga_meter_adc_first_sample_after_reset;
volatile uint8_t  fpga_meter_adc_min_sample = 255;
volatile uint8_t  fpga_meter_adc_max_sample;

/* FreeRTOS handles */
static QueueHandle_t     usart_tx_queue  = NULL;  /* 32-bit: hi|lo + OBEY bit16 */
static QueueHandle_t     spi3_acq_queue  = NULL;  /* 1-byte trigger mode */

typedef struct {
    uint8_t frame[FPGA_RX_FRAME_SIZE];
    uint32_t frame_count;
    uint32_t tx_count;
    uint32_t echo_count;
    uint32_t mode_sequence_count;
    uint8_t mode_sequence_submode;
    uint8_t discard_remaining;
    uint8_t transition_busy;
} fpga_meter_rx_event_t;

static QueueHandle_t meter_rx_queue = NULL;  /* Complete immutable 12-byte data frames */

static TaskHandle_t      acq_task_handle = NULL;
static TaskHandle_t      tx_task_handle  = NULL;
static TaskHandle_t      rx_task_handle  = NULL;

/* Track whether we've received at least one valid acquisition */
/* Acquisition refresh cadence, ms.
 *
 * ⚠ CORRECTED 2026-08-14 EVENING — the morning version of this note (and its
 * bench measurements) was CONFOUNDED and its claims are withdrawn. See
 * analysis_v120/trigger_regime_findings_2026-08-14.md for the full evidence.
 *   - "only recovery is a true FPGA power cycle / pinhole reset does not fix
 *     it" — REFUTED. The freeze is a live, instantly-reversible READOUT
 *     REGIME, not a latched engine state: it begins when the input signal
 *     crosses the DAC1 trigger reference and ends the moment it stops, same
 *     boot, no reset of anything.
 *   - "30 ms wedges, 150 ms is safe" — CONFOUNDED. The same freeze reproduced
 *     at 150 ms with an active signal, and full-speed ~137 reads/s ran clean
 *     for tens of thousands of frames with a quiet input. The controlling
 *     variable in every recorded observation is trigger activity, not
 *     cadence. Re-measure with signal state controlled before trusting any
 *     cadence number.
 * FURTHER CORRECTED 2026-08-14 (Addendum 4): the raw buffer free-runs and holds
 * a COHERENT waveform whether or not anything triggers — a direct 0x04 poll of a
 * 30 Hz sine shows ~13 clean cycles across the 1024-sample buffer with PC0 never
 * pulsing. So the "unwritten words read FF / needs a per-capture re-arm" model is
 * wrong: FF was a railed ADC, and a smooth display needs only free-run POLLING,
 * not a re-arm. The acquisition task now branches on the scope trigger mode —
 * AUTO free-run polls, NORMAL/SINGLE wait for a real edge and hold on none — see
 * FPGA_AUTO_CADENCE_MS / FPGA_AUTO_TRIG_WAIT_MS / FPGA_NORMAL_TRIG_WAIT_MS below.
 * FPGA_PROBE_CADENCE_MS is retired (no longer referenced). */
#ifndef FPGA_PROBE_CADENCE_MS
#define FPGA_PROBE_CADENCE_MS 150u   /* retired; kept only to not break overrides */
#endif

/* Auto/free-run acquisition (2026-08-14, analysis_v120/
 * trigger_regime_findings_2026-08-14.md Addendum 4). The raw capture buffer
 * (BSRAM_0/3, read via 0x04/0x05) free-runs at the sample clock regardless of
 * trigger state, and a direct poll returns a COHERENT waveform (bench: a 30 Hz
 * sine shows ~13 clean cycles across the 1024-sample buffer with PC0 never
 * pulsing). So a continuously-updating display is a READ-PACING choice, not a
 * fabric feature: in AUTO mode we free-run poll 0x04/0x05 rather than waiting
 * for a trigger edge that a quiet or below-threshold input never produces.
 *
 *   FPGA_AUTO_CADENCE_MS   free-run poll period in AUTO mode (~30 Hz). The
 *                          display's own ~50 ms frame loop is the real cap;
 *                          faster only costs SPI time (~275 us/pair at /2).
 *   FPGA_AUTO_TRIG_WAIT_MS how long AUTO waits for a real trigger edge before
 *                          falling through to a free-run read — small, so a
 *                          triggered capture is preferred WHEN available (a
 *                          stable trace) but the display never stalls without
 *                          one. This is exactly analog-scope "auto" behaviour.
 *   FPGA_NORMAL_TRIG_WAIT_MS  NORMAL/SINGLE edge-wait budget per iteration; on
 *                          timeout the loop HOLDS the last trace (no free-run
 *                          overwrite), which is correct triggered-mode behaviour. */
#ifndef FPGA_AUTO_CADENCE_MS
#define FPGA_AUTO_CADENCE_MS 30u
#endif
#ifndef FPGA_AUTO_TRIG_WAIT_MS
#define FPGA_AUTO_TRIG_WAIT_MS 25u
#endif
#ifndef FPGA_NORMAL_TRIG_WAIT_MS
#define FPGA_NORMAL_TRIG_WAIT_MS 300u
#endif

static volatile bool data_ready = false;
static volatile bool scope_reinit_pending = false;
static volatile bool meter_transition_busy = false;
volatile uint8_t meter_frame_discard_count;
volatile uint32_t meter_transition_frame_skip_count;

static void fpga_scope_delay_ms(uint32_t ms);
static uint8_t fpga_probe_cmd_byte(void);

void fpga_meter_adc_diag_reset(void)
{
    fpga_meter_adc_enqueue_attempts = 0;
    fpga_meter_adc_enqueue_success = 0;
    fpga_meter_adc_enqueue_drops = 0;
    fpga_meter_adc_samples = 0;
    fpga_meter_adc_ff_samples = 0;
    fpga_meter_adc_zero_samples = 0;
    fpga_meter_adc_transition_skips = 0;
    fpga_meter_adc_not_voltage_skips = 0;
    fpga_meter_adc_reset_generation++;
    fpga_meter_adc_last_reset_generation = 0;
    fpga_meter_adc_last_preacq = 0;
    fpga_meter_adc_last_preacq_rx = 0;
    fpga_meter_adc_last_selector = 0;
    fpga_meter_adc_last_sample = 0;
    fpga_meter_adc_first_sample_after_reset = 0;
    fpga_meter_adc_min_sample = 255;
    fpga_meter_adc_max_sample = 0;
}

bool fpga_meter_transition_busy(void)
{
    return meter_transition_busy;
}

static void fpga_meter_discard_next_frames(uint8_t count)
{
    meter_frame_discard_count = count;
}

static void fpga_meter_reset_transport(void)
{
    uint32_t ctrl1;

    if (xTaskGetSchedulerState() != taskSCHEDULER_RUNNING) return;

    /*
     * DMM transition drain/reset.
     *
     * Stock evidence in analysis_v120/usart2_isr_state_machine.md shows two
     * USART2 frame families on one stream: 12-byte 0x5A/0xA5 meter data and
     * 10-byte 0xAA/0x55 command echoes. The meter-mode command-table note also
     * tracks the stock PC11 meter-MUX gate and the separate Port C/E and
     * Port A/B frontend writers. During a local mode switch we therefore stop
     * RX/TX IRQs, suspend both DVOM transport tasks, reset pending queues and
     * byte indices, drop PC11, then re-enable USART2 before resuming the DVOM
     * tasks and sending the new stock 0x05xx selector sequence.  Stock runtime
     * mode switching at 0x0800741A clears CTRL1 bit 0x2000 (UEN) while it
     * suspends `dvom_TX`/`dvom_RX`, resets 0x20002D7C and 0x20002D74, and
     * clears PC11; the enable tail at 0x08007360 sets UEN again before task
     * resume and PC11 assertion.  The exact 20 ms quiet window and later
     * two-frame discard are conservative local policy, not recovered stock
     * constants; the values are exported through `meter frontend`/`meter
     * mux-stream` so future stock traces can replace them instead of hiding a
     * guess here.
     */
    ctrl1 = USART2->ctrl1;
    USART2->ctrl1 = ctrl1 & ~(USART_CTRL1_UEN |
                              USART_CTRL1_RDBFIEN |
                              USART_CTRL1_TDBEIEN);

    if (tx_task_handle != NULL) vTaskSuspend(tx_task_handle);
    if (rx_task_handle != NULL) vTaskSuspend(rx_task_handle);

    if (usart_tx_queue != NULL) xQueueReset(usart_tx_queue);
    if (meter_rx_queue != NULL) xQueueReset(meter_rx_queue);
    if (spi3_acq_queue != NULL) xQueueReset(spi3_acq_queue);
    fpga_meter_adc_reset_generation++;

    fpga.tx_index = 0;
    fpga.rx_index = 0;
    fpga.rx_frame_valid = false;
    (void)USART2->sts;
    (void)USART2->dt;

    GPIOC->clr = (1U << 11);
    fpga_scope_delay_ms(20);

    USART2->ctrl1 = (ctrl1 | USART_CTRL1_UEN | USART_CTRL1_RDBFIEN) &
                    ~USART_CTRL1_TDBEIEN;
    /*
     * Do not inherit a dead transceiver (EXP-205, unit #2). On a silent-scope
     * build, scope entry parks USART2 with ctrl1 = 0 and the IRQ masked. When
     * a meter transition runs before fpga_set_meter_mux(true) has re-armed it
     * -- a race the shell's `mode meter` loses about one time in three -- the
     * restore above re-enables UEN and RDBFIEN on a ctrl1 that had TE and RE
     * clear, with the NVIC line still masked: TX count climbs, the wire is
     * dark, the SoC never speaks, and every selector retry times out
     * (measured: CTRL1 0x20A0 in the failed state, 0x202C in the good one).
     * The transition is about to talk to the SoC, so it owns the transceiver.
     */
    USART2->ctrl1 |= (1U << 2) | (1U << 3);   /* RE, TE */
    NVIC_SetPriority(USART2_IRQn, 5);
    NVIC_EnableIRQ(USART2_IRQn);

    if (rx_task_handle != NULL) vTaskResume(rx_task_handle);
    if (tx_task_handle != NULL) vTaskResume(tx_task_handle);
}

/* ═══════════════════════════════════════════════════════════════════
 * Stock-State Bench Shadow
 * ═══════════════════════════════════════════════════════════════════ */

static void fpga_stock_shadow_write(uint8_t visible_state,
                                    uint8_t phase,
                                    uint8_t substate,
                                    uint8_t flags,
                                    uint8_t e1a,
                                    uint8_t e1b,
                                    uint8_t e1c,
                                    uint8_t e1d,
                                    uint8_t latch_355)
{
    fpga.stock_shadow.visible_state = visible_state;
    fpga.stock_shadow.phase = phase;
    fpga.stock_shadow.substate = substate;
    fpga.stock_shadow.flags = flags;
    fpga.stock_shadow.e1a = e1a;
    fpga.stock_shadow.e1b = e1b;
    fpga.stock_shadow.e1c = e1c;
    fpga.stock_shadow.e1d = e1d;
    fpga.stock_shadow.latch_355 = latch_355;
    memset((void *)fpga.stock_shadow.detail_bits, 0, sizeof(fpga.stock_shadow.detail_bits));
}

void fpga_stock_diag_set(uint8_t visible_state,
                         uint8_t phase,
                         uint8_t substate,
                         uint8_t flags,
                         uint8_t e1a,
                         uint8_t e1b,
                         uint8_t e1c,
                         uint8_t e1d,
                         uint8_t latch_355)
{
    fpga_stock_shadow_write(visible_state, phase, substate, flags,
                            e1a, e1b, e1c, e1d, latch_355);
}

void fpga_stock_diag_seed_base2(void)
{
    /* Conservative base-scope posture from the recovered compact owner:
     * visible state 2, no packed preset active, no staged right-panel handoff.
     * We intentionally leave no implied right-panel selection armed. */
    fpga_stock_shadow_write(2, 0, 0, 0, 0, 0, 0, 0, 0);
}

void fpga_stock_diag_reset(void)
{
    fpga_stock_diag_seed_base2();
}

void fpga_stock_diag_seed_state5(uint8_t e1b, uint8_t e1d)
{
    /* Stable right-panel editor posture. Use a small nonzero default entry
     * count in shell helpers so state-6 gating experiments have something to
     * work with, but keep the packed preset bytes inactive. */
    fpga_stock_shadow_write(5, 0, 0, 0, 0, e1b, 0, e1d, 0);
}

void fpga_stock_diag_seed_state6(uint8_t e1b, uint8_t e1d)
{
    /* Transient state above the right-panel editor. Stock only appears to
     * reach this when E1B is nonzero, so callers should seed it accordingly. */
    fpga_stock_shadow_write(6, 0, 0, 0, 0, e1b, 0, e1d, 0);
}

void fpga_stock_diag_seed_preset(uint8_t visible_state,
                                 uint8_t phase,
                                 uint8_t substate,
                                 uint8_t flags,
                                 uint8_t latch_355)
{
    fpga.stock_shadow.visible_state = visible_state;
    fpga.stock_shadow.phase = phase;
    fpga.stock_shadow.substate = substate;
    fpga.stock_shadow.flags = flags;
    fpga.stock_shadow.latch_355 = latch_355;
    memset((void *)fpga.stock_shadow.detail_bits, 0, sizeof(fpga.stock_shadow.detail_bits));
}

/* ═══════════════════════════════════════════════════════════════════
 * SPI3 Low-Level Transfer
 * ═══════════════════════════════════════════════════════════════════ */

/*
 * Full-duplex SPI3 byte exchange.
 * Sends tx_byte, returns the byte received simultaneously.
 * Matches stock firmware's optimized TXE/RXNE polling pattern.
 *
 * On poll expiry this returns 0xFF — indistinguishable from a genuine
 * all-ones byte, which is the project's signature defect shape (a stable
 * plausible wrong number). It cannot return a status without changing every
 * call site, so instead each expiry bumps fpga.spi3_hw_timeouts; bulk readers
 * snapshot that counter around their read loop and refuse to publish a frame
 * whose bytes were partly fabricated (audit 2026-08-20, P0.3). In practice
 * the flags are MCU-side (master clocks regardless of the FPGA), so expiries
 * mean the SPI peripheral itself is wedged/disabled — rare, and exactly when
 * a confident flat trace would be the worst possible output.
 */
static uint8_t spi3_xfer(uint8_t tx_byte)
{
    volatile uint32_t timeout;

    /* Wait for TX buffer empty */
    timeout = 100000;
    while (!(FPGA_SPI->sts & SPI_I2S_TDBE_FLAG)) {
        if (--timeout == 0) { fpga.spi3_hw_timeouts++; return 0xFF; }
    }
    FPGA_SPI->dt = tx_byte;

    /* Wait for RX buffer not empty */
    timeout = 100000;
    while (!(FPGA_SPI->sts & SPI_I2S_RDBF_FLAG)) {
        if (--timeout == 0) { fpga.spi3_hw_timeouts++; return 0xFF; }
    }
    return (uint8_t)FPGA_SPI->dt;
}

/* [H-gapless / post-H6 suspect (a)] Clock each mode-0 prelude frame's two bytes
 * GAPLESSLY via spi3_xfer2_gapless() instead of the stalling spi3_xfer(), so SCK
 * does not idle between the command byte and its 0x00 param inside the CS-LOW
 * frame — matching the continuous clocking of both working transports (bit-bang
 * + stock). This is the LAST untested firmware axis after H1-H6: register/byte/
 * framing are all excluded, so the only firmware-reachable difference left is the
 * intra-frame cadence our polled peripheral introduces. 0 = shipping path
 * (spi3_xfer, stalling). Test: `make guest-configA-gapless`. Mode-0 only.
 *
 * The default lives here, above spi3_xfer2_gapless(), so the helper can be
 * compiled only for the builds that call it. */
#ifndef FPGA_HW_PRELUDE_GAPLESS
#define FPGA_HW_PRELUDE_GAPLESS 0
#endif

#if FPGA_HW_PRELUDE_GAPLESS
/* [H-gapless] Send two bytes back-to-back with NO inter-byte stall — the
 * double-buffered idiom of spi3_pump_h2_record(), for a 2-byte prelude frame.
 *
 * WHY: our normal spi3_xfer() waits for RDBF (the byte's RX to land) BEFORE it
 * queues the next tx byte. By then the shift register has drained, so SCK idles
 * between the two bytes of a frame even though CS stays LOW — an intra-frame
 * clock stall. Both working transports avoid it: the bit-bang bb_xfer() clocks
 * bit-to-bit continuously and bb_cmd16() sends a frame's bytes back-to-back, and
 * stock's unrolled loop reloads the FIFO tight. This helper primes b1 the moment
 * TDBE frees (before b0's RX drains), so the register reloads back-to-back and
 * the frame clocks continuously. Captures both RX bytes so init_hs[] stays valid.
 * See docs/config_entry_hw_spi_hypotheses.md (post-H6 suspect (a): intra-frame
 * polled-cadence stall). EXP-26 only ever ADDED gaps; this REMOVES the stall. */
static void spi3_xfer2_gapless(uint8_t b0, uint8_t b1, uint8_t *r0, uint8_t *r1)
{
    volatile uint32_t timeout;
    uint8_t rx0 = 0xFF, rx1 = 0xFF;

    timeout = 100000;
    while (!(FPGA_SPI->sts & SPI_I2S_TDBE_FLAG)) { if (--timeout == 0) break; }
    FPGA_SPI->dt = b0;

    timeout = 100000;
    while (!(FPGA_SPI->sts & SPI_I2S_TDBE_FLAG)) { if (--timeout == 0) break; }
    FPGA_SPI->dt = b1;                    /* primed before b0's RX drains */

    timeout = 100000;
    while (!(FPGA_SPI->sts & SPI_I2S_RDBF_FLAG)) { if (--timeout == 0) break; }
    rx0 = (uint8_t)FPGA_SPI->dt;

    timeout = 100000;
    while (!(FPGA_SPI->sts & SPI_I2S_RDBF_FLAG)) { if (--timeout == 0) break; }
    rx1 = (uint8_t)FPGA_SPI->dt;

    if (r0) *r0 = rx0;
    if (r1) *r1 = rx1;
}
#endif /* FPGA_HW_PRELUDE_GAPLESS */

static void fpga_h2_record_body_rx(uint8_t rx_byte)
{
    if (rx_byte == 0x00U) {
        fpga.h2_rx_00_count++;
    } else if (rx_byte == 0xFFU) {
        fpga.h2_rx_ff_count++;
    } else {
        fpga.h2_rx_other_count++;
    }
}

static void fpga_h2_record_close_rx(uint8_t rx_byte)
{
    uint8_t len = fpga.h2_close_rx_len;
    if (len < sizeof(fpga.h2_close_rx)) {
        fpga.h2_close_rx[len] = rx_byte;
        fpga.h2_close_rx_len = (uint8_t)(len + 1U);
    }
}

/* Inter-byte gap for the hardware-SPI 0x3B payload — the BIS-3 test knob.
 *
 * The rig dry-run (2026-08-20) measured the one transport difference byte-level
 * fidelity was blind to: hardware SPI streams the payload GAPLESSLY from the
 * FIFO, while the bit-bang loader that broke the wall leaves ~1.4 us inter-byte
 * gaps. Clock RATE was already excluded (2026-06-12 BR sweep: /16 == /2), so
 * this varies the GAP instead, on the same fast intra-byte clock. When
 * FPGA_HW_UPLOAD_GAP_NOPS > 0 the pump below fully completes each byte, then
 * idles that many nops before the next — reproducing the bit-bang gap on the
 * hardware-SPI transport. 0 = the gapless double-buffered pump, byte-identical
 * to the shipping path (which is bit-bang anyway and never calls this). Size a
 * value to ~1.4 us at 240 MHz via `make guest-configA-gap GAP=<n>`. Appendix A
 * of docs/experiments/2026-08-25-23-config-transport-bisect-runbook.md. */
#ifndef FPGA_HW_UPLOAD_GAP_NOPS
#define FPGA_HW_UPLOAD_GAP_NOPS 0
#endif

/* [H2] Re-add the CS-HIGH dummy byte before each HW-SPI prelude frame, mirroring
 * the WORKING bit-bang bb_cmd16's `(void)bb_xfer(0)` (8 SCK edges, CS deasserted,
 * then assert). The HW-SPI path removed this as "harmful" (~L4195) yet BOTH known
 * working transports do it every frame: our bit-bang bb_cmd16, AND stock's SPI3
 * config path (decoded from machine code — CS-HIGH 0x00 dummy before 05/12/15/3B,
 * flash 0x0802D5E8-0x0802DB28). Our failing HW path is the only one that deleted
 * it. spi3_xfer() clocks 8 SCK edges even with CS high (the peripheral clocks on
 * DT write regardless of the software-GPIO CS), so this is an exact functional
 * mirror. 0 = shipping path byte-identical. Test: `make guest-configA-csdummy`.
 * See docs/config_entry_hw_spi_hypotheses.md (H2 — the converged lead). */
#ifndef FPGA_HW_CS_DUMMY
#define FPGA_HW_CS_DUMMY 0
#endif

/* Double-buffered SPI3 pump for the H2 upload (per GitHub issue #11, Lanchon).
 *
 * spi3_xfer()'s order — wait TDBE, write, wait RDBF, read — only queues
 * the NEXT tx byte after the current byte's RX has landed, by which point
 * the shift register has already drained. That underruns the transmitter
 * and clock-stretches the SPI bus between every byte; an interrupt landing
 * in the RDBF busy-wait widens the gap arbitrarily. Over the 115KB H2
 * upload that is tens of thousands of stalls.
 *
 * This pump primes the tx buffer one byte ahead: the moment TDBE frees it
 * writes tx[i], THEN blocks on RDBF for tx[i-1]. The shift register is
 * reloaded back-to-back so the clock runs continuously, and the pump
 * tolerates any interrupt shorter than one byte-time.
 *
 *   tx: bytes to send. n: byte count. Caller manages CS.
 *
 * RX is not returned to the caller — it is folded into the h2 diagnostic
 * counters via fpga_h2_record_body_rx() as it arrives, since the upload has
 * no per-byte reply worth buffering (stock's own upload reads all-FF; see
 * the issue-#18 capture).
 *
 * Timeout-guarded like spi3_xfer so a misconfigured peripheral can't hang
 * the boot; on timeout the byte is treated as 0xFF and we keep going.
 */
static void spi3_pump_h2_record(const uint8_t *tx, uint32_t n)
{
    if (n == 0)
        return;

    volatile uint32_t timeout;

#if FPGA_HW_UPLOAD_GAP_NOPS > 0
    /* Gapped path (BIS-3): complete each byte, then idle the bus. Sacrifices
     * the double-buffer on purpose — the gap IS the variable under test. */
    for (uint32_t i = 0; i < n; i++) {
        timeout = 100000;
        while (!(FPGA_SPI->sts & SPI_I2S_TDBE_FLAG)) {
            if (--timeout == 0) break;
        }
        FPGA_SPI->dt = tx[i];

        timeout = 100000;
        while (!(FPGA_SPI->sts & SPI_I2S_RDBF_FLAG)) {
            if (--timeout == 0) break;
        }
        fpga_h2_record_body_rx((timeout == 0) ? 0xFF : (uint8_t)FPGA_SPI->dt);

        for (volatile uint32_t g = 0; g < FPGA_HW_UPLOAD_GAP_NOPS; g++)
            __asm__ volatile("nop");
    }
#else
    uint32_t i = 0;

    timeout = 100000;
    while (!(FPGA_SPI->sts & SPI_I2S_TDBE_FLAG)) {
        if (--timeout == 0) break;
    }
    FPGA_SPI->dt = tx[0];

    while (++i < n) {
        timeout = 100000;
        while (!(FPGA_SPI->sts & SPI_I2S_TDBE_FLAG)) {
            if (--timeout == 0) break;
        }
        FPGA_SPI->dt = tx[i];

        timeout = 100000;
        while (!(FPGA_SPI->sts & SPI_I2S_RDBF_FLAG)) {
            if (--timeout == 0) break;
        }
        fpga_h2_record_body_rx((timeout == 0) ? 0xFF : (uint8_t)FPGA_SPI->dt);
    }

    timeout = 100000;
    while (!(FPGA_SPI->sts & SPI_I2S_RDBF_FLAG)) {
        if (--timeout == 0) break;
    }
    fpga_h2_record_body_rx((timeout == 0) ? 0xFF : (uint8_t)FPGA_SPI->dt);
#endif
}

/* Set the SPI3 baud-rate divider (CTRL1 bits [5:3]) on the fly. Requires
 * toggling SPE off/on. br: 0=/2 (60MHz), 1=/4, 2=/8, 3=/16, 4=/32 ...
 *
 * Used to slow ONLY the 115KB 0x3B bitstream upload. Gowin SPI configuration
 * is clock-rate agnostic (the config logic samples on clock edges, not at a
 * fixed rate), so a slower upload is safe; the question under test is whether
 * our gapless 60MHz pump is marginal over 115K bytes (boot-to-boot 0x3A close
 * status varied F8/FC/00 — see SPI3_STOCK_BOOT_CAPTURE_ANALYSIS.md). */
/* TESTED 2026-06-12 (Unit 2): /16 produced IDENTICAL behavior to /2 —
 * close status still 00, buffers still empty. The gapless 60MHz pump is NOT
 * the marginal link. Reverted to /2 (stock-faithful); helper kept for future
 * sweeps. The config-completion gap is elsewhere (prelude/config-enter or a
 * runtime command we haven't replayed). */
#define SPI3_UPLOAD_BR  0u   /* /2 = 60MHz, matches stock */

/* ─── WARM-HANDOFF EXPERIMENT (2026-06-13, reworked 2026-08-12) ─────────
 * Set to 1 to build a "read-only" firmware for the stock→ours warm-handoff
 * test. The premise: stock firmware successfully configures the FPGA's scope
 * design at boot; the GW1N holds that SRAM config as long as power is
 * maintained (an MCU soft-reset does NOT power-cycle it, and RECONFIG_N stays
 * high). So if we boot stock (FPGA→scope-configured), then reflash to THIS
 * build via the stock IAP path WITHOUT cutting power, our firmware comes up in
 * front of an already-configured scope FPGA — letting us test our SPI3 read
 * path in isolation from the config-entry wall.
 *
 * 2026-08-12 rework, after Stlkv proved the recipe end-to-end on a second
 * V1.4 unit (issue #18: live CH1 trace under rosenrot00's ported firmware):
 *   1. DAC1 (PA4, trigger comparator reference) is armed to mid-scale at
 *      init — the MCU reset zeroes it and every capture reads flat zeros
 *      until it is restored. This was Stlkv's missing link, and it also
 *      explains the June "one buffer then idle" result.
 *   2. The readout is the LCD, not the (dead-on-this-unit) USB-CDC shell:
 *      a dedicated PC0-gated acquisition task speaks the real 0x04/0x05
 *      per-channel 1026-byte protocol and feeds the scope UI. The synthetic
 *      demo trace disappearing = first real frame latched.
 *   3. The build is read-only ON THE WIRE, enforced, not accidental: the
 *      Makefile target pairs FPGA_USART_SILENT_SCOPE (USART2 UEN never set),
 *      and every mode-entry/heartbeat path that transmits or re-postures the
 *      frontend is compiled out below. Before the rework, main()'s
 *      pre-scheduler fpga_enter_scope_mode() call was sending ~20 polled
 *      USART2 frames (incl. FPGA_CMD_RESET) at boot in this very build.
 *   ⚠ NEVER touch the Gowin config port here (0x11/0x41/0x05-prelude/0x12/
 *     0x15/0x3B/0x3A/0x3C): a configured part's port is closed, and reading
 *     it desynchronises acquisition (Exp L). The mandatory anchored-read
 *     discipline does NOT apply in this build — it would destroy the state
 *     being tested.
 *
 * Bench procedure: docs/fpga_warm_handoff_test.md. Revert to 0 for normal builds. */
/*
 * FPGA_WARM_HANDOFF_TEST has always carried TWO independent meanings:
 *   (a) "the FPGA is already configured — do not re-run config", and
 *   (b) "this is a scope-only image — no-op every meter entry point".
 * They were fused because the first build that needed (a) also wanted (b).
 * A cold-configured build (FPGA_CONFIG_B) needs (a) and has no reason to
 * inherit (b): it configured the part itself, so there is no stock-armed
 * state to preserve.
 *
 * FPGA_METER_SUBMODES lifts (b) only. With it set, meter mode-entry re-postures
 * the analog frontend for the selected submode and scope entry puts the scope
 * posture back. Default 0 so every existing build is bit-identical.
 * Measured gap it exists to close: EXP-23 (2026-09-04) — meter and scope
 * coexist, but all 11 submodes drive an identical frontend and an identical
 * TX frame, because fpga_set_meter_mode() returns before its first statement.
 */
#ifndef FPGA_METER_SUBMODES
#define FPGA_METER_SUBMODES  0
#endif

#ifndef FPGA_WARM_HANDOFF_TEST
#define FPGA_WARM_HANDOFF_TEST  0
#endif

/* USART-silent scope-boot experiment (2026-06-13, stock-bringup-diff finding).
 * Stock holds USART2 UEN CLEAR through the entire scope boot and never runs the
 * dvom/meter tasks before the SPI3 config; our firmware enables USART2 + runs
 * dvom_TX/dvom_RX/meter_poll, which is the leading suspect for keeping the FPGA's
 * NV design owning the SSPI pins (prelude MISO 0x80 user-mode vs stock 0xFF
 * config-wait). When set: USART2 UEN never asserted, NVIC off, Step 3b + Step 8
 * USART traffic skipped, and NO auto-tasks created — the SPI3 wire stays quiet so
 * `fpga reinit` / `spi3 xfer` run unperturbed. Watch first 0x05 prelude MISO for
 * 0x80->0xFF and `0x11` IDCODE for 01 20 68 1B. See docs/fpga_stock_bringup_diff_plan.md. */
/* Experiment E: spin forever at the config-enable instant for an SWD state dump.
 * Build with `make guest-spin`. Never enable in a normal build — the device
 * parks in fpga_init and never reaches the scheduler (recover by reflashing). */
#ifndef FPGA_SPIN_AT_CONFIG_ENABLE
#define FPGA_SPIN_AT_CONFIG_ENABLE  0
#endif

#ifndef FPGA_USART_SILENT_SCOPE
#define FPGA_USART_SILENT_SCOPE  0
#endif

/* Stock-fidelity config build (2026-07-28, Experiment F — follow-on to Exp E).
 * The Exp E SWD dump parked both stock and our firmware one instruction before
 * 0x15 reaches the SPI3 data register and diffed every peripheral register.
 * Clock tree came back byte-identical; what remained were five enumerable MCU
 * state differences. This flag closes ALL of them at once so a single bench
 * cycle can decide whether MCU-side state is the cause at all:
 *
 *   1. SPI3 CTRL1 BR — stock 0x347 (BR=0, /2), ours 0x37f (BR=7, /256).
 *      => cmd_br forced to 0. The /256 read clock moves OUT of the config
 *         frame and into the probe_edit STATUS read, which already runs at
 *         /256 in its own CS frame, so we keep a VALID readout.
 *   2. PB4 / SPI3_MISO — stock input PULL-UP, ours input FLOATING. This is
 *      why undriven MISO reads 0xFF in the stock capture; ours had no defined
 *      idle level, so every status read this project has taken was made under
 *      the wrong electrical conditions. Cannot itself gate config (it is an
 *      MCU input) — this is a measurement fix.
 *   3. PC2 and PB12 — stock drives both output push-pull HIGH; ours leaves
 *      them floating. NOT covered by the Exp C frontend ablation.
 *   4. USART2 UEN — stock CLEAR at the CONFIG_ENABLE instant (measured:
 *      CTRL1=0x0000002c). Paired with FPGA_USART_SILENT_SCOPE by the Makefile
 *      target. Already bench-refuted in isolation (2026-06-13); included only
 *      so this build is a clean superset.
 *   5. SPI2 peripheral clock — stock sets APB1EN bit14; ours does not.
 *
 * PB9 is deliberately NOT driven: stock has it AF push-pull, and an AF output
 * level is not reflected in ODR, so we cannot know what level to match. See
 * FPGA_FIDELITY_DRIVE_PB9 below.
 *
 * Build with `make guest-fidelity`. Full rationale + raw dumps:
 * reverse_engineering/analysis_v120/expE_swd_state_diff_2026-07-28.md */
#ifndef FPGA_STOCK_FIDELITY
#define FPGA_STOCK_FIDELITY  0
#endif

/* PB9 is AF push-pull in stock (likely a timer channel — PB8, the LCD
 * backlight, is AF-PP too and stock PWM-dims it). ODR does not reflect an AF
 * output level, so driving PB9 as a plain GPIO is a guess in BOTH directions.
 * Off by default; flip only to sweep it deliberately. */
#ifndef FPGA_FIDELITY_DRIVE_PB9
#define FPGA_FIDELITY_DRIVE_PB9  0
#endif

/* Experiment R (2026-08-11) — the pins a LEVEL diff could not see.
 *
 * Exp F closed five stock-vs-ours differences and CLAUDE.md concluded static
 * MCU state was excluded. Re-diffing the Exp E dumps on the CONFIG registers
 * (CRL/CRH) rather than the output levels (ODT) shows that conclusion was
 * scoped to the method: a pin stock DRIVES LOW and a pin we leave FLOATING
 * report the same ODT bit and were therefore invisible.
 *
 * `PC1` is the clean single-pin case and gets its own knob so it can be tested
 * without confounds; `UNCOVERED` adds the remaining open pins at once.
 * Both are layered on top of FPGA_STOCK_FIDELITY, which is left byte-identical
 * to the Exp F build so the comparison stays valid.
 *
 * Build with `make guest-pc1` / `make guest-fidelity2`. */
#ifndef FPGA_FIDELITY_DRIVE_PC1
#define FPGA_FIDELITY_DRIVE_PC1  0
#endif

#ifndef FPGA_FIDELITY_DRIVE_UNCOVERED
#define FPGA_FIDELITY_DRIVE_UNCOVERED  0
#endif

/* Experiment S (2026-08-11) — Gowin SSPI RELOAD (0x3C) before the prelude.
 *
 * Gowin documents exactly two ways to get a running part to accept a new
 * configuration: pulse RECONFIG_N, or power-cycle it. As of Exp R both are
 * closed to us — every GPIO form of a RECONFIG_N pulse is refuted (Exps G/O/Q,
 * plus maksidze's measurement that QN48 pin 48 never pulses at all), and a
 * genuine power cycle leaves STATUS at 00039020.
 *
 * RELOAD is the third form: the same request as a command, over a bus we have
 * PROVEN the part decodes (Exp J — four opcodes, four distinct replies).
 *
 * The send code at [0a] and the `reload_3c` field have existed since June, but
 * the only way to reach them was the debug shell, which needs USB CDC (never
 * enumerated on this unit) or RTT (impossible while RDP is set). There has never
 * been a make target. So this test has never run on a validated readout — it is
 * in the re-run backlog alongside the trailing-clock sweep and Exp H on stock.
 *
 * Built on FPGA_STOCK_FIDELITY so the only difference from the Exp F/R baseline
 * is the 0x3C frame itself. Read ED: on the LCD overlay. */
#ifndef FPGA_RELOAD_3C_BUILD
#define FPGA_RELOAD_3C_BUILD  0
#endif

/* RECONFIG_N pulse candidate (2026-07-28, Experiment G).
 *
 * Exp F closed all five enumerable MCU-state differences and the wall held
 * (ED = 0x00039020, Edit Mode bit7 clear). That sends us back to apicula's
 * 2026-06-13 reply (docs/CONFIG_ENTRY_REPLY_FROM_APICULA.md), which already
 * told us the mechanism: an already-configured, auto-booted, RUNNING GW1N does
 * not re-enter config from an SSPI CONFIG_ENABLE alone. The documented triggers
 * are **RECONFIG_N (low pulse >=25ns) or a power cycle**. FLASH_LOCK is a red
 * herring (flash read-back protection only, per UG290 Table 7-12 note [2]).
 *
 * The critical realisation: **Exp E was a STATIC snapshot and is structurally
 * blind to transitions.** A RECONFIG_N pulse issued by stock at any point
 * BEFORE the config-enable instant leaves the pin sitting HIGH — identical to
 * a pin that was merely driven HIGH and never pulsed. So "PC2/PB12 read HIGH in
 * both dumps" is NOT evidence stock didn't pulse them, and Exp F driving them
 * statically HIGH was the wrong test for a pulse.
 *
 * PC2 and PB12 are now the top RECONFIG_N candidates: outside the Exp C-refuted
 * analog-frontend bank they are the ONLY pins stock drives that we leave
 * floating. Pulse LOW -> HIGH before the prelude via the existing reset_port /
 * reset_pin / reset_low_ms machinery.
 *
 * Port encoding matches fpga_cfg_seq_opts_t: 0=none, 1=A, 2=B, 3=C, 4=D, 5=E.
 *   PC2  -> port 3, pin 2   (`make guest-reconfig-pc2`)
 *   PB12 -> port 2, pin 12  (`make guest-reconfig-pb12`)
 */
#ifndef FPGA_FIDELITY_RECONFIG_PORT
#define FPGA_FIDELITY_RECONFIG_PORT  0
#endif
#ifndef FPGA_FIDELITY_RECONFIG_PIN
#define FPGA_FIDELITY_RECONFIG_PIN   0
#endif

/* Experiment J (2026-07-28): anchored opcode-discrimination probe at /256.
 * Reads 0x11/0x00/0x41/0x13 before the prelude and 0x11 again after
 * CONFIG_ENABLE, looking for the independently-known IDCODE 0x0120681B. */
#ifndef FPGA_IDCODE_PROBE
#define FPGA_IDCODE_PROBE  0
#endif

/* Step-resolved anchored status trace across the whole config sequence
 * (`make guest-trace`). Adds read frames between the prelude steps. */
#ifndef FPGA_CFG_TRACE_BUILD
#define FPGA_CFG_TRACE_BUILD  0
#endif

/* Build A (2026-08-13, `make guest-configA`) — isolate the load-bearing variable
 * behind Stlkv's #18 cold-start success. Stlkv used OUR pins (PB6 CS) and OUR
 * 115,638-byte payload via a GPIO bit-bang loop and got DONE_FINAL set; that
 * narrowed the difference from our two months of refusals to three candidates:
 * (1) slow/gapped clocking of the WHOLE sequence, (2) the richer prelude reads,
 * (3) GPIO-mode vs hardware-SPI-AF pins. Build A tests (1)+(2) on our EXISTING
 * hardware-SPI3 path — cmd_br AND upload_br both /256, plus the prelude reads
 * before INIT_ADDR — WITHOUT bit-banging. If the wall breaks here, the bit-bang
 * (Build B) is unnecessary and this folds into fpga_init as the default boot
 * path (⇒ cold boot straight into OpenScope, the shippable route). If it holds,
 * GPIO-mode vs AF is the remaining variable and Build B is next. See issue #18
 * and docs/bench_plan_2026-08-13.md. Success = CFG line shows D1 (DONE_FINAL)
 * and S1:037F (both phases confirmed at /256). */
#ifndef FPGA_OMIT_05
#define FPGA_OMIT_05  0
#endif

#ifndef FPGA_CONFIG_A
#define FPGA_CONFIG_A  0
#endif

/* Build B (2026-08-13, `make guest-configB`) — true bit-bang transplant of the
 * maksidze/Stlkv V0.4 loader (GPIO-mode PB3/4/5/6, not SPI3 AF). Tested only if
 * Build A's wall holds: it isolates the LAST candidate, GPIO/bit-bang clocking
 * vs hardware-SPI AF. See fpga_bitbang_config_sequence() and issue #18. */
#ifndef FPGA_CONFIG_B
#define FPGA_CONFIG_B  0
#endif

/* Faithful-boot variant (2026-08-14, `make guest-coldtrace-faithful`) — makes
 * the Build B sequence BYTE-EXACT to stock's captured wire protocol (June
 * capture windows 0-13, analysis_full.txt). Motivation: with nominally
 * identical arm writes our engine lands in a visibly different state than
 * stock's (post-arm 0x03 reads 00 00... vs stock's 00 01 42 2E 2E; CH1 header
 * byte2 reads sample-like values vs stock's clean 00/01 freshness flag; and
 * stock's buffer auto-refreshes at ~26-45/s with NO triggers while ours
 * refreshes only on trigger — the real shape of the "23x mystery"). The five
 * deltas this closes, in one shot (bisect later if it works):
 *   1. NO config-port reads between payload and 0x3A close (we read 0x41+0x11
 *      there; stock closes immediately — Exp L: port reads desync acquisition)
 *   2. 0x05 00 ERASE_SRAM prelude present (V0.4/Build B omits it — open bisect)
 *   3. stock's empty CS pulse + 100 ms spacing prelude, no 0x11/0x13/0x41 reads
 *   4. lone 00-byte CS frame after the 0x3A close (stock window 6)
 *   5. arm writes back-to-back at /2 with the 0x03 status read at /2
 *      (not /256 with 2 ms gaps)
 * Cost: no DONE_FINAL readback (the status screen will say "NOT configured");
 * success indicators are the 0x03 SS bytes (01 in byte 1 = stock-armed), the
 * demo-trace latch, and live PC0/OK rates. */
#ifndef FPGA_CONFIG_B_FAITHFUL
#define FPGA_CONFIG_B_FAITHFUL  0
#endif

/* CH2 vertical-offset reference (TMR13 CH1 PWM-DAC on PA6), armed at boot
 * alongside the DAC1 arm for CH1. Was bench plan item 5 (2026-08-13,
 * `make guest-warmtest-ch2`) and defaulted OFF while PA6 was "decoded, not
 * confirmed". CONFIRMED since: EXP-07 (2026-08-17) moved CH2's mean with
 * TMR13 alone and not with DAC1 (specificity control held); EXP-21
 * (2026-08-21) read 1 kHz on CH1 and 2 kHz on CH2 independently once armed
 * and rendered a Lissajous. Unarmed, op05 reads all zeros — which is what
 * every "CH2 dead" note on a plain coldtrace build since then actually was.
 * Default ON as of 2026-09-14; `make guest-coldtrace-noch2` is the A/B
 * control. See scope_trigger_ch2_init(). */
#ifndef FPGA_CH2_TRIGGER
#define FPGA_CH2_TRIGGER  1
#endif

/* Build B + engine-arm (`make guest-configB-arm`): after the bit-bang config
 * breaks the wall, send stock's post-config five writes + 0x03 status read to
 * try to ARM the capture engine. Bench plan item 4. */
#ifndef FPGA_CONFIG_B_ARM
#define FPGA_CONFIG_B_ARM  0
#endif

/* Button-gated RECONFIG_N candidate pin sweep (`make guest-sweep`). Runs from
 * the UI task, never from fpga_init — a bad pulse during init fails the boot,
 * and three failed boots latch the bootloader into SAFE MODE. */
#ifndef FPGA_PIN_SWEEP_BUILD
#define FPGA_PIN_SWEEP_BUILD  0
#endif

/* Boot-into-bus-released experiment (2026-06-14, experimental/esp32-bringup).
 * For the external-master bench rig: the MCU brings up SPI3/USART/control pins,
 * then — instead of running its own SSPI config upload — immediately hands the
 * bus to an external master (ESP32 on the SPI3 pads, or an FT232H on the JTAG
 * TAP pads @maksidze traced in #18). fpga_init() calls fpga_bus_release()
 * (tri-states PB3/PB5/PB6, stages PC6/PB11 HIGH, PC9 power-hold kept) and bails
 * before the meter frontend + meter USART traffic, so the FPGA's config port is
 * pristine for JTAG/SSPI with ZERO MCU interference. No auto-tasks created.
 * UNTESTED. See tools/esp32_sspi_bringup/README.md. Revert to 0 for normal builds. */
#ifndef FPGA_BUS_RELEASED_BOOT
#define FPGA_BUS_RELEASED_BOOT  0
#endif

/* H7 confirmation (2026-08-26): configure over HARDWARE-SPI at /2 (stock's write
 * rate) inside the warm-handoff/coldtrace branch, then arm + run the live readout.
 * The shell A/B showed HW-SPI config at /2 CLOSES the port (configured signature)
 * where /256 walls; this build tests whether that is a REAL config by looking for
 * a live trace. `make guest-coldtrace-hwspi`. */
#ifndef FPGA_CONFIG_A_HWSPI
#define FPGA_CONFIG_A_HWSPI  0
#endif

static void spi3_set_br(uint32_t br)
{
    FPGA_SPI->ctrl1 &= ~(1u << 6);              /* SPE = 0 */
    FPGA_SPI->ctrl1 = (FPGA_SPI->ctrl1 & ~(7u << 3)) | ((br & 7u) << 3);
    FPGA_SPI->ctrl1 |= (1u << 6);               /* SPE = 1 */
}

/* ═══════════════════════════════════════════════════════════════════
 * USART2 Byte-Level TX (used during boot, before tasks are running)
 * ═══════════════════════════════════════════════════════════════════ */

static void usart2_send_byte(uint8_t b)
{
    volatile uint32_t timeout = 100000;
    while (!(USART2->sts & USART_TDBE_FLAG)) {
        if (--timeout == 0) return;
    }
    USART2->dt = b;
}

static void usart2_send_frame(const uint8_t *frame)
{
    for (int i = 0; i < FPGA_TX_FRAME_SIZE; i++) {
        usart2_send_byte(frame[i]);
    }
    /* Wait for transmit complete */
    volatile uint32_t timeout = 100000;
    while (!(USART2->sts & USART_TDC_FLAG)) {
        if (--timeout == 0) break;
    }
}

static void fpga_record_tx_cmd(uint8_t cmd_hi, uint8_t cmd_lo)
{
    uint8_t idx = fpga.tx_cmd_history_head & 0x0F;

    fpga.tx_cmd_hi_history[idx] = cmd_hi;
    fpga.tx_cmd_lo_history[idx] = cmd_lo;
    fpga.tx_cmd_history_head = (uint8_t)((idx + 1U) & 0x0F);
    if (fpga.tx_cmd_history_count < 16U) {
        fpga.tx_cmd_history_count++;
    }
}

static void fpga_record_tx_frame(const uint8_t *frame)
{
    uint8_t idx = fpga.tx_frame_history_head;

    memcpy((void *)fpga.last_tx_frame, frame, FPGA_TX_FRAME_SIZE);
    memcpy((void *)fpga.tx_frame_history[idx], frame, FPGA_TX_FRAME_SIZE);
    fpga.tx_frame_history_tx_count[idx] = fpga.tx_count;
    fpga.tx_frame_history_head =
        (uint8_t)((idx + 1U) % FPGA_TX_FRAME_HISTORY);
    if (fpga.tx_frame_history_count < FPGA_TX_FRAME_HISTORY) {
        fpga.tx_frame_history_count++;
    }

    /*
     * Control TX ring.
     *
     * The meter poll task emits 0x0509 continuously, so the ordinary TX ring can
     * be all poll frames by the time a settled DMM trace is captured. Keep a
     * second diagnostic-only ring for non-poll frames so low-DCV/live experiments
     * can still see the last selector/apply/setup commands that preceded the
     * wrong producer frame. This must not feed range decisions.
     */
    if (frame[2] != 0x05U || frame[3] != FPGA_CMD_METER_START) {
        idx = fpga.tx_control_frame_history_head;
        memcpy((void *)fpga.tx_control_frame_history[idx], frame,
               FPGA_TX_FRAME_SIZE);
        fpga.tx_control_frame_history_tx_count[idx] = fpga.tx_count;
        fpga.tx_control_frame_history_head =
            (uint8_t)((idx + 1U) % FPGA_TX_FRAME_HISTORY);
        if (fpga.tx_control_frame_history_count < FPGA_TX_FRAME_HISTORY) {
            fpga.tx_control_frame_history_count++;
        }
    }
}

static void fpga_record_rx_raw_byte(uint8_t byte, uint8_t rx_index_before)
{
    uint8_t idx = fpga.rx_raw_history_head;

    fpga.rx_raw_history[idx] = byte;
    fpga.rx_raw_history_tx_count[idx] = fpga.tx_count;
    fpga.rx_raw_history_tx_index[idx] = fpga.tx_index;
    fpga.rx_raw_history_rx_index[idx] = rx_index_before;
    fpga.rx_raw_history_head =
        (uint8_t)((idx + 1U) % FPGA_RX_RAW_HISTORY);
    if (fpga.rx_raw_history_count < FPGA_RX_RAW_HISTORY) {
        fpga.rx_raw_history_count++;
    }
}

static void fpga_record_rx_data_frame(void)
{
    uint8_t idx = fpga.rx_frame_history_head;

    /*
     * Producer-side RX ring.
     *
     * This records every complete 0x5A/0xA5 data frame as it crosses from the
     * FPGA USART stream into firmware ownership, including frames later ignored
     * by transition/discard logic. It is deliberately diagnostic-only: the ring
     * proves where the low-DCV mismatch appears, not selector decisions or
     * value-shaped correction factors.
     */
    memcpy((void *)fpga.rx_frame_history[idx], (const void *)fpga.rx_frame,
           FPGA_RX_FRAME_SIZE);
    fpga.rx_history_frame_count[idx] = fpga.last_rx_frame_count;
    fpga.rx_history_tx_count[idx] = fpga.last_rx_tx_count;
    fpga.rx_history_echo_count[idx] = fpga.last_rx_echo_count;
    fpga.rx_history_sequence_count[idx] = fpga.last_rx_mode_sequence_count;
    fpga.rx_history_sequence_submode[idx] = fpga.last_rx_mode_sequence_submode;
    fpga.rx_history_discard_remaining[idx] = fpga.last_rx_discard_remaining;
    fpga.rx_history_transition_busy[idx] = fpga.last_rx_transition_busy;
    fpga.rx_frame_history_head =
        (uint8_t)((idx + 1U) % FPGA_RX_FRAME_HISTORY);
    if (fpga.rx_frame_history_count < FPGA_RX_FRAME_HISTORY) {
        fpga.rx_frame_history_count++;
    }
}

static uint16_t fpga_meter_mux_gpio_mask_from_state(
    const fpga_meter_mux_gpio_state_t *state)
{
    uint16_t mask = 0;

    if (state->pc12) mask |= (1U << 0);
    if (state->pe4)  mask |= (1U << 1);
    if (state->pe5)  mask |= (1U << 2);
    if (state->pe6)  mask |= (1U << 3);
    if (state->pa15) mask |= (1U << 4);
    if (state->pa10) mask |= (1U << 5);
    if (state->pb10) mask |= (1U << 6);
    if (state->pb11) mask |= (1U << 7);
    if (state->pb9)  mask |= (1U << 8);
    if (state->pa6)  mask |= (1U << 9);
    return mask;
}

static uint16_t fpga_meter_mux_gpio_mask_live(void)
{
    uint16_t mask = 0;

    if (GPIOC->idt & (1U << 12)) mask |= (1U << 0);
    if (GPIOE->idt & (1U << 4))  mask |= (1U << 1);
    if (GPIOE->idt & (1U << 5))  mask |= (1U << 2);
    if (GPIOE->idt & (1U << 6))  mask |= (1U << 3);
    if (GPIOA->idt & (1U << 15)) mask |= (1U << 4);
    if (GPIOA->idt & (1U << 10)) mask |= (1U << 5);
    if (GPIOB->idt & (1U << 10)) mask |= (1U << 6);
    if (GPIOB->idt & PB11_MASK)  mask |= (1U << 7);
    if (GPIOB->idt & (1U << 9))  mask |= (1U << 8);
    if (GPIOA->idt & (1U << 6))  mask |= (1U << 9);
    return mask;
}

static void fpga_record_meter_transition_snapshot(
    uint8_t submode,
    const fpga_meter_transition_plan_t *plan,
    uint16_t planned_gpio,
    uint16_t actual_gpio,
    uint16_t tx_before,
    uint16_t frame_before)
{
    uint8_t idx = fpga.meter_transition_history_head;

    /*
     * DMM transition/apply trace.
     *
     * Capture the planned mux projection and the actual GPIO levels observed
     * immediately after the frontend writer, then pair them with the selector
     * words and producer counters surrounding the USART sequence. This is the
     * runtime evidence bridge between the stock-like writer/apply path and the
     * later producer RX frames; it must never drive value/range decisions.
     */
    fpga.meter_transition_history_submode[idx] = submode;
    fpga.meter_transition_history_config[idx] =
        plan->has_config_word ? plan->config_word : 0;
    fpga.meter_transition_history_selector[idx] = plan->selector_word;
    fpga.meter_transition_history_apply[idx] =
        plan->has_apply_word ? plan->apply_word : 0;
    fpga.meter_transition_history_bank[idx] =
        plan->has_command_bank_prefix ? 1U : 0U;
    fpga.meter_transition_history_bank_first[idx] =
        plan->has_command_bank_prefix ? plan->command_bank_first : 0U;
    fpga.meter_transition_history_bank_second[idx] =
        plan->has_command_bank_prefix ? plan->command_bank_second : 0U;
    fpga.meter_transition_history_probe[idx] =
        plan->has_probe_detect ?
        (uint16_t)((GPIOC->idt & (1U << 7)) ? 0x0507U : 0x050AU) : 0;
    fpga.meter_transition_history_start[idx] = plan->start_word;
    fpga.meter_transition_history_sequence_count[idx] =
        fpga.meter_mode_sequence_count;
    fpga.meter_transition_history_tx_before[idx] = tx_before;
    fpga.meter_transition_history_tx_after[idx] = fpga.tx_count;
    fpga.meter_transition_history_frame_before[idx] = frame_before;
    fpga.meter_transition_history_frame_after[idx] = fpga.frame_count;
    fpga.meter_transition_history_planned_gpio[idx] = planned_gpio;
    fpga.meter_transition_history_actual_gpio[idx] = actual_gpio;
    fpga.meter_transition_history_head =
        (uint8_t)((idx + 1U) % FPGA_METER_TRANSITION_HISTORY);
    if (fpga.meter_transition_history_count < FPGA_METER_TRANSITION_HISTORY) {
        fpga.meter_transition_history_count++;
    }
}

static void fpga_arm_meter_first_rx_latch(
    uint8_t submode,
    const fpga_meter_transition_plan_t *plan,
    uint16_t planned_gpio,
    uint16_t actual_gpio)
{
    /*
     * Arm a one-shot producer latch at the transition/apply boundary.
     *
     * Low-DCV failures are visible in the 12-byte DMM frame before display
     * formatting. Freezing the first producer frame after a transition lets the
     * bench trace say whether the wrong digits appeared immediately after the
     * selected mux/command/H2 state, without turning the trace into a
     * value-shaped correction loop.
     */
    fpga.meter_first_rx_after_transition_valid = 0;
    fpga.meter_first_rx_after_transition_submode = submode;
    fpga.meter_first_rx_after_transition_seq = fpga.meter_mode_sequence_count;
    fpga.meter_first_rx_after_transition_config =
        plan->has_config_word ? plan->config_word : 0;
    fpga.meter_first_rx_after_transition_selector = plan->selector_word;
    fpga.meter_first_rx_after_transition_apply =
        plan->has_apply_word ? plan->apply_word : 0;
    fpga.meter_first_rx_after_transition_probe =
        plan->has_probe_detect ?
        (uint16_t)(0x0500U | fpga_probe_cmd_byte()) : 0;
    fpga.meter_first_rx_after_transition_start = plan->start_word;
    fpga.meter_first_rx_after_transition_planned_gpio = planned_gpio;
    fpga.meter_first_rx_after_transition_actual_gpio = actual_gpio;
    fpga.meter_first_rx_after_transition_h2_bytes = fpga.h2_bytes_sent;
    fpga.meter_first_rx_after_transition_h2_done = fpga.h2_upload_done;
    fpga.meter_first_rx_after_transition_h2_post_run_count =
        fpga.post_h2_spi3_boot_run_count;
    fpga.meter_first_rx_after_transition_h2_post_mask =
        fpga.post_h2_spi3_boot_mask;
    fpga.meter_first_rx_after_transition_armed = 1;
}

static void fpga_capture_meter_first_rx_latch(void)
{
    if (fpga.meter_first_rx_after_transition_armed == 0) {
        return;
    }

    memcpy((void *)fpga.meter_first_rx_after_transition_frame,
           (const void *)fpga.rx_frame, FPGA_RX_FRAME_SIZE);
    fpga.meter_first_rx_after_transition_data = fpga.last_rx_frame_count;
    fpga.meter_first_rx_after_transition_tx = fpga.last_rx_tx_count;
    fpga.meter_first_rx_after_transition_echo = fpga.last_rx_echo_count;
    fpga.meter_first_rx_after_transition_busy = fpga.last_rx_transition_busy;
    fpga.meter_first_rx_after_transition_discard =
        fpga.last_rx_discard_remaining;
    fpga.meter_first_rx_after_transition_valid = 1;
    fpga.meter_first_rx_after_transition_armed = 0;
}

/*
 * Build and send a USART command frame (10 bytes).
 * Format: [hdr0][hdr1] [cmd_hi][cmd_lo] [0..0] [checksum]
 * Checksum = (cmd_hi + cmd_lo) & 0xFF
 *
 * THE HEADER IS AA 55 (issue #15; EXP-25 replicated it on unit #1 A/B/A/B/A,
 * echoes 0/3/0/3/0). With AA 55 the meter SoC echoes every accepted word and
 * switches function; with 00 00 -- what this project sent from 2026-04 to
 * 2026-09 -- it stays silent and holds its power-on auto mode. That is why
 * `echo_frames` sat at 0 since EXP-05 and why every meter reading before
 * 2026-09-12 was the SoC's auto mode, whatever the UI said.
 *
 * The header defaults ON, and it landed in the same commit as the corrected
 * word table: with a wrong table an obeyed frame is worse than a discarded
 * one. `meter hdr off` remains as the NEGATIVE CONTROL for the bench (a
 * transition under 00 00 must produce zero echoes and leave the SoC's
 * function where it was).
 *
 * The header only goes on frames sent OBEYED (FPGA_TX_OBEY_BIT). Everything
 * this firmware transmitted before 2026-09-12 as scope/siggen/config traffic
 * still goes out 00 00, bit-identical to the traffic the SoC answered for five
 * months, so the flip changes exactly one thing on the wire: the selector
 * word of a meter transition, plus whatever the operator sends by hand.
 */
static volatile bool meter_tx_header_aa55 = true;

void fpga_meter_tx_header_set(bool aa55) { meter_tx_header_aa55 = aa55; }
bool fpga_meter_tx_header_get(void)      { return meter_tx_header_aa55; }

/*
 * THE ONE PLACE A METER TX FRAME IS BUILT.
 *
 * It did not used to be. Until 2026-09-12 the ten bytes were assembled
 * independently in two places — here, and inline in the dvom_TX drain task —
 * and the two copies even carried the same wrong comment about byte[8].
 * EXP-25 found this the expensive way: the `meter hdr on` toggle patched this
 * copy, reported "AA 55" back, and the wire kept sending 00 00, because every
 * `usart tx` goes through the queue and the task's private copy. The run was
 * VOID, not negative, and only the `last_tx_frame` readback caught it.
 *
 * If you add a third transmit path, call this. Do not assemble bytes.
 */
static void meter_build_tx_frame(uint8_t *frame, uint8_t cmd_hi, uint8_t cmd_lo,
                                 bool obey)
{
    memset(frame, 0, FPGA_TX_FRAME_SIZE);
    if (meter_tx_header_aa55 && obey) {
        frame[0] = 0xAAU;
        frame[1] = 0x55U;
        /* Remember what the meter could have acted on, for echo validation. */
        fpga.last_obeyed_tx_lo = cmd_lo;
        fpga.last_obeyed_tx_valid = true;
    }
    frame[2] = cmd_hi;
    frame[3] = cmd_lo;
    /* bytes[4-8] stay 0: stock's builder does not set them for simple commands. */
    frame[9] = (cmd_lo + cmd_hi) & 0xFF;
}

static void usart2_send_cmd_ex(uint8_t cmd_hi, uint8_t cmd_lo, bool obey)
{
    uint8_t frame[FPGA_TX_FRAME_SIZE];
    fpga_record_tx_cmd(cmd_hi, cmd_lo);
    fpga.tx_count++;
    meter_build_tx_frame(frame, cmd_hi, cmd_lo, obey);
    fpga_record_tx_frame(frame);
    usart2_send_frame(frame);
}

/* Polled, OBEYED: a deliberate command to the meter SoC. */
static void usart2_send_cmd(uint8_t cmd_hi, uint8_t cmd_lo)
{
    usart2_send_cmd_ex(cmd_hi, cmd_lo, true);
}

/* ═══════════════════════════════════════════════════════════════════
 * SysTick Delay (pre-RTOS, matches stock firmware timing)
 * ═══════════════════════════════════════════════════════════════════ */

static void systick_delay_us(uint32_t us)
{
    /* Use SysTick for precise microsecond delays.
     * Stock firmware uses this between boot phases. */
    uint32_t ticks = (system_core_clock / 1000000) * us;
    SysTick->LOAD = ticks - 1;
    SysTick->VAL = 0;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_ENABLE_Msk;
    while (!(SysTick->CTRL & SysTick_CTRL_COUNTFLAG_Msk)) {}
    SysTick->CTRL = 0;
}

static void systick_delay_ms(uint32_t ms)
{
    while (ms--) {
        systick_delay_us(1000);
    }
}

static void fpga_scope_delay_ms(uint32_t ms)
{
    if (ms == 0) return;

    if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        vTaskDelay(pdMS_TO_TICKS(ms));
    } else {
        systick_delay_ms(ms);
    }
}

static void fpga_timed_send_cmd_ex(uint8_t cmd_hi, uint8_t cmd_lo,
                                   uint32_t delay_ms, bool obey)
{
    if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING && usart_tx_queue != NULL) {
        uint32_t item = ((uint32_t)cmd_hi << 8) | cmd_lo |
                        (obey ? FPGA_TX_OBEY_BIT : 0U);

        /* Scope reinit is a deliberate control path, so it's worth waiting
         * briefly for queue space instead of silently dropping commands. */
        (void)xQueueSend(usart_tx_queue, &item, pdMS_TO_TICKS(100));
    } else {
        usart2_send_cmd_ex(cmd_hi, cmd_lo, obey);
    }

    fpga_scope_delay_ms(delay_ms);
}

/*
 * Timed send, UNOBEYED (00 00 header).
 *
 * This is the path every scope, siggen and mode-entry sequence in this file has
 * always used, and until 2026-09-12 all of it went out 00 00 and was discarded
 * by the meter SoC while still soliciting its data frames (EXP-26: the SoC
 * answers traffic, not commands). Keeping it unobeyed keeps that wire
 * bit-identical now that the header is real. What would otherwise have become
 * live the moment the header flipped: 0x050A (Capacitance) as the "PC7-low
 * probe tail", 0x0514 (Auto) as "variant setup", 0x0509 (a display state),
 * 0x0508, the 0x00 0x2C bank prefix, and every non-0x05 scope word whose
 * effect on the SoC nobody has measured. A command to the SoC is sent with
 * fpga_wire_send_word() or fpga_send_cmd() instead.
 */
static void fpga_timed_send_cmd(uint8_t cmd_hi, uint8_t cmd_lo, uint32_t delay_ms)
{
    fpga_timed_send_cmd_ex(cmd_hi, cmd_lo, delay_ms, false);
}

static void fpga_scope_select_timing(const scope_state_t *ss,
                                     uint8_t *run_mode,
                                     uint8_t *sample_depth,
                                     uint8_t *tb_prescaler,
                                     uint8_t *tb_period,
                                     uint8_t *tb_mode,
                                     uint8_t *acq_mode);
static void fpga_send_scope_range_block(const scope_state_t *ss);
static uint8_t fpga_scope_trigger_lsb(const scope_state_t *ss);
static uint8_t fpga_scope_trigger_mode_byte(const scope_state_t *ss);
static uint8_t fpga_scope_prefix_cmd(const scope_state_t *ss);

/* A stock word to the meter SoC, OBEYED (AA 55 when the header is on). This is
 * what a meter transition's selector, the debug boot-order replay's selector
 * and the shell's `fpga wire words` use. The batch replays use the unobeyed
 * variant below. */
void fpga_wire_send_word(uint16_t word, uint32_t delay_ms)
{
    fpga_timed_send_cmd_ex((uint8_t)(word >> 8), (uint8_t)(word & 0xFF),
                           delay_ms, true);
}

/*
 * The shell's stock-shape replays (`fpga wire entry/scope`, `spi3 scopetest`,
 * `stock diag bridge`) go through this UNOBEYED variant. They exist to probe
 * the FPGA config-entry path by reproducing stock's USART2 byte stream, not to
 * command the meter -- and their bank words are eight live meter function
 * selectors (DCV, Diode, DC A, DC mA / ACV, Continuity, AC mA, AC A) plus
 * 0x0501 (Auto) and 0x0503 (unmeasured). Obeyed, one `fpga wire entry` would
 * walk the SoC through five functions. A word meant for the SoC is sent with
 * `fpga wire words`, which stays obeyed.
 */
static void fpga_wire_send_word_unobeyed(uint16_t word, uint32_t delay_ms)
{
    fpga_timed_send_cmd((uint8_t)(word >> 8), (uint8_t)(word & 0xFF), delay_ms);
}

static void fpga_wire_send_bank_words(uint8_t bank_mode)
{
    static const uint16_t ch1_words[] = { 0x050C, 0x050E, 0x0510, 0x0511 };
    static const uint16_t ch2_words[] = { 0x050D, 0x0517, 0x0516, 0x0515 };

    if (bank_mode == 0 || bank_mode == 2) {
        for (size_t i = 0; i < sizeof(ch1_words) / sizeof(ch1_words[0]); i++) {
            fpga_wire_send_word_unobeyed(ch1_words[i], 15);
        }
    }

    if (bank_mode == 1 || bank_mode == 2) {
        for (size_t i = 0; i < sizeof(ch2_words) / sizeof(ch2_words[0]); i++) {
            fpga_wire_send_word_unobeyed(ch2_words[i], 15);
        }
    }
}

static void fpga_send_scope_runtime_blocks(const scope_state_t *ss)
{
    uint8_t run_mode;
    uint8_t sample_depth;
    uint8_t tb_prescaler;
    uint8_t tb_period;
    uint8_t tb_mode;
    uint8_t acq_mode;
    uint8_t trigger_prefix;

    fpga_scope_select_timing(ss, &run_mode, &sample_depth,
                             &tb_prescaler, &tb_period, &tb_mode, &acq_mode);
    fpga.acq_mode = acq_mode;

    fpga_send_scope_range_block(ss);

    fpga_timed_send_cmd(run_mode, FPGA_CMD_FREQ_20, 15);
    fpga_timed_send_cmd(sample_depth, FPGA_CMD_FREQ_21, 15);
    fpga_timed_send_cmd(tb_prescaler, 0x26, 15);
    fpga_timed_send_cmd(tb_period, 0x27, 15);
    fpga_timed_send_cmd(tb_mode, 0x28, 20);

    trigger_prefix = fpga_scope_prefix_cmd(ss);
    fpga_timed_send_cmd(0x00, trigger_prefix, 15);
    fpga_timed_send_cmd(fpga_scope_trigger_lsb(ss), 0x16, 15);
    fpga_timed_send_cmd(0x00, 0x17, 15);
    fpga_timed_send_cmd(fpga_scope_trigger_mode_byte(ss), 0x18, 15);
    fpga_timed_send_cmd(0x00, 0x19, 20);
}

void fpga_wire_entry(uint8_t bank_mode)
{
    if (!fpga.initialized) return;

    fpga_wire_send_word_unobeyed(0x02A0, 20);
    fpga_wire_send_word_unobeyed(0x0501, 15);
    fpga_wire_send_bank_words(bank_mode);
    fpga_wire_send_word_unobeyed(0x0503, 20);
}

void fpga_wire_scope_sequence(uint8_t bank_mode)
{
    const scope_state_t *ss;

    if (!fpga.initialized) return;

    ss = scope_state_get();
    fpga_wire_entry(bank_mode);
    fpga_send_scope_runtime_blocks(ss);
}

/* ═══════════════════════════════════════════════════════════════════
 * Stock-State Bench Drivers
 * ═══════════════════════════════════════════════════════════════════ */

static void fpga_stock_shadow_clear_detail(void)
{
    memset((void *)fpga.stock_shadow.detail_bits, 0, sizeof(fpga.stock_shadow.detail_bits));
}

static bool fpga_stock_shadow_detail_nonzero(void)
{
    for (size_t i = 0; i < sizeof(fpga.stock_shadow.detail_bits); i++) {
        if (fpga.stock_shadow.detail_bits[i] != 0) return true;
    }
    return false;
}

static void fpga_stock_shadow_seed_detail_from_cursor(void)
{
    uint8_t max_items = fpga.stock_shadow.e1b;
    uint8_t index = fpga.stock_shadow.e1d;
    uint8_t byte_index;
    uint8_t bit_index;

    fpga_stock_shadow_clear_detail();
    if (max_items == 0) return;

    if (index >= max_items) index = (uint8_t)(max_items - 1);
    if (index > 47) index = 47;

    byte_index = index / 6;
    bit_index = index % 6;
    fpga.stock_shadow.detail_bits[byte_index] = (uint8_t)(1U << bit_index);
}

static void fpga_stock_shadow_fill_detail(void)
{
    uint8_t max_items = fpga.stock_shadow.e1b;
    uint8_t remaining = (max_items > 48) ? 48 : max_items;

    fpga_stock_shadow_clear_detail();
    for (size_t i = 0; i < sizeof(fpga.stock_shadow.detail_bits) && remaining > 0; i++) {
        uint8_t bits = (remaining >= 6) ? 6 : remaining;
        fpga.stock_shadow.detail_bits[i] = (uint8_t)((1U << bits) - 1U);
        remaining = (remaining > bits) ? (uint8_t)(remaining - bits) : 0;
    }
}

static void fpga_stock_shadow_adjust(bool next)
{
    uint8_t limit = fpga.stock_shadow.e1b;

    if (!fpga.initialized) return;
    if (limit == 0) return;

    if (fpga.stock_shadow.e1d >= limit) {
        fpga.stock_shadow.e1d = (uint8_t)(limit - 1);
    } else if (next) {
        if ((uint8_t)(fpga.stock_shadow.e1d + 1U) < limit) {
            fpga.stock_shadow.e1d++;
        }
    } else if (fpga.stock_shadow.e1d > 0) {
        fpga.stock_shadow.e1d--;
    }

    if (fpga.stock_shadow.visible_state == 5 && fpga.stock_shadow.e1c == 0) {
        fpga_timed_send_cmd(0x00, 0x27, 15);
        fpga_timed_send_cmd(0x00, 0x28, 20);
    } else if (fpga.stock_shadow.visible_state == 6) {
        fpga_timed_send_cmd(0x00, 0x29, 20);
    }
}

void fpga_stock_diag_prev(void)
{
    fpga_stock_shadow_adjust(false);
}

void fpga_stock_diag_next(void)
{
    fpga_stock_shadow_adjust(true);
}

void fpga_stock_diag_select(void)
{
    if (!fpga.initialized) return;
    if (fpga.stock_shadow.visible_state != 5) return;
    if (fpga.stock_shadow.e1c != 0 || fpga.stock_shadow.e1b == 0) return;

    if (fpga.stock_shadow.e1a == 0) {
        fpga.stock_shadow.e1a = 1;
        fpga_stock_shadow_seed_detail_from_cursor();
    } else {
        fpga.stock_shadow.e1a = 0;
        fpga_stock_shadow_clear_detail();
    }

    fpga_timed_send_cmd(0x00, 0x28, 15);
    fpga_timed_send_cmd(0x00, 0x26, 20);
}

void fpga_stock_diag_toggle(void)
{
    if (!fpga.initialized) return;
    if (fpga.stock_shadow.visible_state != 5) return;
    if (fpga.stock_shadow.e1c != 0 || fpga.stock_shadow.e1b == 0) return;

    if (fpga.stock_shadow.e1a == 2) {
        fpga.stock_shadow.e1a = 1;
        fpga_stock_shadow_seed_detail_from_cursor();
    } else {
        fpga.stock_shadow.e1a = 2;
        fpga_stock_shadow_fill_detail();
    }

    fpga_timed_send_cmd(0x00, 0x26, 15);
    fpga_timed_send_cmd(0x00, 0x28, 20);
}

void fpga_stock_diag_commit(void)
{
    if (!fpga.initialized) return;

    if (fpga.stock_shadow.visible_state == 5 &&
        fpga.stock_shadow.e1c == 0 &&
        fpga.stock_shadow.e1a != 0 &&
        fpga_stock_shadow_detail_nonzero()) {
        fpga.stock_shadow.e1c = 2;
        fpga_timed_send_cmd(0x00, 0x2A, 20);
        return;
    }

    if (fpga.stock_shadow.visible_state == 5 && fpga.stock_shadow.e1c == 2) {
        fpga.stock_shadow.e1c = 1;
        fpga_timed_send_cmd(0x00, 0x2A, 20);
        return;
    }

    if (fpga.stock_shadow.visible_state == 5 && fpga.stock_shadow.e1c == 1) {
        fpga_timed_send_cmd(0x00, 0x2B, 20);
    }
}

void fpga_stock_diag_consume(void)
{
    if (!fpga.initialized) return;
    if (fpga.stock_shadow.visible_state != 9 || fpga.stock_shadow.latch_355 == 0) return;

    if (fpga.stock_shadow.substate == 2) {
        fpga_stock_diag_seed_base2();
        return;
    }

    fpga.stock_shadow.phase = 1;
    fpga.stock_shadow.substate = 2;
    fpga.stock_shadow.flags = 0;
    fpga_timed_send_cmd(0x00, 0x13, 15);
    fpga_timed_send_cmd(0x00, 0x14, 20);
}

void fpga_stock_diag_bridge_fixed(void)
{
    if (!fpga.initialized) return;

    /* Candidate downstream branch after the detailed sub2=5 path stages
     * 0x0501 at F69 and queues 0x13, then 0x14. We do not claim this is
     * exact stock control flow; it is a bounded bench probe of the fixed
     * 0x0501 materializer family around 0x08006060. */
    fpga_timed_send_cmd(0x00, 0x13, 15);
    fpga_timed_send_cmd(0x00, 0x14, 20);
    fpga_wire_send_word_unobeyed(0x0501, 15);
    fpga_timed_send_cmd(0x00, 0x1D, 15);
    fpga_timed_send_cmd(0x00, 0x1B, 20);
}

void fpga_stock_diag_bridge_dynamic(uint8_t bank_mode)
{
    if (!fpga.initialized) return;

    /* Alternate candidate downstream branch: after 0x13/0x14, land in the
     * dynamic 0x050x family materializer around 0x08006120 instead of the
     * fixed 0x0501 sibling. */
    fpga_timed_send_cmd(0x00, 0x13, 15);
    fpga_timed_send_cmd(0x00, 0x14, 20);
    fpga_wire_send_bank_words(bank_mode);
    fpga_timed_send_cmd(0x00, 0x1B, 20);
}

void fpga_stock_diag_reenter(void)
{
    if (!fpga.initialized) return;

    /* Conservative stock-ish bridging:
     * - visible state 6 enters the editor by collapsing to state 5
     * - visible state 9 can consume its packed preset before we re-enter the
     *   current clean-room scope configuration path
     */
    if (fpga.stock_shadow.visible_state == 9 && fpga.stock_shadow.latch_355 != 0) {
        fpga_stock_diag_consume();
    }

    if (fpga.stock_shadow.visible_state == 6 && fpga.stock_shadow.e1b != 0) {
        fpga.stock_shadow.visible_state = 5;
    }

    fpga_scope_reinit();
}

/* ═══════════════════════════════════════════════════════════════════
 * Scope Reinit Helpers
 * ═══════════════════════════════════════════════════════════════════ */

static uint8_t fpga_scope_channel_mask(const scope_state_t *ss)
{
    uint8_t mask = 0;

    if (ss->ch1.enabled) mask |= 0x01;
    if (ss->ch2.enabled) mask |= 0x02;

    return mask ? mask : 0x01;
}

static uint8_t fpga_scope_primary_range(const scope_state_t *ss)
{
    const channel_state_t *ch;

    if (ss->trigger.source == TRIG_SRC_CH2 && ss->ch2.enabled) {
        ch = &ss->ch2;
    } else if (ss->ch1.enabled) {
        ch = &ss->ch1;
    } else {
        ch = &ss->ch2;
    }

    return (ch->vdiv_idx < VDIV_COUNT) ? ch->vdiv_idx : (VDIV_COUNT - 1);
}

/* ═══════════════════════════════════════════════════════════════════
 * Per-channel coarse analog front end (relay / attenuator bank)
 *
 * Stock has TWO independent range functions, one per channel, each taking
 * that channel's OWN range index (CH1 ms[0x02], CH2 ms[0x03]):
 *
 *   CH1  gpio_mux_portc_porte  flash 0x080088A4  ->  PC12 PE4  PE5  PE6
 *   CH2  gpio_mux_porta_portb  flash 0x08008A58  ->  PA15 PB11 PB10 PA10
 *
 * They are the SAME 10-case table under the pin isomorphism
 *   PC12 <-> PA15,  PE4 <-> PB11,  PE5 <-> PB10,  PE6 <-> PA10
 * (desk sweep 2026-08-15: both functions traced arm-by-arm from objdump and
 * re-derived by an independent verifier — analysis_v120/desk_sweep_2026-08-15.md §4.)
 *
 * This replaces the single 7-bit table of 2026-08-14, which was wrong twice
 * over: it drove BOTH channels' pins from ONE range index (so CH2's bank
 * followed CH1's volts/div), and its CH1 bits disagreed with stock at
 * indices 0, 1, 3, 6 and 7.
 *
 * Bit 0 is the input PATH select (PC12 / PA15): HIGH = direct for the
 * sensitive ranges 0-4, LOW = attenuated for 5-9. It is NOT a coupling or a
 * connect/disconnect control — bench 2026-08-15 measured ~30x attenuation,
 * not silence, with it LOW. AC/DC coupling is PD12/PD13.
 *
 * ⚠ Still known-incomplete: the 10 relay codes are not 1:1 with the 10 vdiv
 * settings (adjacent codes repeat), so this is the COARSE ladder only; fine
 * per-vdiv gain lives in the digital layer. See
 * analysis_v120/trigger_regime_findings_2026-08-14.md Addendum 6/7.
 * ═══════════════════════════════════════════════════════════════════ */

/* bit0 = path select, bit1 = PE4/PB11, bit2 = PE5/PB10, bit3 = PE6/PA10 */
static const uint8_t fpga_relay_tbl[10] = {
    0x0B, /* 0: path H  b1 H  b2 L  b3 H */
    0x0F, /* 1: path H  b1 H  b2 H  b3 H */
    0x05, /* 2: path H  b1 L  b2 H  b3 L */
    0x03, /* 3: path H  b1 H  b2 L  b3 L */
    0x07, /* 4: path H  b1 H  b2 H  b3 L */
    0x0A, /* 5: path L  b1 H  b2 L  b3 H */
    0x0E, /* 6: path L  b1 H  b2 H  b3 H */
    0x0C, /* 7: path L  b1 L  b2 H  b3 H */
    0x02, /* 8: path L  b1 H  b2 L  b3 L */
    0x06, /* 9: path L  b1 H  b2 H  b3 L */
};

/* PB11 is CH2's b1 relay, NOT an FPGA run/arm line (desk sweep 2026-08-15:
 * stock writes it only from the CH2 range/cal functions; the netlist pad we
 * had read as "IOR1B = the run line" is actually an ADC data bit; and on the
 * bench that evening driving PB11 LOW did not stop an armed capture). It is
 * still held HIGH across config + arm — only the CH2 range table releases it,
 * and only after arming. Set this to 0 to restore the old always-HIGH
 * behaviour if a cold boot is ever seen to fail arming. */
#ifndef FPGA_PB11_AS_CH2_RELAY
#define FPGA_PB11_AS_CH2_RELAY 1
#endif

static void fpga_set_ch1_frontend_range(uint8_t range_idx)
{
    uint8_t b;

    if (range_idx >= 10) range_idx = 9;
    b = fpga_relay_tbl[range_idx];

    if (b & 0x01) GPIOC->scr = (1U << 12); else GPIOC->clr = (1U << 12); /* PC12 */
    if (b & 0x02) GPIOE->scr = (1U << 4);  else GPIOE->clr = (1U << 4);  /* PE4  */
    if (b & 0x04) GPIOE->scr = (1U << 5);  else GPIOE->clr = (1U << 5);  /* PE5  */
    if (b & 0x08) GPIOE->scr = (1U << 6);  else GPIOE->clr = (1U << 6);  /* PE6  */
    /* The offset that puts 0 V on the centre line moves with the range
     * (scope_zero.h; it was a fixed 2048, 3 div low on unit #1). */
    scope_zero_arm(0, range_idx);
}

static void fpga_set_ch2_frontend_range(uint8_t range_idx)
{
    uint8_t b;

    if (range_idx >= 10) range_idx = 9;
    b = fpga_relay_tbl[range_idx];

    if (b & 0x01) GPIOA->scr = (1U << 15); else GPIOA->clr = (1U << 15); /* PA15 */
#if FPGA_PB11_AS_CH2_RELAY
    if (b & 0x02) GPIOB->scr = PB11_MASK;  else GPIOB->clr = PB11_MASK;  /* PB11 */
#endif
    if (b & 0x04) GPIOB->scr = (1U << 10); else GPIOB->clr = (1U << 10); /* PB10 */
    if (b & 0x08) GPIOA->scr = (1U << 10); else GPIOA->clr = (1U << 10); /* PA10 */
#if FPGA_CH2_TRIGGER
    scope_zero_arm(1, range_idx);    /* as CH1; TMR13 owns PA6 only in this build */
#endif
}

/* Shared analog enables asserted in scope mode. PA6 is the CH2 offset
 * reference (TMR13_CH1 PWM, EXP-07); with FPGA_CH2_TRIGGER the pin is AF and
 * TMR13 owns it, so the old "drive PA6 HIGH" write is kept only for the
 * control build, where PA6 is still a plain output. PB9 is deliberately NOT
 * driven — it is the onboard piezo buzzer (TMR4_CH4 PWM, issue #25). */
static void fpga_scope_frontend_enables(void)
{
#if !FPGA_CH2_TRIGGER
    GPIOA->scr = (1U << 6);
#endif
}

/* PC1/PC2 code for the enabled channels: 3 = each input on its own converter,
 * 2 = CH2 into both, 1 = CH1 into both (also with both off). */
static uint8_t fpga_routing_mask(const scope_state_t *ss)
{
    const bool c1 = (ss == NULL) || ss->ch1.enabled;
    const bool c2 = (ss != NULL) && ss->ch2.enabled;
    return (c1 && c2) ? 3u : (c2 ? 2u : 1u);
}

/* Apply BOTH channels from their own volts/div indices. */
static void fpga_set_scope_frontend_ranges(const scope_state_t *ss)
{
    /* Channel mask FIRST — it decides which converter each buffer is fed from,
     * so applying ranges before it just attenuates the wrong path. Left
     * floating this sits in mask 1 (CH1 into both buffers), which is what the
     * "CH2 is dead" symptom actually was. */
    fpga_set_channel_mask(fpga_routing_mask(ss));

    uint8_t r1 = (ss->ch1.vdiv_idx < VDIV_COUNT) ? ss->ch1.vdiv_idx : (VDIV_COUNT - 1);
    uint8_t r2 = (ss->ch2.vdiv_idx < VDIV_COUNT) ? ss->ch2.vdiv_idx : (VDIV_COUNT - 1);

    fpga_set_ch1_frontend_range(r1);
    fpga_set_ch2_frontend_range(r2);
    fpga_scope_frontend_enables();
}

/* Bench-cal hook: apply one range index to a channel (ch 0 = CH1, 1 = CH2,
 * any other value = both) without cycling volts/div through the UI. See
 * `fpga scope range <n> [ch]` in usb_debug.c.
 *
 * NOTE the previous version of this hook also forced PC12 HIGH, believing
 * PC12 to be the DC-coupling select. It is not — it is the input path
 * select, and forcing it HIGH pinned every range to the sensitive path
 * (which rails a DC-coupled input). Coupling is PD12/PD13, set in the
 * frontend init. */
void fpga_scope_set_range_diag_ch(uint8_t ch, uint8_t range_idx)
{
    if (range_idx >= VDIV_COUNT) range_idx = VDIV_COUNT - 1;

    if (ch == 0)      fpga_set_ch1_frontend_range(range_idx);
    else if (ch == 1) fpga_set_ch2_frontend_range(range_idx);
    else            { fpga_set_ch1_frontend_range(range_idx);
                      fpga_set_ch2_frontend_range(range_idx); }

    fpga_scope_frontend_enables();
}

void fpga_scope_set_range_diag(uint8_t range_idx)
{
    fpga_scope_set_range_diag_ch(0xFF, range_idx);   /* both channels */
}

static uint8_t fpga_probe_cmd_byte(void)
{
    /*
     * Stock probe-command branch, not DMM range/calibration state.
     *
     * In V1.2.0 `FUN_0800B908`, the meter-basic arm at 0x0800B9D6, the extended
     * arm at 0x0800BACE, and the variant arm at 0x0800BC32 all materialize
     * GPIOC IDR (`0x40011008`), shift PC7 into the sign bit, and choose command
     * tail 0x07 when PC7 is high or 0x0A when PC7 is low.  That is digital
     * probe/tail sequencing for the USART2 command path.  It is not a recovered
     * analog mux/range writer, low-DCV correction, or factory calibration
     * coefficient; the physical "probe present" label remains a hardware
     * interpretation layered on top of the stock branch polarity.
     */
    if (fpga_meter_probe_tail_override == 0x07 ||
        fpga_meter_probe_tail_override == FPGA_CMD_METER_NOPROBE) {
        return (uint8_t)fpga_meter_probe_tail_override;
    }
    return (GPIOC->idt & (1U << 7)) ? 0x07 : FPGA_CMD_METER_NOPROBE;
}

fpga_meter_selector_t fpga_meter_expected_selectors(uint8_t submode)
{
    fpga_meter_transition_plan_t plan =
        fpga_meter_transition_plan_for_submode(submode);
    fpga_meter_selector_t selectors;

    selectors.function_selector = plan.stock_mode;
    selectors.range_selector =
        (plan.selector_word != FPGA_METER_INVALID_SELECTOR_WORD) ?
        (uint8_t)(plan.selector_word & 0x00FFU) : 0U;
    selectors.voltage_function_axis = plan.voltage_function_axis;
    return selectors;
}

static void fpga_gpio_write_level(gpio_type *gpio, uint32_t mask, uint8_t high)
{
    if (high) {
        gpio->scr = mask;
    } else {
        gpio->clr = mask;
    }
}

static void fpga_apply_meter_mux_gpio_state(const fpga_meter_mux_gpio_state_t *state)
{
    /*
     * Analog frontend mux projection. The recovered stock GPIO writers
     * FUN_080018a4 and FUN_08001a58 consume ms[0x02]/ms[0x03] and write
     * PC12/PE4/PE5/PE6 plus PA15/PA10/PB10/PB11. The open firmware applies the
     * tested fpga_meter_plan projection directly so production writes cannot
     * drift away from the state-machine table. This is not a recovered stock
     * runtime DMM mux writer: the guarded saved-config default ms[0x02]=5 /
     * ms[0x03]=5 is persistence evidence only, and the stock APP has no static
     * literal/function-pointer refs to either mux writer beyond guarded direct
     * callsites. The low-DCV mismatch still
     * needs a new writer, trace, H2/apply proof, or factory-calibration source.
     * PB9/PA6 remain low because stock currently proves output configuration
     * only, not mode-specific assertion.
     */
    fpga_gpio_write_level(GPIOC, (1U << 12), state->pc12);
    fpga_gpio_write_level(GPIOE, (1U << 4), state->pe4);
    fpga_gpio_write_level(GPIOE, (1U << 5), state->pe5);
    fpga_gpio_write_level(GPIOE, (1U << 6), state->pe6);
    fpga_gpio_write_level(GPIOA, (1U << 15), state->pa15);
    fpga_gpio_write_level(GPIOA, (1U << 10), state->pa10);
    fpga_gpio_write_level(GPIOB, (1U << 10), state->pb10);
    fpga_gpio_write_level(GPIOB, PB11_MASK, state->pb11);
    fpga_gpio_write_level(GPIOB, (1U << 9), state->pb9);
    fpga_gpio_write_level(GPIOA, (1U << 6), state->pa6);
}

bool fpga_debug_apply_meter_mux_arms(uint8_t portc_porte_mux,
                                     uint8_t porta_portb_mux,
                                     uint16_t *planned_gpio,
                                     uint16_t *actual_gpio)
{
    fpga_meter_mux_gpio_state_t mux_state;

    if (!fpga_meter_mux_gpio_state_for_stock_mux_arms(portc_porte_mux,
                                                       porta_portb_mux,
                                                       &mux_state)) {
        return false;
    }

    /*
     * Debug-only mux-arm apply.
     *
     * The unresolved low-DCV failure is upstream of stock-visible decimal
     * decoding. This hook lets the USB shell apply explicit stock mux-writer
     * arms and immediately compare the resulting producer frame against the
     * planned/live GPIO masks. Keeping this as an explicit diagnostic prevents
     * a live sweep from becoming an unreviewed production range heuristic.
     */
    GPIOB->scr = PB11_MASK;
    GPIOC->scr = PC6_MASK;
    GPIOC->scr = (1U << 11);
    if (planned_gpio != 0) {
        *planned_gpio = fpga_meter_mux_gpio_mask_from_state(&mux_state);
    }
    fpga_apply_meter_mux_gpio_state(&mux_state);
    if (actual_gpio != 0) {
        *actual_gpio = fpga_meter_mux_gpio_mask_live();
    }
    return true;
}

static void fpga_set_meter_frontend_for_submode(uint8_t submode)
{
    fpga_meter_mux_gpio_state_t mux_state;

    GPIOB->scr = PB11_MASK;
    GPIOC->scr = PC6_MASK;
    GPIOC->scr = (1U << 11);

    /*
     * Invalid local submodes still apply the baseline state returned by the
     * model, then emit no selector/apply word in the transition path. That
     * keeps the hardware side fail-closed instead of falling through to a
     * fabricated frontend split.
     */
    (void)fpga_meter_mux_gpio_state_for_submode(submode, &mux_state);
    fpga_apply_meter_mux_gpio_state(&mux_state);
}

static void fpga_send_meter_wake_preamble(void)
{
    uint8_t probe_cmd = fpga_probe_cmd_byte();

    fpga_set_meter_frontend_for_submode(0);
    fpga_scope_delay_ms(20);

    /*
     * Boot-time meter bring-up uses cmd_hi=0x05 for this block. Stock
     * V1.2.0 has binary-guarded raw-word materializers for the configure
     * word 0x0508 at 0x080033CA, the start/poll word 0x0509 at 0x08003BA4,
     * and the variant/setup word 0x0514 at 0x08005B7A. The probe word is the
     * same 0x0507/0x050A GPIOC bit-7 branch guarded in FUN_0800B908; see
     * fpga_probe_cmd_byte() for the stock polarity and evidence boundary.
     *
     * That is stock command sequencing evidence only. It is not a recovered
     * analog range writer, low-DCV correction, or factory calibration source.
     *
     * All four go out UNOBEYED (fpga_timed_send_cmd): obeyed, 0x0A would
     * select Capacitance and 0x14 would select Auto right before the
     * transition sends the real selector.
     */
    fpga_timed_send_cmd(0x05, 0x08, 10);
    fpga_timed_send_cmd(0x05, FPGA_CMD_METER_START, 10);
    fpga_timed_send_cmd(0x05, probe_cmd, 10);
    fpga_timed_send_cmd(0x05, FPGA_CMD_METER_VAR_14, 20);
}

bool fpga_debug_send_meter_boot_order(uint8_t submode, uint32_t delay_ms,
                                      uint16_t *planned_gpio,
                                      uint16_t *actual_gpio)
{
    fpga_meter_transition_plan_t plan;
    fpga_meter_mux_gpio_state_t mux_state;
    uint8_t probe_cmd;

    if (!fpga.initialized || !fpga_meter_submode_is_valid(submode)) {
        return false;
    }
    if (delay_ms > 5000U) {
        delay_ms = 5000U;
    }

    plan = fpga_meter_transition_plan_for_submode(submode);
    if (!fpga_meter_mux_gpio_state_for_submode(submode, &mux_state)) {
        return false;
    }
    probe_cmd = fpga_probe_cmd_byte();

    meter_data_invalidate(submode);
    fpga_meter_reset_transport();
    fpga_set_meter_frontend_for_submode(submode);
    if (planned_gpio != 0) {
        *planned_gpio = fpga_meter_mux_gpio_mask_from_state(&mux_state);
    }
    if (actual_gpio != 0) {
        *actual_gpio = fpga_meter_mux_gpio_mask_live();
    }

    /*
     * Replay the stock boot/wake word order against the selected runtime
     * frontend. A previous direct-word live check only proved that adding
     * 0x0508 before the selector was insufficient; this hook tests the exact
     * boot order without rewriting the production transition path.
     */
    fpga.meter_mode_sequence_count++;
    fpga.meter_mode_sequence_submode = submode;
    fpga.meter_mode_selector_word = plan.selector_word;
    fpga.meter_mode_apply_word = 0x0508U;
    fpga.meter_mode_probe_word = (uint16_t)(0x0500U | probe_cmd);
    fpga.meter_mode_start_word = 0x0509U;

    fpga_timed_send_cmd(0x05, 0x08, 10);
    fpga_timed_send_cmd(0x05, FPGA_CMD_METER_START, 10);
    fpga_timed_send_cmd(0x05, probe_cmd, 10);
    fpga_wire_send_word(plan.selector_word, delay_ms);
    fpga_meter_discard_next_frames(plan.discard_frames);

    return true;
}

bool fpga_debug_send_meter_pc11_timing(uint8_t submode,
                                       uint32_t low_ms,
                                       uint32_t high_ms,
                                       uint16_t *planned_gpio,
                                       uint16_t *actual_gpio)
{
    fpga_meter_transition_plan_t plan;
    fpga_meter_mux_gpio_state_t mux_state;

    if (!fpga.initialized || !fpga_meter_submode_is_valid(submode)) {
        return false;
    }
    if (low_ms > 5000U || high_ms > 5000U) {
        return false;
    }

    plan = fpga_meter_transition_plan_for_submode(submode);
    if (!fpga_meter_mux_gpio_state_for_submode(submode, &mux_state)) {
        return false;
    }

    /*
     * PC11 timing probe.
     *
     * Stock runtime drain clears PC11 while the DMM USART/tasks/queues are
     * drained, and the enable path asserts PC11 before entering the mode-init
     * tail. The normal open transition already has correct-looking settled
     * selector/GPIO snapshots, but shorted probes still produce OL/special
     * frames. This diagnostic keeps PC11 low during mux projection, then raises
     * it with an explicit delay before sending the existing stock-like command
     * plan unchanged. A useful result must change the producer frames; this path
     * is not a numeric correction and is intentionally not used by production
     * fpga_set_meter_mode().
     */
    meter_data_invalidate(submode);
    fpga_meter_reset_transport();

    GPIOC->clr = (1U << 11);
    GPIOB->scr = PB11_MASK;
    GPIOC->scr = PC6_MASK;
    fpga_apply_meter_mux_gpio_state(&mux_state);
    GPIOC->clr = (1U << 11);

    if (planned_gpio != 0) {
        *planned_gpio = fpga_meter_mux_gpio_mask_from_state(&mux_state);
    }
    fpga_scope_delay_ms(low_ms);

    GPIOC->scr = (1U << 11);
    fpga_scope_delay_ms(high_ms);

    if (actual_gpio != 0) {
        *actual_gpio = fpga_meter_mux_gpio_mask_live();
    }

    fpga_send_meter_mode_sequence(submode);
    fpga_arm_meter_first_rx_latch(submode, &plan,
                                  planned_gpio != 0 ? *planned_gpio : 0,
                                  actual_gpio != 0 ? *actual_gpio : 0);
    fpga_meter_discard_next_frames(plan.discard_frames);
    return true;
}

static uint8_t fpga_scope_trigger_lsb(const scope_state_t *ss)
{
    int level = 128 - ss->trigger.level;

    if (level < 0) level = 0;
    if (level > 255) level = 255;

    return (uint8_t)level;
}

static uint8_t fpga_scope_trigger_mode_byte(const scope_state_t *ss)
{
    uint8_t mode = 0;

    if (ss->trigger.source == TRIG_SRC_CH2) mode |= 0x01;
    if (ss->trigger.edge == TRIG_FALLING)   mode |= 0x80;

    switch (ss->trigger.mode) {
    case TRIG_SINGLE: mode |= 0x20; break;
    case TRIG_NORMAL: mode |= 0x10; break;
    case TRIG_AUTO:
    default:          mode |= 0x00; break;
    }

    return mode;
}

static uint8_t fpga_scope_prefix_cmd(const scope_state_t *ss)
{
    return (ss->trigger.source == TRIG_SRC_CH2) ? 0x0A : 0x07;
}

static uint8_t fpga_scope_gain_param(const channel_state_t *ch)
{
    uint8_t param = ch->vdiv_idx & 0x0F;

    if (ch->probe == PROBE_10X) param |= 0x10;
    if (!ch->enabled)           param |= 0x80;

    return param;
}

static uint8_t fpga_scope_offset_param(const channel_state_t *ch)
{
    int offset = 128 - ch->position;

    if (offset < 0)   offset = 0;
    if (offset > 255) offset = 255;

    return (uint8_t)offset;
}

static uint8_t fpga_scope_coupling_param(const scope_state_t *ss)
{
    uint8_t param = 0;

    param |= (uint8_t)(ss->ch1.coupling & 0x03);
    param |= (uint8_t)((ss->ch2.coupling & 0x03) << 2);

    if (ss->ch1.bw_limit) param |= 0x10;
    if (ss->ch2.bw_limit) param |= 0x20;

    return param;
}

static void fpga_send_scope_range_block(const scope_state_t *ss)
{
    /* Scope-only range/coupling projection. Stock scope paths use the 0x1A..0x1E
     * command family for channel gain/offset/coupling. DMM boot notes also show
     * those byte values entering the 0x20002D6C dispatcher, but that is not the
     * raw 0x20002D74 DVOM wire queue and not DMM range proof. Keep this helper
     * scoped to scope UI state until a stock DMM materializer is recovered. */
    fpga_timed_send_cmd(0x00, fpga_scope_prefix_cmd(ss), 10);
    fpga_timed_send_cmd(fpga_scope_gain_param(&ss->ch1), FPGA_CMD_CH1_GAIN, 10);
    fpga_timed_send_cmd(fpga_scope_offset_param(&ss->ch1), FPGA_CMD_CH1_OFFSET, 10);
    fpga_timed_send_cmd(fpga_scope_gain_param(&ss->ch2), FPGA_CMD_CH2_GAIN, 10);
    fpga_timed_send_cmd(fpga_scope_offset_param(&ss->ch2), FPGA_CMD_CH2_OFFSET, 10);
    fpga_timed_send_cmd(fpga_scope_coupling_param(ss), FPGA_CMD_COUPLING, 20);
}

static void fpga_scope_select_timing(const scope_state_t *ss,
                                     uint8_t *run_mode,
                                     uint8_t *sample_depth,
                                     uint8_t *tb_prescaler,
                                     uint8_t *tb_period,
                                     uint8_t *tb_mode,
                                     uint8_t *acq_mode)
{
    if (!ss->running) {
        *run_mode = 0x00;
    } else {
        switch (ss->trigger.mode) {
        case TRIG_SINGLE: *run_mode = 0x01; break;
        case TRIG_NORMAL: *run_mode = 0x02; break;
        case TRIG_AUTO:
        default:          *run_mode = 0x03; break;
        }
    }

    if (ss->timebase_idx <= 3) {
        *sample_depth = 0x01;
        *tb_prescaler = 0x20;
        *tb_period    = 0x80;
        *tb_mode      = 0x00;
        *acq_mode     = FPGA_ACQ_ROLL + 1;
    } else if (ss->timebase_idx <= 9) {
        *sample_depth = 0x02;
        *tb_prescaler = 0x08;
        *tb_period    = 0x40;
        *tb_mode      = 0x01;
        *acq_mode     = FPGA_ACQ_NORMAL + 1;
    } else {
        *sample_depth = 0x02;
        *tb_prescaler = 0x04;
        *tb_period    = 0x20;
        *tb_mode      = 0x01;
        *acq_mode     = FPGA_ACQ_DUAL + 1;
    }
}

static void fpga_send_scope_sequence(const scope_state_t *ss)
{
    uint8_t run_mode;
    uint8_t sample_depth;
    uint8_t tb_prescaler;
    uint8_t tb_period;
    uint8_t tb_mode;
    uint8_t acq_mode;
    uint8_t trigger_prefix;

    fpga_scope_select_timing(ss, &run_mode, &sample_depth,
                             &tb_prescaler, &tb_period, &tb_mode, &acq_mode);

    fpga.acq_mode = acq_mode;

    /* Scope entry block. The 0x0B..0x11 bytes are still partly guessed, so
     * keep the empirically least-bad bank-2 defaults and pair them with
     * explicit trigger/timebase commands derived from live UI state. */
    fpga_timed_send_cmd(0x00, FPGA_CMD_RESET, 20);
    fpga_timed_send_cmd(fpga_scope_channel_mask(ss), FPGA_CMD_SCOPE_CH, 15);
    fpga_timed_send_cmd(0x01, FPGA_CMD_SCOPE_CFG_0B, 15);
    fpga_timed_send_cmd(ss->ch2.enabled ? 0x01 : 0x00, FPGA_CMD_SCOPE_CFG_0C, 15);
    fpga_timed_send_cmd(0x03, FPGA_CMD_SCOPE_CFG_0D, 15);
    fpga_timed_send_cmd(0x80, FPGA_CMD_SCOPE_CFG_0E, 15);
    fpga_timed_send_cmd(0x04, FPGA_CMD_SCOPE_CFG_0F, 15);
    fpga_timed_send_cmd(0x02, FPGA_CMD_SCOPE_CFG_10, 15);
    fpga_timed_send_cmd(0x01, FPGA_CMD_SCOPE_CFG_11, 20);

    /* Stock scope setup also pushes a channel range/coupling block via the
     * scope command family. This is deliberately separate from DMM setup: the
     * DMM-visible 0x1A..0x1E bytes are dispatcher inputs, not recovered raw
     * range words. */
    fpga_send_scope_range_block(ss);

    /* Runtime acquisition and timebase config. */
    fpga_timed_send_cmd(run_mode, FPGA_CMD_FREQ_20, 15);
    fpga_timed_send_cmd(sample_depth, FPGA_CMD_FREQ_21, 15);
    fpga_timed_send_cmd(tb_prescaler, 0x26, 15);
    fpga_timed_send_cmd(tb_period, 0x27, 15);
    fpga_timed_send_cmd(tb_mode, 0x28, 20);

    /* Scope trigger block follows the stock runtime trigger builder:
     * channel prefix (0x07/0x0A), then 0x16..0x19. */
    trigger_prefix = fpga_scope_prefix_cmd(ss);
    fpga_timed_send_cmd(0x00, trigger_prefix, 15);
    fpga_timed_send_cmd(fpga_scope_trigger_lsb(ss), 0x16, 15);
    fpga_timed_send_cmd(0x00, 0x17, 15);
    fpga_timed_send_cmd(fpga_scope_trigger_mode_byte(ss), 0x18, 15);
    fpga_timed_send_cmd(0x00, 0x19, 20);
}

static void fpga_scope_select_runtime(const scope_state_t *ss,
                                      uint8_t *run_mode,
                                      uint8_t *sample_depth,
                                      uint8_t *tb_prescaler,
                                      uint8_t *tb_period,
                                      uint8_t *tb_mode,
                                      uint8_t *acq_mode)
{
    fpga_scope_select_timing(ss, run_mode, sample_depth,
                             tb_prescaler, tb_period, tb_mode, acq_mode);
    fpga.acq_mode = *acq_mode;
}

void fpga_scope_refresh_acq_mode(void)
{
    const scope_state_t *ss;
    uint8_t run_mode;
    uint8_t sample_depth;
    uint8_t tb_prescaler;
    uint8_t tb_period;
    uint8_t tb_mode;
    uint8_t acq_mode;

    if (!fpga.initialized) return;

    ss = scope_state_get();
    fpga_scope_select_runtime(ss, &run_mode, &sample_depth,
                              &tb_prescaler, &tb_period, &tb_mode, &acq_mode);

    fpga_timed_send_cmd(run_mode, FPGA_CMD_FREQ_20, 15);
    fpga_timed_send_cmd(sample_depth, FPGA_CMD_FREQ_21, 20);
}

void fpga_scope_heartbeat(void)
{
#if FPGA_WARM_HANDOFF_TEST
    /* Warm-handoff: the FPGA free-runs whatever stock armed; there is nothing
     * to re-arm, no dvom_TX task to drain the queue these sends would fill
     * (each send would block the display task 100 ms once it's full), and
     * fpga_trigger_scope_read feeds a queue whose consumer doesn't exist. */
    return;
#endif
    const scope_state_t *ss;
    uint8_t run_mode;
    uint8_t sample_depth;
    uint8_t tb_prescaler;
    uint8_t tb_period;
    uint8_t tb_mode;
    uint8_t acq_mode;

    if (!fpga.initialized) return;

    ss = scope_state_get();
    fpga_scope_select_runtime(ss, &run_mode, &sample_depth,
                              &tb_prescaler, &tb_period, &tb_mode, &acq_mode);

    /* Stock cmd 3 re-applies timebase state, then re-arms acquisition. */
    fpga_timed_send_cmd(tb_prescaler, 0x26, 15);
    fpga_timed_send_cmd(tb_period, 0x27, 15);
    fpga_timed_send_cmd(tb_mode, 0x28, 20);
    (void)fpga_trigger_scope_read();
}

/* ═══════════════════════════════════════════════════════════════════
 * USART2 IRQ Handler
 *
 * Called from the USART2 interrupt. Handles both TX and RX:
 *   TX: Pumps bytes from fpga.tx_frame[] (10 bytes, index in tx_index)
 *   RX: Assembles bytes into fpga.rx_buf[], validates frame headers
 * ═══════════════════════════════════════════════════════════════════ */

void USART2_IRQHandler(void)
{
    /* TX: send next byte from frame buffer */
    if ((USART2->ctrl1 & USART_CTRL1_TDBEIEN) && (USART2->sts & USART_TDBE_FLAG)) {
        if (fpga.tx_index < FPGA_TX_FRAME_SIZE) {
            USART2->dt = fpga.tx_frame[fpga.tx_index++];
        } else {
            /* All bytes sent — disable TX interrupt */
            USART2->ctrl1 &= ~USART_CTRL1_TDBEIEN;
        }
    }

    /* RX: receive and assemble frame */
    if (USART2->sts & USART_RDBF_FLAG) {
        fpga.rx_byte_count++;
        uint8_t byte = (uint8_t)USART2->dt;
        uint8_t rx_index_before = fpga.rx_index;

        /*
         * Raw USART2 byte trace, before header filtering.
         *
         * Stock V1.2.0 proves 12-byte `5A A5` data frames and 10-byte `AA 55`
         * echo frames share this RX stream. Live DMM runs currently show
         * `echo_start=0`; this ring answers whether 0xAA is absent on the wire or
         * merely lost to our sync state. It is diagnostic only and must not feed
         * decoder math, mode selection, or calibration.
         */
        fpga_record_rx_raw_byte(byte, rx_index_before);

        if (fpga.rx_index == 0) {
            /* Looking for frame header first byte */
            if (byte == FPGA_RX_DATA_HDR_0 || byte == FPGA_RX_ECHO_HDR_0) {
                if (byte == FPGA_RX_DATA_HDR_0) {
                    fpga.rx_sync_data_start_count++;
                } else {
                    fpga.rx_sync_echo_start_count++;
                }
                fpga.rx_buf[0] = byte;
                fpga.rx_index = 1;
            } else {
                fpga.rx_sync_stray_count++;
            }
        } else if (fpga.rx_index == 1) {
            /* Validate header second byte */
            if ((fpga.rx_buf[0] == FPGA_RX_DATA_HDR_0 && byte == FPGA_RX_DATA_HDR_1) ||
                (fpga.rx_buf[0] == FPGA_RX_ECHO_HDR_0 && byte == FPGA_RX_ECHO_HDR_1)) {
                if (fpga.rx_buf[0] == FPGA_RX_DATA_HDR_0) {
                    fpga.rx_sync_data_header_count++;
                } else {
                    fpga.rx_sync_echo_header_count++;
                }
                fpga.rx_buf[1] = byte;
                fpga.rx_index = 2;
            } else {
                /* Invalid header — restart */
                fpga.rx_sync_bad_second_count++;
                fpga.rx_index = 0;
            }
        } else {
            fpga.rx_buf[fpga.rx_index++] = byte;

            /* Check for complete frame */
            if (fpga.rx_buf[0] == FPGA_RX_DATA_HDR_0 &&
                fpga.rx_index >= FPGA_RX_FRAME_SIZE) {
                /*
                 * Stock USART2 RX does not release a 12-byte DMM data frame to
                 * dvom_RX while the 10-byte TX pump is still active. The
                 * decompiled ISR gate is `usart2_tx_byte_index == 10` plus the
                 * UI exchange lock. The open firmware has no equivalent display
                 * lock, but it does have the same TX byte index. Dropping data
                 * frames that arrive before the command frame finished prevents
                 * command-overlap bytes from becoming plausible voltage/current
                 * readings during DMM mode/range churn; it is producer hygiene,
                 * not a value or range correction.
                 */
                if (fpga.tx_index < FPGA_TX_FRAME_SIZE) {
                    fpga.rx_data_tx_busy_drop_count++;
                    fpga.rx_index = 0;
                    return;
                }

                /* Complete data frame (12 bytes): copy to diagnostic buffer and
                 * enqueue an immutable event for dvom_RX. A binary semaphore over
                 * fpga.rx_frame let later ISR frames overwrite the bytes before
                 * the task parsed them, which made stale/wrong-family DMM frames
                 * indistinguishable from legitimate active-mode data. */
                fpga_meter_rx_event_t event;
                memcpy((void *)fpga.rx_frame, (const void *)fpga.rx_buf,
                       FPGA_RX_FRAME_SIZE);
                memcpy(event.frame, (const void *)fpga.rx_buf,
                       FPGA_RX_FRAME_SIZE);
                fpga.rx_frame_valid = true;
                fpga.frame_count++;
                /*
                 * Producer-side DMM trace anchor.
                 *
                 * The low-DCV blocker is upstream of display formatting: the
                 * 12-byte stock-visible frame already contains the wrong
                 * digits. Capture the transport/selector state at the exact
                 * point that data frame becomes firmware-owned, before the
                 * dvom_RX task parses or rejects it. This is diagnostic only;
                 * it must not feed range decisions or value-shaped fixes.
                 */
                fpga.last_rx_frame_count = fpga.frame_count;
                fpga.last_rx_tx_count = fpga.tx_count;
                fpga.last_rx_echo_count = fpga.echo_count;
                fpga.last_rx_mode_sequence_count = fpga.meter_mode_sequence_count;
                fpga.last_rx_mode_sequence_submode = fpga.meter_mode_sequence_submode;
                fpga.last_rx_discard_remaining = meter_frame_discard_count;
                fpga.last_rx_transition_busy = meter_transition_busy ? 1U : 0U;
                event.frame_count = fpga.last_rx_frame_count;
                event.tx_count = fpga.last_rx_tx_count;
                event.echo_count = fpga.last_rx_echo_count;
                event.mode_sequence_count = fpga.last_rx_mode_sequence_count;
                event.mode_sequence_submode = fpga.last_rx_mode_sequence_submode;
                event.discard_remaining = fpga.last_rx_discard_remaining;
                event.transition_busy = fpga.last_rx_transition_busy;
                fpga_record_rx_data_frame();
                fpga_capture_meter_first_rx_latch();
                fpga.rx_index = 0;

                /* Hand complete frame ownership to dvom_RX (only if RTOS is running). */
                if (meter_rx_queue != NULL &&
                    xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
                    BaseType_t xHigherPriorityTaskWoken = pdFALSE;
                    (void)xQueueSendFromISR(meter_rx_queue, &event,
                                            &xHigherPriorityTaskWoken);
                    portYIELD_FROM_ISR(xHigherPriorityTaskWoken);
                }

            } else if (fpga.rx_buf[0] == FPGA_RX_ECHO_HDR_0 &&
                       fpga.rx_index >= FPGA_RX_ECHO_FRAME_SIZE) {
                /*
                 * Complete echo frame (10 bytes).
                 *
                 * Stock validates byte[3] against the just-sent command low byte
                 * and byte[7] against the fixed 0xAA integrity marker. Keep the
                 * same validation as diagnostics so a bad echo cannot be treated
                 * as transport confidence while debugging wrong DMM producer
                 * frames. Data frames are still handled independently above.
                 */
                memcpy((void *)fpga.last_rx_echo_frame, (const void *)fpga.rx_buf,
                       FPGA_RX_ECHO_FRAME_SIZE);
                /* Validate against the last OBEYED command, not the last
                 * frame sent — see fpga.last_obeyed_tx_lo (EXP-27). */
                if (fpga.last_obeyed_tx_valid &&
                    fpga.rx_buf[3] == fpga.last_obeyed_tx_lo &&
                    fpga.rx_buf[7] == 0xAAU) {
                    fpga.rx_echo_valid_count++;
                    fpga.echo_count++;
                } else {
                    fpga.rx_echo_bad_count++;
                }
                fpga.rx_index = 0;
            }
        }
    }
}

/* ═══════════════════════════════════════════════════════════════════
 * SPI3 IRQ Handler (stub)
 *
 * Stock firmware enables SPI3 IRQ #51 (NVIC_ISER1 bit 19).
 * We use polled SPI3, but enable the interrupt to match stock config.
 * This stub just clears any pending flags to prevent IRQ storms.
 * Compliance audit (2026-04-06): added to match stock init.
 * ═══════════════════════════════════════════════════════════════════ */

void SPI3_I2S3EXT_IRQHandler(void)
{
    /* Read STS and DR to clear any pending RXNE/TXE/OVR flags */
    volatile uint32_t sts = FPGA_SPI->sts;
    volatile uint32_t dr  = FPGA_SPI->dt;
    (void)sts;
    (void)dr;
}

/* ═══════════════════════════════════════════════════════════════════
 * FreeRTOS Tasks
 * ═══════════════════════════════════════════════════════════════════ */

/*
 * USART TX Task (dvom_TX equivalent)
 * Receives 2-byte command items from usart_tx_queue, builds 10-byte
 * frames, and initiates interrupt-driven transmission.
 */
static void fpga_usart_tx_task(void *pv)
{
    (void)pv;
    uint32_t cmd_item;

    for (;;) {
        xQueueReceive(usart_tx_queue, &cmd_item, portMAX_DELAY);

        uint8_t cmd_lo = cmd_item & 0xFF;
        uint8_t cmd_hi = (cmd_item >> 8) & 0xFF;
        bool    obey   = (cmd_item & FPGA_TX_OBEY_BIT) != 0;

        /* Build TX frame through the SHARED builder. This block used to
         * assemble the bytes itself, which is how EXP-25 came to report a
         * header change that never reached the wire. */
        fpga.tx_count++;
        fpga_record_tx_cmd(cmd_hi, cmd_lo);
        fpga.tx_index = 0;
        {
            uint8_t frame[FPGA_TX_FRAME_SIZE];
            meter_build_tx_frame(frame, cmd_hi, cmd_lo, obey);
            memcpy((void *)fpga.tx_frame, frame, FPGA_TX_FRAME_SIZE);
        }
        fpga_record_tx_frame((const uint8_t *)fpga.tx_frame);

        /* Enable TX interrupt — ISR pumps all 10 bytes */
        USART2->ctrl1 |= USART_CTRL1_TDBEIEN;

        /* Wait for transmission before accepting next command */
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

/*
 * USART RX Processing Task (dvom_RX equivalent)
 * Wakes on meter_rx_queue when a complete data frame arrives.
 * Parses BCD meter readings and updates the global meter_reading.
 *
 * Stock note: the decompiled FUN_080028e0 path queues dispatcher indices
 * 0x1B/0x1C/0x1E after formatter state changes. Those are not raw USART2
 * bytes, so the RX task must not emit value-shaped "range fixes" from the
 * decoded number. The poll task below keeps the active stock selector/config
 * words alive through the already recovered raw 0x05xx materializers instead.
 */
static void fpga_usart_rx_task(void *pv)
{
    (void)pv;

    for (;;) {
        fpga_meter_rx_event_t event;

        /* Block until USART ISR owns a complete data frame. */
        xQueueReceive(meter_rx_queue, &event, portMAX_DELAY);

        /* Parse the meter data from the RX frame.
         * meter_submode is the global from main.c (via ui.h extern). */
        extern volatile uint8_t meter_submode;
        if (!fpga_meter_rx_frame_should_parse(event.transition_busy != 0U,
                                              &meter_frame_discard_count,
                                              &meter_transition_frame_skip_count)) {
            continue;
        }

        uint8_t parse_submode = meter_submode;
        if (fpga_meter_submode_is_valid(event.mode_sequence_submode)) {
            parse_submode = event.mode_sequence_submode;
        }
        /*
         * H2/SPI3 readback remains diagnostics, not an acceptance gate.
         *
         * Stock V1.2.0 evidence proves the H2 TX geometry and the post-H2 SPI3
         * trigger bytes, but no recovered compare/store/branch says "all 0xFF
         * MISO means DMM frames must be killed". Earlier OpenScope code added
         * that global gate while chasing the low-DCV bug; it hid the real USART2
         * producer frames and turned an unresolved H2/apply question into a fake
         * display fix. Let meter_data_process_frame() enforce the stock-visible
         * frame family/range rules, and keep H2/MISO counts in status/trace for
         * the still-unresolved calibration/frontend investigation.
         */
        /* The SoC woke for this transition and echoed the selector word:
         * its frames belong to the commanded function. */
        meter_data_set_function_confirmed(fpga.meter_soc_wake_ms != 0xFFFFu &&
                                          fpga.meter_selector_confirmed != 0U);
        meter_data_process_frame(event.frame, parse_submode);

        /*
         * Range feedback is intentionally not driven from the parsed number.
         *
         * Early bring-up notes speculated about sending 0x1B/0x1C/0x1E after
         * BCD overflow/underflow. That is now a known-bad direction for this
         * DMM port: stock-visible voltage scaling comes from frame metadata
         * (`frame[8].7`, `frame[3].4`, `frame[4].4`, `frame[5].4`) and the
         * active stock-like selector state, while the analog frontend must be
         * set by recovered mux/range writers or safe live traces. Do not infer
         * a new relay/range command from the decoded number here. The current
         * unresolved low-DCV case (`0.200 V` visual vs `0.4366 V` CDC) is a
         * frontend/H2/acceptance evidence problem, not an excuse for a
         * value-shaped feedback loop.
         */
    }
}

/*
 * Meter Poll Task
 *
 * The FPGA meter IC only emits a 12-byte data frame in response to a
 * "start measurement" command (0x00, 0x09). Without a continuous stream
 * of poll commands, the FPGA goes silent within ~5 frames and meter
 * readings freeze.
 *
 * Previously this poll lived inside draw_meter_screen() at meter_ui.c:768,
 * which tied the data acquisition cadence to the display refresh loop.
 * That worked by accident but coupled two unrelated concerns — if the UI
 * stopped redrawing (e.g. debug overlay, menu, backgrounded screen), data
 * flow stopped too.
 *
 * This task decouples the poll from the UI. It runs at ~4 Hz (matched to
 * the FPGA meter IC's natural ~3 Hz data cadence) and only polls while
 * the user is in meter mode.
 *
 * Root-cause analysis: reverse_engineering/analysis_v120/usart2_isr_state_machine.md
 */
static void fpga_send_meter_poll_sequence(uint8_t submode)
{
    fpga_meter_transition_plan_t plan =
        fpga_meter_transition_plan_for_submode(submode);

    if (!fpga_meter_submode_is_valid(submode) ||
        plan.selector_word == FPGA_METER_INVALID_SELECTOR_WORD ||
        plan.start_word == 0) {
        return;
    }

    /*
     * Poll only the stock start word after the transition sequence has
     * selected the mode. Re-sending selector/config/probe words every 250 ms
     * keeps the producer in setup traffic and can hold low-DCV auto/range
     * settling in status-20 transitional frames. Selector/config/apply words
     * belong to fpga_send_meter_mode_sequence(), not to the sample cadence.
     */
    /*
     * KEEPALIVE, NOT A COMMAND (EXP-25, 2026-09-12).
     *
     * This fires 4x/second. Before the header fix every frame was discarded, so
     * the cadence was never exercised against a meter that obeys. The moment
     * the header became correct, each poll was accepted and re-triggered a
     * measurement + autorange — continuous relay actuation, audible across the
     * room, and real mechanical wear.
     *
     * The poll does not need to be obeyed. It only needs the wire to be busy:
     * measured the same session, with the header off and NOT ONE command
     * accepted, data frames still arrived at 6/s, and stopping transmit
     * altogether took them to 0/s. So send it unobeyed.
     */
    (void)fpga_send_cmd_keepalive((uint8_t)(plan.start_word >> 8),
                                  (uint8_t)(plan.start_word & 0x00FFU));
}

/* Function changes run HERE, not in the button task (softkey UI, 2026-10-06).
 * fpga_set_meter_mode() waits for the meter chip to restart: ~1.4 s, up to
 * ~4.5 s (F35), and called from the input task it froze every button for that
 * long. The UI now changes function at once and shows dashes; this task
 * applies the newest request, so a run of presses costs one transition. */
static TaskHandle_t       meter_poll_handle;
static volatile int16_t   meter_mode_request = -1;

void fpga_request_meter_mode(uint8_t submode)
{
#if FPGA_WARM_HANDOFF_TEST && !FPGA_METER_SUBMODES
    (void)submode;
    return;
#endif
    if (!meter_poll_handle) {            /* no poll task in this build */
        fpga_set_meter_mode(submode);
        return;
    }
    meter_mode_request = submode;
    xTaskNotifyGive(meter_poll_handle);
}

static void fpga_meter_poll_task(void *pv)
{
    (void)pv;
    extern volatile device_mode_t current_mode;  /* from ui.h via main.c */
    extern volatile uint8_t meter_submode;

    for (;;) {
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(250));  /* ~4 Hz, or a request */
        int16_t req = meter_mode_request;
        if (req >= 0 && fpga.initialized) {
            meter_mode_request = -1;
            if (current_mode == MODE_MULTIMETER) {
                fpga_set_meter_mode((uint8_t)req);
                /* Left the meter while the chip was switching? The display
                 * task already put the scope's front end back, and this
                 * transition just re-postured it for the meter. */
                if (current_mode != MODE_MULTIMETER)
                    fpga_set_meter_mux(false);
            }
            continue;
        }
        if (fpga.initialized && current_mode == MODE_MULTIMETER &&
            !meter_transition_busy) {
            if (fpga_meter_needs_activation) {
                /* Stock's meter activation, sent once on entry rather than at
                 * boot — a scope build never runs fpga_init's meter block. */
                fpga_meter_needs_activation = false;
                /* Unobeyed, same reason as fpga_init's copy: 0x0A selects
                 * Capacitance and 0x14 selects Auto when obeyed, and this
                 * runs right after the transition's real selector. */
                usart2_send_cmd_ex(0x05, 0x08, false);  vTaskDelay(pdMS_TO_TICKS(10));
                usart2_send_cmd_ex(0x05, 0x09, false);  vTaskDelay(pdMS_TO_TICKS(10));
                if (GPIOC->idt & (1U << 7)) usart2_send_cmd_ex(0x05, 0x07, false);
                else                        usart2_send_cmd_ex(0x05, 0x0A, false);
                vTaskDelay(pdMS_TO_TICKS(10));
                usart2_send_cmd_ex(0x05, 0x14, false);  vTaskDelay(pdMS_TO_TICKS(50));
            }
            fpga_send_meter_poll_sequence(meter_submode);
        }
    }
}

static uint8_t fpga_meter_adc_select_byte(void)
{
    if (fpga_meter_adc_selector_override >= 0 &&
        fpga_meter_adc_selector_override <= 255) {
        return (uint8_t)fpga_meter_adc_selector_override;
    }

    /* Stock case 5 sends ms[0x16], annotated as active_channel in the
     * recovered state. Whether this can expose a useful DMM-probe waveform is
     * still experimental; live probes currently show 0xFF when not armed by the
     * right FPGA state. */
    return active_channel & 0x01;
}

static uint8_t fpga_preacq_command_byte(void)
{
    if (fpga_meter_adc_preacq_override >= 0 &&
        fpga_meter_adc_preacq_override <= 255) {
        return (uint8_t)fpga_meter_adc_preacq_override;
    }

    const scope_state_t *ss = scope_state_get();
    uint8_t voltage_range = fpga_scope_primary_range(ss) & 0x7F;
    return (uint8_t)(0x80 | voltage_range);
}

/* Private post-H2 boot queue tags.
 * These values intentionally do not overlap with normal acquisition trigger bytes
 * (FPGA_ACQ_* + 1) so public acquisition cannot collide with boot choreography.
 */
enum {
    FPGA_POST_H2_TRIGGER_FAST_TB = 0xF1u,
    FPGA_POST_H2_TRIGGER_ROLL = 0xF2u,
    FPGA_POST_H2_TRIGGER_METER_ADC = 0xF3u,
    FPGA_POST_H2_TRIGGER_SIGGEN = 0xF4u,
    FPGA_POST_H2_TRIGGER_STATUS = 0xF5u,
};

static bool fpga_is_stock_post_h2_spi3_trigger(uint8_t trigger)
{
    return trigger == FPGA_POST_H2_TRIGGER_FAST_TB ||
           trigger == FPGA_POST_H2_TRIGGER_ROLL ||
           trigger == FPGA_POST_H2_TRIGGER_METER_ADC ||
           trigger == FPGA_POST_H2_TRIGGER_SIGGEN ||
           trigger == FPGA_POST_H2_TRIGGER_STATUS;
}

static uint8_t fpga_stock_timebase_byte(void)
{
    const scope_state_t *ss = scope_state_get();
    return ss->timebase_idx;
}

static uint8_t fpga_stock_trigger_edge_byte(void)
{
    const scope_state_t *ss = scope_state_get();
    return (uint8_t)ss->trigger.edge;
}

static uint8_t fpga_post_h2_trigger_diag_index(uint8_t trigger_byte)
{
    switch (trigger_byte) {
    case FPGA_POST_H2_TRIGGER_FAST_TB:   return 0;
    case FPGA_POST_H2_TRIGGER_ROLL:      return 1;
    case FPGA_POST_H2_TRIGGER_METER_ADC: return 2;
    case FPGA_POST_H2_TRIGGER_SIGGEN:    return 3;
    case FPGA_POST_H2_TRIGGER_STATUS:    return 4;
    default:                     return 0xFF;
    }
}

static uint8_t fpga_post_h2_stock_wire_byte(uint8_t trigger_byte)
{
    switch (trigger_byte) {
    case FPGA_POST_H2_TRIGGER_FAST_TB:   return FPGA_ACQ_FAST_TB + 1;
    case FPGA_POST_H2_TRIGGER_ROLL:      return FPGA_ACQ_ROLL + 1;
    case FPGA_POST_H2_TRIGGER_METER_ADC: return FPGA_ACQ_METER_ADC + 1;
    case FPGA_POST_H2_TRIGGER_SIGGEN:    return FPGA_ACQ_SIGGEN + 1;
    case FPGA_POST_H2_TRIGGER_STATUS:    return FPGA_ACQ_STATUS + 1;
    default:                             return 0xFF;
    }
}

static void fpga_post_h2_diag_begin(uint8_t idx, uint8_t trigger_byte)
{
    if (idx >= FPGA_POST_H2_TRIGGER_HISTORY) return;

    fpga.post_h2_spi3_trigger[idx] = trigger_byte;
    fpga.post_h2_spi3_rx_len[idx] = 0;
    memset((void *)fpga.post_h2_spi3_rx[idx], 0,
           sizeof(fpga.post_h2_spi3_rx[idx]));
}

static void fpga_post_h2_diag_rx(uint8_t idx, uint8_t rx_byte)
{
    if (idx >= FPGA_POST_H2_TRIGGER_HISTORY) return;

    uint8_t len = fpga.post_h2_spi3_rx_len[idx];
    if (len < FPGA_POST_H2_RX_HISTORY) {
        fpga.post_h2_spi3_rx[idx][len] = rx_byte;
    }
    if (len < 0xFF) {
        fpga.post_h2_spi3_rx_len[idx] = (uint8_t)(len + 1U);
    }
}

static void fpga_run_stock_post_h2_spi3_trigger(uint8_t trigger_byte)
{
    /*
     * Post-H2 stock sequence equivalent uses private queue tags so normal
     * acquisition trigger bytes cannot collide with boot choreography.
     * (0x08026DCE..0x08026E2A). The consumer at 0x080374B2 first writes the
     * queued stock byte itself to SPI3, then dispatches on that value. Locally
     * the queue tag is private, but the SPI3 wire byte remains stock-compatible.
     *
     * The local state bytes used below are the open-firmware equivalents of
     * stock scope bytes (`ms[0x2D]`, `ms[0x16]`, `ms[0x18]`). They are not DMM
     * coefficients and they are not a recovered H2 ACK; live DMM frames still
     * decide whether this boot choreography is sufficient.
     */
    uint8_t diag_idx = fpga_post_h2_trigger_diag_index(trigger_byte);
    uint8_t wire_byte = fpga_post_h2_stock_wire_byte(trigger_byte);
    fpga.spi3_probing = true;
    fpga_post_h2_diag_begin(diag_idx, trigger_byte);
    SPI3_CS_ASSERT();
    fpga_post_h2_diag_rx(diag_idx, spi3_xfer(wire_byte));

    switch (trigger_byte) {
    case FPGA_POST_H2_TRIGGER_FAST_TB:
        fpga_post_h2_diag_rx(diag_idx, spi3_xfer(fpga_stock_timebase_byte()));
        break;

    case FPGA_POST_H2_TRIGGER_ROLL:
        for (unsigned i = 0; i < 5; i++) {
            fpga_post_h2_diag_rx(diag_idx, spi3_xfer(0xFF));
        }
        break;

    case FPGA_POST_H2_TRIGGER_METER_ADC:
        fpga_post_h2_diag_rx(diag_idx, spi3_xfer(fpga_meter_adc_select_byte()));
        break;

    case FPGA_POST_H2_TRIGGER_SIGGEN:
        fpga_post_h2_diag_rx(diag_idx, spi3_xfer(fpga_stock_trigger_edge_byte()));
        break;

    case FPGA_POST_H2_TRIGGER_STATUS:
        /*
         * Stock TBH map at 0x0803753A sends public trigger byte 8 to
         * 0x08037760, not to the 0x08037800 two-phase calibration readback.
         * The common pre-dispatch path has already written the trigger byte to
         * SPI3; this case writes the transformed pre-acquisition/status command
         * and discards the response. Trigger byte 9 is the calibration path and
         * is not part of the recovered post-H2 boot queue.
         */
        fpga.spi3_first_byte = spi3_xfer(fpga_preacq_command_byte());
        fpga_post_h2_diag_rx(diag_idx, fpga.spi3_first_byte);
        break;

    default:
        break;
    }

    SPI3_CS_DEASSERT();
    fpga.spi3_probing = false;
    fpga.post_h2_spi3_boot_run_count++;
}

static void fpga_enqueue_stock_post_h2_spi3_boot_triggers(void)
{
    static const uint8_t stock_triggers[] = {
        FPGA_POST_H2_TRIGGER_FAST_TB,
        FPGA_POST_H2_TRIGGER_ROLL,
        FPGA_POST_H2_TRIGGER_METER_ADC,
        FPGA_POST_H2_TRIGGER_SIGGEN,
        FPGA_POST_H2_TRIGGER_STATUS,
    };

    for (unsigned i = 0; i < sizeof(stock_triggers); i++) {
        uint8_t trigger = stock_triggers[i];
        fpga.post_h2_spi3_boot_enqueued++;
        if (xQueueSend(spi3_acq_queue, &trigger, 0) == pdTRUE) {
            fpga.post_h2_spi3_boot_mask |= (uint8_t)(1u << i);
        } else {
            fpga.post_h2_spi3_boot_dropped++;
        }
    }
}

/*
 * Meter ADC Waveform Sampler
 *
 * The decoded DMM value arrives over USART2 at a few hertz. Stock RE also
 * shows SPI3 acquisition case 5: a single raw meter-path ADC byte. Poll this
 * experimental path only in voltage modes; the UI treats all-0xFF results as
 * "not armed" rather than a valid DMM waveform.
 */
static void fpga_meter_adc_sampler_task(void *pv)
{
    (void)pv;
    extern volatile device_mode_t current_mode;
    extern volatile uint8_t meter_submode;
    uint8_t last_submode = 0xFF;
    bool was_voltage_mode = false;

    for (;;) {
        uint8_t trigger = FPGA_ACQ_DIAG_METER_ADC_TRIGGER;
        bool voltage_mode;

        if (!fpga_meter_adc_sampler_enabled) {
            if (was_voltage_mode) {
                meter_voltage_wave_reset();
                was_voltage_mode = false;
                last_submode = 0xFF;
            }
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }

        vTaskDelay(pdMS_TO_TICKS(1));  /* ~1 ksample/s with a 1 kHz tick. */
        if (!fpga.initialized) continue;
        if (meter_transition_busy) {
            fpga_meter_adc_transition_skips++;
            continue;
        }

        voltage_mode = (current_mode == MODE_MULTIMETER) &&
                       (meter_submode == 0 || meter_submode == 1);

        if (!voltage_mode) {
            if (was_voltage_mode) {
                meter_voltage_wave_reset();
                was_voltage_mode = false;
                last_submode = 0xFF;
            }
            fpga_meter_adc_not_voltage_skips++;
            continue;
        }

        if (!was_voltage_mode || meter_submode != last_submode) {
            meter_voltage_wave_reset();
            last_submode = meter_submode;
            was_voltage_mode = true;
        }

        fpga_meter_adc_enqueue_attempts++;
        if (xQueueSend(spi3_acq_queue, &trigger, 0) == pdTRUE) {
            fpga_meter_adc_enqueue_success++;
        } else {
            fpga_meter_adc_enqueue_drops++;
        }
    }
}

/*
 * SPI3 Acquisition Task (fpga equivalent)
 * Waits on spi3_acq_queue for trigger events, then performs SPI3
 * transfers to read ADC sample data from FPGA.
 *
 * Stock firmware protocol (from fpga_task_annotated.c lines 775-925):
 *   1. Pre-acquisition CS transaction:
 *      CS_ASSERT → spi3_xfer(command_code) → CS_DEASSERT
 *      command_code = ~0x7F ^ voltage_range = 0x80 | (voltage_range & 0x7F)
 *      This tells the FPGA what acquisition to prepare.
 *
 *   2. Bulk data CS transaction (case 2 = normal scope):
 *      CS_ASSERT → spi3_xfer(0xFF) [discard echo] →
 *      512× { spi3_xfer(0xFF) [CH1], spi3_xfer(0xFF) [CH2] } →
 *      CS_DEASSERT
 *
 * Without step 1, the FPGA returns constant/empty data (all 0xFF or
 * all same value) because it hasn't been told what to acquire.
 */

/* Cooperative pause handshake, shared by BOTH acquisition tasks (the
 * queue-driven one below and the warm-handoff continuous one). Protocol (see
 * fpga_acq_pause): requester sets req, clears ack, then waits for a FRESH
 * ack — the task raises ack only at its park point, never inside a CS frame,
 * and re-raises it every parked cycle so a stale ack from a previous pause
 * can never satisfy a new request. Moved out of the warm-handoff #if on
 * 2026-08-20 (audit P0.1): the queue-driven task is periodically active too
 * (display heartbeat every 7 frames), so it needs a real park as well. */
static volatile bool acq_pause_req = false;
static volatile bool acq_pause_ack = false;

/* ── Torn-frame fix (audit 2026-08-20, P0.2) ─────────────────────────────
 * ch1_buf/ch2_buf used to be written IN PLACE, byte-by-byte, over the whole
 * SPI read (~275 µs at /2, tens of ms at slow clocks) while the lower-
 * priority display task read them — a preempting capture spliced two frames
 * through every badge, freq estimate and rendered trace. Now the SPI read
 * lands in heap staging (allocated in fpga_create_tasks; heap not BSS — the
 * main-stack headroom over BSS is ~2 KB, see flash_fs.c's identical note)
 * and is committed by two memcpys (~10 µs) bracketed by acq_frame_gen:
 * odd = commit in progress. Readers that need exact numbers re-read until
 * the generation is even and unchanged; the renderer accepts the residual
 * ~10 µs window as a rare one-frame cosmetic. Side benefit: REJECTED frames
 * (validity gate, hw-timeout refusal) no longer touch the published buffers
 * at all. If staging allocation ever failed, writes fall back in place —
 * old behavior, generation counter simply never advances. */
static volatile uint32_t acq_frame_gen = 0;
static uint8_t *acq_stage_ch1 = NULL;
static uint8_t *acq_stage_ch2 = NULL;

uint32_t fpga_acq_frame_generation(void)
{
    return acq_frame_gen;
}

static volatile uint8_t *acq_write_ch1(void)
{
    return acq_stage_ch1 ? acq_stage_ch1 : fpga.ch1_buf;
}

static volatile uint8_t *acq_write_ch2(void)
{
    return acq_stage_ch2 ? acq_stage_ch2 : fpga.ch2_buf;
}

/* Whether the STAGED / PUBLISHED record is time-ordered (un-rotated at its
 * seam, trigger at 512). Published inside the commit's seqlock window so the
 * flag always describes the record in fpga.ch1_buf -- v18 read the flag of
 * the newest commit against a frame one commit older (2026-09-23). */
static volatile bool acq_stage_ordered = false;
static volatile bool acq_pub_ordered = false;
/* The same for peak detect (M67): the record holds min/max pairs. */
static volatile bool acq_stage_peak = false;
static volatile bool acq_pub_peak = false;
bool fpga_acq_record_peak(void) { return acq_pub_peak; }
/* And averaging (M69): the fractions, staged and published like the samples. */
#if defined(FPGA_HW_EDGE_SELECT) && FPGA_HW_EDGE_SELECT
static int8_t acq_stage_frac[2][FPGA_ADC_BUF_SIZE];
static int8_t acq_pub_frac[2][FPGA_ADC_BUF_SIZE];
static volatile bool acq_stage_avg = false;
static volatile bool acq_pub_avg = false;
#endif
const volatile int8_t *fpga_acq_frac(const volatile uint8_t *p)
{
#if defined(FPGA_HW_EDGE_SELECT) && FPGA_HW_EDGE_SELECT
    if (acq_pub_avg && p >= fpga.ch1_buf && p < fpga.ch1_buf + FPGA_ADC_BUF_SIZE)
        return acq_pub_frac[0] + (p - fpga.ch1_buf);
    if (acq_pub_avg && p >= fpga.ch2_buf && p < fpga.ch2_buf + FPGA_ADC_BUF_SIZE)
        return acq_pub_frac[1] + (p - fpga.ch2_buf);
#else
    (void)p;
#endif
    return NULL;
}
/* And where its trigger is (M68): 512 unless our own FPGA was told otherwise. */
static volatile int32_t acq_stage_trig_idx = 512;
static volatile int32_t acq_pub_trig_idx = 512;

static void fpga_acq_frames_commit(void)
{
    if (acq_stage_ch1 == NULL || acq_stage_ch2 == NULL)
        return;   /* in-place fallback: nothing to copy */
    acq_frame_gen++;                                   /* odd: committing */
    memcpy((void *)fpga.ch1_buf, acq_stage_ch1, FPGA_ADC_BUF_SIZE);
    memcpy((void *)fpga.ch2_buf, acq_stage_ch2, FPGA_ADC_BUF_SIZE);
    acq_pub_ordered = acq_stage_ordered;
    acq_pub_peak = acq_stage_peak;
#if defined(FPGA_HW_EDGE_SELECT) && FPGA_HW_EDGE_SELECT
    if (acq_stage_avg) memcpy(acq_pub_frac, acq_stage_frac, sizeof acq_pub_frac);
    acq_pub_avg = acq_stage_avg;
#endif
    acq_pub_trig_idx = acq_stage_trig_idx;
    acq_frame_gen++;                                   /* even: stable */
}

/* Publish (or refuse) one completed acquisition frame. `hw_to_before` is the
 * spi3_hw_timeouts snapshot taken before the frame's first spi3_xfer: if the
 * counter moved, at least one byte in the buffers is a fabricated timeout
 * 0xFF, not bus data — keep the previous good frame and count the failure so
 * SPI3_BACKOFF_THRESHOLD can actually engage. Constant-but-real data still
 * publishes (a flat line from a quiet input is genuine diagnostic info; a
 * flat line from a wedged SPI peripheral is a lie). Audit 2026-08-20, P0.3.
 * `commit_frames` is false for triggers that never staged sample data (roll
 * mode) — committing there would republish whatever the staging last held,
 * including a previously REJECTED frame. */
static void fpga_acq_publish(uint16_t hw_to_before, bool commit_frames)
{
    if (fpga.spi3_hw_timeouts != hw_to_before) {
        fpga.spi3_timeout_count++;
        fpga.spi3_total_timeouts++;
        return;
    }
    if (commit_frames)
        fpga_acq_frames_commit();
    fpga.spi3_ok_count++;
    fpga.spi3_timeout_count = 0;
    data_ready = true;
}

static void fpga_acquisition_task(void *pv)
{
    (void)pv;
    uint8_t trigger_byte;

    /* Backoff: after consecutive timeouts, wait before retrying */
    #define SPI3_BACKOFF_THRESHOLD  5
    #define SPI3_BACKOFF_MS         2000

    for (;;) {
        /* Park point for fpga_acq_pause() (audit 2026-08-20, P0.1). The queue
         * wait below is bounded (was portMAX_DELAY) purely so a pause request
         * posted while the queue is idle still gets acked within ~100 ms;
         * triggers themselves are unaffected. Always between CS frames. */
        if (acq_pause_req) {
            acq_pause_ack = true;
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }

        /* Wait for trigger from input/housekeeping or timer */
        if (xQueueReceive(spi3_acq_queue, &trigger_byte,
                          pdMS_TO_TICKS(100)) != pdTRUE)
            continue;

        if (!fpga.initialized) continue;

        /* Bus handed to an external SSPI master (fpga_bus_release) — stay
         * off SPI3 entirely to avoid contention with the ESP32. */
        if (fpga.bus_released) continue;

        if (trigger_byte == FPGA_ACQ_DIAG_METER_ADC_TRIGGER) {
            uint8_t sample;
            uint8_t preacq_rx = 0;
            uint8_t selector = fpga_meter_adc_select_byte();
            uint8_t preacq = fpga_preacq_command_byte();
            uint32_t reset_generation = fpga_meter_adc_reset_generation;

            fpga.spi3_probing = true;
            fpga_meter_adc_last_preacq = preacq;
            fpga_meter_adc_last_selector = selector;

            if (fpga_meter_adc_use_preacq) {
                SPI3_CS_ASSERT();
                preacq_rx = spi3_xfer(preacq);
                SPI3_CS_DEASSERT();

                for (volatile int d = 0; d < 100; d++) {}
            }
            fpga_meter_adc_last_preacq_rx = preacq_rx;

            SPI3_CS_ASSERT();
            /* Stock case 5 is a single-byte DMM ADC read. */
            sample = spi3_xfer(selector);
            SPI3_CS_DEASSERT();

            meter_voltage_wave_add_sample(sample);
            fpga_meter_adc_last_sample = sample;
            if (fpga_meter_adc_last_reset_generation != reset_generation) {
                fpga_meter_adc_last_reset_generation = reset_generation;
                fpga_meter_adc_first_sample_after_reset = sample;
            }
            fpga_meter_adc_samples++;
            if (sample == 0xFF) fpga_meter_adc_ff_samples++;
            if (sample == 0x00) fpga_meter_adc_zero_samples++;
            if (sample < fpga_meter_adc_min_sample) fpga_meter_adc_min_sample = sample;
            if (sample > fpga_meter_adc_max_sample) fpga_meter_adc_max_sample = sample;
            fpga.spi3_probing = false;
            continue;
        }

        if (fpga_is_stock_post_h2_spi3_trigger(trigger_byte)) {
            fpga_run_stock_post_h2_spi3_trigger(trigger_byte);
            continue;
        }

        /* Backoff: if we've timed out too many times, pause */
        if (fpga.spi3_timeout_count >= SPI3_BACKOFF_THRESHOLD) {
            fpga.spi3_timeout_count = 0;  /* Reset for next round */
            vTaskDelay(pdMS_TO_TICKS(SPI3_BACKOFF_MS));
            /* Drain any queued triggers that piled up during backoff */
            while (xQueueReceive(spi3_acq_queue, &trigger_byte, 0) == pdTRUE) {}
        }

        fpga.spi3_probing = true;

        /* Snapshot the hw-timeout counter for this whole acquisition (both
         * transactions): fpga_acq_publish() refuses the frame if it moved.
         * Until 2026-08-20 every case below counted OK unconditionally
         * ("Always count as OK for now"), which made 1024 fabricated 0xFF
         * bytes render as a confident flat trace and left the backoff above
         * unreachable from this path (audit P0.3). */
        uint16_t hw_to_before = fpga.spi3_hw_timeouts;

        /*
         * SPI3 Acquisition Protocol (stock firmware fpga_task_annotated.c):
         *
         * Transaction 1 — tell FPGA what to acquire:
         *   CS_ASSERT → spi3_xfer(command_code) → CS_DEASSERT
         *   command_code = 0x80 | (voltage_range & 0x7F)
         *
         * Transaction 2 — bulk data read:
         *   CS_ASSERT → spi3_xfer(0xFF) [discard] →
         *   512× { spi3_xfer(0xFF) [CH1], spi3_xfer(0xFF) [CH2] } →
         *   CS_DEASSERT
         *
         * Previously we skipped transaction 1 because "it didn't matter"
         * — but that was tested when PC6 was HIGH (FPGA SPI disabled).
         * Now that PC6 is LOW and compliance fixes are in, the FPGA may
         * need the command_code to arm its sample buffer.
         */

        /* Transaction 1: Pre-acquisition command */
        SPI3_CS_ASSERT();
        spi3_xfer(fpga_preacq_command_byte());
        SPI3_CS_DEASSERT();

        /* Brief pause between transactions (stock firmware has a few cycles) */
        for (volatile int d = 0; d < 100; d++) {}

        /* Transaction 2: Bulk data read */
        SPI3_CS_ASSERT();

        /* First byte: 0xFF (stock firmware case 2), echo is discarded */
        uint8_t echo = spi3_xfer(0xFF);
        fpga.spi3_first_byte = echo;

        switch (trigger_byte) {

        case 3: /* FPGA_ACQ_NORMAL + 1: Normal scope, 1024 bytes interleaved */
        {
            /* Read 512 interleaved CH1/CH2 sample pairs (1024 bytes total).
             * Stock firmware: ms[0x5B0 + i] for even=CH1, odd=CH2.
             * We separate into ch1_buf/ch2_buf for cleaner rendering. */
            {
                uint8_t first_raw = 0;
                uint8_t varies = 0;
                volatile uint8_t *w1 = acq_write_ch1();
                volatile uint8_t *w2 = acq_write_ch2();

                for (int i = 0; i < 512; i++) {
                    uint8_t ch1_raw = spi3_xfer(0xFF);
                    uint8_t ch2_raw = spi3_xfer(0xFF);

                    /* Capture first 4 raw bytes for diagnostics */
                    if (i < 4) {
                        fpga.diag_ch1_raw[i] = ch1_raw;
                        fpga.diag_ch2_raw[i] = ch2_raw;
                    }

                    /* Track if data varies */
                    if (i == 0) first_raw = ch1_raw;
                    else if (ch1_raw != first_raw) varies = 1;

                    int16_t ch1_cal = (int16_t)ch1_raw + (int16_t)FPGA_ADC_OFFSET;
                    int16_t ch2_cal = (int16_t)ch2_raw + (int16_t)FPGA_ADC_OFFSET;

                    if (ch1_cal < 0) ch1_cal = 0;
                    if (ch1_cal > 255) ch1_cal = 255;
                    if (ch2_cal < 0) ch2_cal = 0;
                    if (ch2_cal > 255) ch2_cal = 255;

                    w1[i] = (uint8_t)ch1_cal;
                    w2[i] = (uint8_t)ch2_cal;
                }

                fpga.diag_data_varies = varies;
            }

            /* Constant data still publishes (diagnostic info — see
             * fpga_acq_publish); frames with fabricated timeout bytes don't. */
            fpga_acq_publish(hw_to_before, true);
            break;
        }

        case 4: /* FPGA_ACQ_DUAL + 1: Dual channel, 2048 bytes */
        {
            /* Stock firmware case 3: reads 0x800 bytes.
             * Same protocol — 0xFF command, then bulk read. */
            volatile uint8_t *w1 = acq_write_ch1();
            volatile uint8_t *w2 = acq_write_ch2();
            for (int i = 0; i < FPGA_ADC_BUF_SIZE; i++) {
                uint8_t raw = spi3_xfer(0xFF);
                int16_t cal = (int16_t)raw + (int16_t)FPGA_ADC_OFFSET;
                if (cal < 0) cal = 0;
                if (cal > 255) cal = 255;
                w1[i] = (uint8_t)cal;
            }
            for (int i = 0; i < FPGA_ADC_BUF_SIZE; i++) {
                uint8_t raw = spi3_xfer(0xFF);
                int16_t cal = (int16_t)raw + (int16_t)FPGA_ADC_OFFSET;
                if (cal < 0) cal = 0;
                if (cal > 255) cal = 255;
                w2[i] = (uint8_t)cal;
            }

            fpga_acq_publish(hw_to_before, true);
            break;
        }

        case 2: /* FPGA_ACQ_ROLL + 1: Roll mode */
        {
            /* Stock firmware case 1: reads 5 bytes for rolling display.
             * CS_ASSERT → 5× spi3_xfer(0xFF) → CS_DEASSERT
             * Bytes: ref, ch1_hi, ch1_lo, ch2_hi, ch2_lo */
            uint8_t roll_b1 = spi3_xfer(0xFF);
            uint8_t roll_b2 = spi3_xfer(0xFF);
            uint8_t roll_b3 = spi3_xfer(0xFF);
            uint8_t roll_b4 = spi3_xfer(0xFF);
            (void)roll_b1; (void)roll_b2; (void)roll_b3; (void)roll_b4;

            /* TODO: store roll samples into circular buffer properly */

            fpga_acq_publish(hw_to_before, false);   /* no staged frame */
            break;
        }

        default:
            break;
        }

        /* CS deassert */
        SPI3_CS_DEASSERT();
        fpga.spi3_probing = false;
    }
}

/* ── Per-mode GPIO posture (2026-08-17) ──────────────────────────────────
 *
 * SOLVED TWO MONTH-OLD SYMPTOMS. Stock applies a per-mode GPIO posture that our
 * runtime never replicated. An MCU reset wipes it while the FPGA's SRAM config
 * survives — which is exactly why the warm handoff (docs/experiments/
 * 2026-08-17-03-warm-handoff-2x2.md) pointed at our runtime rather than at our
 * bit-bang configuration.
 *
 * CHANNEL MASK — ms[0x14] (1 = CH1, 2 = CH2, 3 = BOTH) drives GPIO as well as
 * SPI3 op 0x02. Decoded at stock 0x0802E202, then bench-confirmed A/B/A with a
 * 100 Hz tone on the CH1 jack and 250 Hz on the CH2 jack:
 *
 *   mask 3  PC2 H, PC1 L   op04 = CH1 22.3   op05 = CH2 65.2   <- two channels
 *   mask 1  PC2 H, PC1 H   op04 = CH1 22.5   op05 = CH1 21.8
 *   mask 2  PC2 L, PC1 L   op04 = CH2 64.4   op05 = CH2 65.4
 *
 * We left PC1/PC2 FLOATING, which lands in mask 1 — CH1 routed into BOTH
 * converters. That one fact explains every CH2 symptom we collected: both
 * buffers carrying CH1 at full amplitude, CH1's attenuator moving both, CH2's
 * relay bank moving neither, and two genuinely distinct converters (proved by a
 * 2.6-code offset, t=-357) both fed from one source.
 *
 * We were ALREADY sending op 0x02 = 3 in the arm writes. The GPIO half is the
 * load-bearing one, which is why every reg-0x02 sweep read as negative.
 *
 * ⚠ PC1/PC2 appear in older notes as "swept negative". That sweep PULSED them on
 * an UNCONFIGURED part while hunting config entry — a different question
 * entirely. Do not treat it as covering this.
 */
void fpga_set_channel_mask(uint8_t mask)
{
    /* Configure before driving: a scr/clr write to a floating input does
     * nothing at all, which is the single most repeated measurement bug in this
     * project's history. PC1 = CRL bits 7:4, PC2 = CRL bits 11:8. */
    GPIOC->cfglr = (GPIOC->cfglr & ~0x00000FF0u) | 0x00000330u;   /* PC1,PC2 PP 50MHz */

    switch (mask) {
    case 1:  GPIOC->scr = (1u << 2); GPIOC->scr = (1u << 1); break;  /* CH1  */
    case 2:  GPIOC->clr = (1u << 2); GPIOC->clr = (1u << 1); break;  /* CH2  */
    default: GPIOC->scr = (1u << 2); GPIOC->clr = (1u << 1); break;  /* BOTH */
    }
    fpga.channel_mask = mask;
}

/* See fpga.h. Until 2026-12-21 only scope entry and a volts/div change set
 * the routing, so CH2 switched on with its key, after scope mode was entered
 * with CH2 off, showed CH1's signal until scope mode was entered again
 * (sbarisic, #28; reproduced on unit #1: CH2 span 72 counts with nothing on
 * CH2, 2-3 with the routing right). Plain GPIO, as fpga_apply_vdiv(): no
 * SPI3 frame, so no acq park. */
void fpga_apply_channel_routing(void)
{
    fpga_set_channel_mask(fpga_routing_mask(scope_state_get()));
}

const char *fpga_channel_routing_read(void)
{
    const uint32_t cfg = GPIOC->cfglr, idt = GPIOC->idt;
    if (((cfg >> 4) & 0x3u) == 0u || ((cfg >> 8) & 0x3u) == 0u)
        return "PC1/PC2 not outputs: CH1 into both";
    switch (((idt >> 2) & 1u) << 1 | ((idt >> 1) & 1u)) {
    case 2:  return "PC2 H PC1 L: CH1 and CH2 each on their own converter";
    case 3:  return "PC2 H PC1 H: CH1 into both converters";
    case 0:  return "PC2 L PC1 L: CH2 into both converters";
    default: return "PC2 L PC1 H: not a stock code";
    }
}

/* PC11 = meter MUX enable. Stock drives it HIGH in meter mode and LOW in scope
 * mode, switching WITH the UI mode; ours pinned it LOW unconditionally
 * (main.c, "PC11 LOW (scope)"), so the meter was dead in every scope build and
 * every USART measurement this project ever took was made with the far end
 * switched off. A/B/A on the bench: HIGH -> 276 bytes received, LOW -> 0,
 * HIGH -> 276. */
volatile bool fpga_meter_needs_activation = false;

void fpga_set_meter_mux(bool enable)
{
    GPIOC->cfghr = (GPIOC->cfghr & ~(0xFu << 12)) | (0x3u << 12);  /* PC11 PP 50MHz */
    if (enable) GPIOC->scr = (1u << 11);
    else        GPIOC->clr = (1u << 11);

    /* PC11 alone is necessary but NOT sufficient — bench 2026-08-17: with PC11
     * high the relay audibly clicks and the DMM screen still sits frozen,
     * because a coldtrace build leaves USART2 disabled and skips stock's meter
     * activation entirely (fpga_init bails before it, and the dvom/meter tasks
     * are not created). So entering meter mode must also raise the bus and ask
     * for the activation words; the poll task sends them, off the display
     * task's back. Stock's mirror pair is 0x0800E360 (enter) / 0x0800E3E4
     * (exit): UEN, dvom tasks, PC11, in that order. */
    fpga_usart_scope_enable(enable);
    if (enable) fpga_meter_needs_activation = true;

#if FPGA_METER_SUBMODES
    /*
     * The analog frontend is SHARED. Once meter entry is allowed to posture it
     * per submode (see FPGA_METER_SUBMODES), scope entry has to put the scope's
     * posture back or the scope is wrong after any visit to the meter.
     *
     * Deliberately relays only: no USART sequence, no data_ready reset, and
     * nothing that touches the FPGA's configured/armed state. fpga_scope_reinit()
     * would do all three, and in a coldtrace build the arm state is the thing
     * that took two months to obtain.
     */
    if (!enable) {
        GPIOB->scr = PB11_MASK;   /* PB11 HIGH — FPGA active */
        fpga_set_scope_frontend_ranges(scope_state_get());
    }
#endif
}

/* NOTE: deliberately OUTSIDE the FPGA_WARM_HANDOFF_TEST guard below. The debug
 * shell references these unconditionally, so guarding them broke `make guest`
 * at link time (caught 2026-08-17). The state is two bytes; the guarded part is
 * only the acquisition task's USE of it. */
/* ── Stock's re-arm handshake (2026-08-17) ───────────────────────────────
 *
 * Stock does NOT free-run and read whenever it feels like it. Its acquisition
 * loop is: gate on the timebase (op 0x01 blocks until enough samples have
 * accumulated), read the 0x04/0x05 pair, then RE-ARM by writing reg 0x01 with
 * the timebase index again. Decoded independently twice — from stock's op-01
 * handler here, and by Stlkv on a second unit (issue #18, his section 6).
 *
 * Our acq task has always done the middle step only. Consequences we have
 * actually measured, and expect this to fix:
 *   - Stlkv counted capture glitches in the first ~26 us of the window in
 *     124/168 frames: a sample drops off the plateau and recovers over ~10
 *     samples, which no real signal can do. That is a buffer being read while
 *     it is still being written.
 *   - A free-running buffer can never be compared against itself, which is why
 *     the op04-vs-op05 byte-identity test — the cheapest discriminator we have
 *     for the CH2 fault — is currently impossible to run.
 *
 * RUNTIME-TOGGLEABLE ON PURPOSE. Every FPGA conclusion in this project that
 * turned out to be wrong was a single-shot measurement with no control; the
 * ones that held up were A/B/A. `fpga rearm on|off` flips this between reads
 * with no reflash, so the same boot, the same probe and the same signal can
 * produce both arms of the comparison.
 *
 * Default OFF: free-run is the bench-proven configuration that produced the
 * cold-boot-to-live-trace result, and it stays the default until this is shown
 * to be at least as good on hardware. */
#ifndef FPGA_ACQ_REARM_DEFAULT
#define FPGA_ACQ_REARM_DEFAULT 0
#endif
static volatile bool    acq_rearm_enable = (FPGA_ACQ_REARM_DEFAULT != 0);

/* ── Stock's acquisition GATE (2026-09-13, EXP-30) ───────────────────────
 *
 * The re-arm above is stock's THIRD step. This is its FIRST, and EXP-29
 * showed the re-arm alone does not close the record seam: A/B/A across
 * `fpga rearm` moved the median phase discontinuity from 21.6 samples to
 * 24.1, i.e. not at all. The same experiment showed WHY the seam exists —
 * one discontinuity per record whose location marches through the buffer at
 * a near-constant rate, which is the signature of reading across a live
 * write pointer.
 *
 * The mechanism is a few lines below: in AUTO mode, when no PC0 edge arrives
 * within the wait window, the task "falls through and reads the live buffer".
 * That free-run read has no interlock with the capture engine at all, and in
 * AUTO — the default — it is the common case, not the rare one.
 *
 * With the gate on, a missing trigger is a timeout and we do NOT read. Only
 * a genuine data-ready edge produces a record.
 *
 * USE IT WITH THE RE-ARM. Stock does both, and they are load-bearing for
 * each other: the gate waits for PC0, and the re-arm is what starts the next
 * capture so another PC0 can arrive. Gate ON with re-arm OFF risks the
 * documented stopped-engine deadlock (PC0 is not spontaneous when the engine
 * is not running), which is exactly why the old fallback read exists.
 *
 * DEFAULT OFF. Free-run is the bench-proven configuration that produced the
 * cold-boot-to-live-trace result, and this stays opt-in until it is shown to
 * be at least as good on hardware. Runtime-toggleable so one boot, one probe
 * and one signal can produce every arm of the comparison. */
#ifndef FPGA_ACQ_GATE_DEFAULT
#define FPGA_ACQ_GATE_DEFAULT 0
#endif
static volatile bool    acq_gate_enable = (FPGA_ACQ_GATE_DEFAULT != 0);
/* EXP-40 (2026-09-14): a settle time AFTER the re-arm write, before the next
 * read. Stock's op-01 handler is gated on `tbl[0x0804D833 + tb] + 0x32`
 * elapsed since the last arm — a TIME table (u8, ~1024/fs in 10 ms units:
 * 9/21/41/82 at codes 0x10..0x13), not a status bit. EXP-29 re-armed and then
 * read ~30 ms later regardless of timebase, i.e. mid-capture at every code
 * slower than 0x0E; this is the missing half. 0 = no wait (EXP-29's shape).
 * Runtime `fpga rearmwait <ms>`; the bench script derives ms from the rate
 * table so there is one source. */
static volatile uint16_t acq_rearm_wait_ms = 0;
/* EXP-41/42 (2026-09-14): the AUTO edge-wait budget, runtime-settable. PC0
 * is a real data-ready line: a READ starts a capture, the capture completes
 * when the ADC crosses the reg-0x08 trigger level, and completion pulses PC0
 * once (idle produces nothing; a reg-01 write produces nothing). The compiled
 * 25 ms budget is shorter than the capture at every code slower than 0x0E
 * (82 ms at 0x10), so the AUTO fallback always read mid-capture — the seam.
 * `fpga autowait <ms>`; 0 = the compiled default. */
static volatile uint16_t acq_auto_wait_ms = 0;
/* The digital trigger level in force: SPI3 reg 0x08, an unsigned ADC code.
 * The boot arm burst writes stock's captured 0xAD (173); every bench signal
 * since 2026-08 peaked near 160, so PC0 "never fired" for a month (EXP-41).
 * fpga_reconcile_trigger_after_arm() hands the register to the UI level
 * right after the arm; fpga_apply_trigger_level() is the ONLY runtime path. */
static volatile uint8_t acq_trig_code = 0xAD;
static volatile int32_t acq_trig_q4 = 0xAD * 16;     /* the same, in 1/16 codes (trig_level.h) */
/* Poll start after a handover = one fill + this. Stock's bitstream holds
 * ~200 ms first, so 100 is early enough there; ours refills at once. */
#ifndef FPGA_ACQ_POLL_MARGIN_MS
#define FPGA_ACQ_POLL_MARGIN_MS 100
#endif
/* EXP-47: a reg-0x08 or reg-0x01 write drops the capture in flight (NORMAL
 * stayed frozen after level +100 -> 0). The apply entry points raise this;
 * the acq task clears capture_in_flight on it and re-primes. */
static volatile bool acq_reprime_req = false;
/* EXP-45 (2026-09-14): gap between the 0x04 and 0x05 reads of a pair. Shell
 * reads 50 ms apart each produce a PC0 edge; the task's back-to-back pair
 * (~140 us apart at /2) produces none, which is why NORMAL could not sustain
 * itself. Runtime `fpga pairgap <ms>`, default 0 = the historical shape. */
static volatile uint16_t acq_pair_gap_ms = 0;
/* EXP-46 (2026-09-14): (a) delay between a PC0 edge and the pair read that
 * consumes it — gated AUTO shows exactly 0.50 edges per pair at any pair
 * gap: the read issued immediately on the edge never yields the next edge,
 * the fallback read 327 ms later always does. (b) an explicit SPI3 clock for
 * the task's reads (0..7 = /2../256; 0xFF = leave whatever is set) — shell
 * reads at /256 yield an edge every time. */
static volatile uint16_t acq_post_edge_ms = 0;
static volatile uint16_t acq_poll_gap_ms = 30;   /* EXP-54: poll cadence after the poll start (stock: 29 ms) */
static volatile bool     acq_unrotate = true;    /* 2026-09-22: seam-based (dev plan 2.3); `fpga unrotate off` for the raw record */
static volatile int16_t  acq_unrotate_offset = 0;
static volatile uint8_t  acq_read_br = 0xFF;
/* EXP-72 (2026-10-05): handover log. One entry per PC0-strobed read: ms
 * since the previous handover, roll reads polled in between, strobes on this
 * pair. Heap block taken on the first `fpga holdlog on` (coldtrace static RAM
 * is full); recorded in the task, so the measured window carries no shell
 * traffic. */
static fpga_holdlog_ent_t *acq_holdlog;
static volatile uint16_t   acq_holdlog_n;
static volatile bool       acq_holdlog_on;
/* EXP-72: AUTO budget measured from the last HANDOVER instead of the last
 * commit. ON (default since EXP-72): once no handover has come for a whole
 * budget, every roll read is shown (33/s at 0x10) -- what stock does with a
 * quiet input. OFF (v0.4.1 behaviour, `fpga autolive off`): AUTO commits one
 * roll read per budget (2.1/s) and discards the rest. Either way a triggering
 * input shows only handed-over records (3.4/s at 0x10, the FPGA's hold). */
static volatile bool       acq_auto_live = true;
void fpga_acq_auto_live_set(bool on) { acq_auto_live = on; }
bool fpga_acq_auto_live_get(void)    { return acq_auto_live; }
/* AUTO without a trigger on stock's design shows whole records (acq_seek.h).
 * Off: the memory as it is read, as before 2026-12-19. */
static volatile bool       acq_seek_on = true;
void fpga_acq_seek_set(bool on) { acq_seek_on = on; }
bool fpga_acq_seek_get(void)    { return acq_seek_on; }
bool fpga_holdlog_start(void)
{
    if (!acq_holdlog)
        acq_holdlog = (fpga_holdlog_ent_t *)pvPortMalloc(FPGA_HOLDLOG_N * sizeof(fpga_holdlog_ent_t));
    if (!acq_holdlog) return false;
    acq_holdlog_on = false;
    acq_holdlog_n = 0;
    acq_holdlog_on = true;
    return true;
}
void fpga_holdlog_stop(void) { acq_holdlog_on = false; }
bool fpga_holdlog_active(void) { return acq_holdlog_on; }
uint16_t fpga_holdlog_count(void) { return acq_holdlog_n; }
bool fpga_holdlog_get(uint16_t i, fpga_holdlog_ent_t *out)
{
    if (!acq_holdlog || i >= acq_holdlog_n) return false;
    *out = acq_holdlog[i];
    return true;
}
static volatile uint32_t acq_gate_skips = 0;   /* reads the gate prevented */
/* Reg 0x01 value currently in force -- the ONE variable that mirrors the
 * hardware register. 0x08 is what the arm block writes at config time; the
 * re-arm must rewrite THIS, not a constant, or it would silently undo any
 * timebase the UI or the shell has selected.
 *
 * 2026-08-19: that comment described an intent the code never implemented.
 * The UI's timebase button wrote scope_state.timebase_idx and nothing else;
 * this variable was reachable only from `fpga rate`. So the firmware carried
 * TWO notions of "current timebase" -- one that labelled the axis and one
 * that drove the hardware -- and they were observed diverging on a stock
 * boot (0x0A on the display, 0x08 in the register). It stayed invisible only
 * because both codes are in the uncalibrated band, so the label read "--".
 * Once scope_timebase.c gave the labels real measured rates, the same bug
 * would have printed a confident, wrong s/div. fpga_apply_timebase() below
 * is now the single entry point, and the button calls it. */
static volatile uint8_t acq_rate_idx     = 0x08;

/* ── USART2 late bring-up (2026-08-17) ───────────────────────────────────
 *
 * Coldtrace builds define FPGA_USART_SILENT_SCOPE, which leaves USART2 fully
 * disabled (UEN clear) so the wire is electrically dark. That was necessary for
 * the config-entry experiments and is now probably obsolete: config entry is
 * solved, and stock's own order is USART2 DISABLED during config (Exp E dumped
 * CTRL1=0x0000002c at the CONFIG_ENABLE instant — RE/TE/RDBFIEN set, UEN clear)
 * and enabled only afterwards.
 *
 * Why this matters for CH2: stock's documented command table puts SCOPE CHANNEL
 * CONFIGURATION on USART2, not SPI3 — cmd 0x01 is "Configure channel, Type 0
 * (CH1) / Type 1 (CH2)", and 0x0B-0x11 are channel/trigger/timebase
 * (FPGA_TASK_ANALYSIS.md). We have spent a month hunting a channel selector on
 * SPI3 while the command that names itself "configure channel" lives on a bus
 * this build switches off.
 *
 * A previous attempt brought USART2 up by hand-poking CTRL1 from the shell and
 * saw no echo frame return. PA2 is configured as AF push-pull even under the
 * silent flag, so that was not a pin artifact — but a hand poke is a weak
 * instrument, so this does the bring-up the same way fpga_init does and REPORTS
 * THE REGISTERS BACK so the precondition is verified rather than assumed. */
void fpga_usart_scope_enable(bool on)
{
    if (on) {
        USART2->ctrl1 = 0;
        USART2->baudr = system_core_clock / 2 / FPGA_USART_BAUD;
        USART2->ctrl1 |= (1 << 2);   /* RE      */
        USART2->ctrl1 |= (1 << 3);   /* TE      */
        USART2->ctrl1 |= (1 << 5);   /* RDBFIEN */
        USART2->ctrl1 |= (1 << 13);  /* UEN     */
        NVIC_SetPriority(USART2_IRQn, 5);
        NVIC_EnableIRQ(USART2_IRQn);
    } else {
        NVIC_DisableIRQ(USART2_IRQn);
        USART2->ctrl1 = 0;
    }
}

uint32_t fpga_usart_ctrl1(void) { return USART2->ctrl1; }
uint32_t fpga_usart_baudr(void) { return USART2->baudr; }

void fpga_acq_rearm_set(bool on)      { acq_rearm_enable = on; }
bool fpga_acq_rearm_get(void)         { return acq_rearm_enable; }
void fpga_acq_gate_set(bool on)       { acq_gate_enable = on; }
void fpga_acq_rearm_wait_set(uint16_t ms) { acq_rearm_wait_ms = ms; }
void fpga_acq_auto_wait_set(uint16_t ms)  { acq_auto_wait_ms = ms; }
/* AUTO edge-wait budget in force. Override if set; else derived from the
 * timebase in force: 4x the 1024-sample fill at that rate (EXP-42: edges per
 * pair saturate by ~3.6x at 0x10), clamped to [compiled 25 ms, 1000 ms] —
 * codes slower than ~0x12 fall back to free-run reads past the cap rather
 * than freezing AUTO for seconds. Unmeasured codes (rate 0) get the compiled
 * value. */
uint16_t fpga_acq_auto_wait_get(void)
{
    if (acq_auto_wait_ms) return acq_auto_wait_ms;
    float fs = scope_timebase_sample_rate(acq_rate_idx);
    if (fs <= 0.0f) return FPGA_AUTO_TRIG_WAIT_MS;
    /* Must exceed the post-edge re-arm bracket (EXP-46) by a couple of fills,
     * or the fallback read lands while the FPGA still refuses to arm. */
    float ms = 3.0f * 1024.0f / fs * 1000.0f + 230.0f;
    if (ms < (float)FPGA_AUTO_TRIG_WAIT_MS) ms = (float)FPGA_AUTO_TRIG_WAIT_MS;
    if (ms > 1000.0f) ms = 1000.0f;
    /* A record that starts after the trigger (M68) takes that much longer. */
    if (fpga_acq_pos_samples_after() > 1024)
        ms += (float)(fpga_acq_pos_samples_after() - 1024) / fs * 1000.0f;
    if (ms > 60000.0f) ms = 60000.0f;
    return (uint16_t)ms;
}
bool fpga_acq_auto_wait_is_override(void) { return acq_auto_wait_ms != 0; }

/* ── Trigger state for the UI (F05, softkey UI P2 slice 2, 2026-12-16) ──
 * The badge used to be fixed text per mode: "Trig'd" in NORMAL whether or
 * not anything had triggered. The acquisition task publishes what it saw;
 * this turns it into the state a scope shows. "Recent" is two of the
 * FPGA's own cycles (a 1024-sample fill plus the ~200 ms hold, EXP-72) plus
 * slack, at least a second, so the badge does not flicker between records. */
static volatile uint32_t acq_trig_last_tick;   /* last committed TRIGGERED record */
static volatile bool     acq_trig_any;         /* one has been committed at all */
static volatile bool     acq_single_done_pub;  /* SINGLE has its record */
static volatile bool     acq_single_rearm_req; /* the UI asked for another */

void fpga_acq_single_rearm(void) { acq_single_rearm_req = true; }

fpga_trig_state_t fpga_acq_trigger_state(void)
{
    const scope_state_t *ss = scope_state_get();
    const trigger_mode_t mode = ss ? ss->trigger.mode : TRIG_AUTO;
    if (mode == TRIG_SINGLE)
        return acq_single_done_pub ? FPGA_TRIG_ST_DONE : FPGA_TRIG_ST_ARMED;
    const float fs = scope_timebase_sample_rate(acq_rate_idx);
    uint32_t window_ms = (fs > 0.0f) ? (uint32_t)(2.0f * (1024.0f / fs * 1000.0f + 250.0f)) + 500u
                                     : 1500u;
    if (window_ms < 1000u) window_ms = 1000u;
    const bool recent = acq_trig_any &&
        (xTaskGetTickCount() - acq_trig_last_tick) <= pdMS_TO_TICKS(window_ms);
    if (recent) return FPGA_TRIG_ST_TRIGD;
    return (mode == TRIG_NORMAL) ? FPGA_TRIG_ST_WAIT : FPGA_TRIG_ST_AUTO;
}
void fpga_acq_pair_gap_set(uint16_t ms)   { acq_pair_gap_ms = ms; }
void fpga_acq_post_edge_set(uint16_t ms)  { acq_post_edge_ms = ms; }
/* Post-edge delay in force. Override if set; else DERIVED (EXP-46, 2026-09-14,
 * six predicted brackets at 0x0E/0x0F/0x10/0x11/0x12 all hit): after PC0
 * announces the trigger the FPGA will not arm again until one 1024-sample
 * fill plus ~180-210 ms has elapsed — a read before that is ignored and the
 * next capture never starts (why NORMAL froze and gated AUTO sat at exactly
 * 0.50 edges per pair). fill + 230 ms leaves ~30 ms over the measured
 * bracket. Unmeasured rates get 600 ms. */
uint16_t fpga_acq_post_edge_get(void)
{
    if (acq_post_edge_ms) return acq_post_edge_ms;
    float fs = scope_timebase_sample_rate(acq_rate_idx);
    if (fs <= 0.0f) return 600u;
    /* EXP-54: poll START after a handover. The FPGA holds ~189 ms then needs
     * one fill before the next record can be complete (EXP-46's bracket);
     * start polling a little early -- a read before completion is harmless. */
    float ms = 1024.0f / fs * 1000.0f + (float)FPGA_ACQ_POLL_MARGIN_MS;
    if (ms > 5000.0f) ms = 5000.0f;
    return (uint16_t)ms;
}
bool fpga_acq_post_edge_is_override(void) { return acq_post_edge_ms != 0; }
/* EXP-48/49 (2026-09-14): from the edge until the bracket ends the FPGA holds
 * the completed record and ignores reads as arms, so the record can be read
 * (and committed) at edge + fill + margin instead of at the bracket's end;
 * the ARMING read is then issued at fpga_acq_post_edge_get(). Same records
 * per second, each one ~200 ms sooner. Unmeasured rates: 300 ms. */
void     fpga_acq_poll_gap_set(uint16_t ms)  { acq_poll_gap_ms = ms ? ms : 30u; }
/* Rising/Falling is an MCU-side filter: the FPGA fires on either edge and no
 * register selects one (EXP-53 50j, EXP-55). Default ON, so the Trigger Edge
 * setting means what it says in NORMAL/SINGLE; `fpga edgefilter off` restores
 * the either-edge behaviour for comparison. */
static bool acq_edge_filter = true;
/* M66 (2026-12-18): our own bitstream selects the edge itself, reg 0x09:
 * bits 1..0 = 0 either / 1 rising / 2 falling, bits 7..4 = hysteresis in ADC
 * counts (unit #1's noise peaks at 2.5). Only builds that carry that bitstream
 * define FPGA_HW_EDGE_SELECT; stock's has no such register. The MCU filter
 * stays on behind it, for the one record begun before a change. `fpga
 * edgefilter off` asks for either edge here too, so it still means "both". */
#ifndef FPGA_HW_EDGE_SELECT
#define FPGA_HW_EDGE_SELECT 0
#endif
#define FPGA_HW_EDGE_HYST 4u
/* Peak detect compares every ADC sample, thousands of times more of them, so
 * rarer noise extremes count. */
#define FPGA_HW_EDGE_HYST_PEAK 6u
/* Averaging takes the noise well below a count, so small signals can trigger.
 * The FPGA counts this one in eighths: half a count. */
#define FPGA_HW_EDGE_HYST_AVG 4u
/* Record format, reg 0x0A (M67): bit 1 = time-ordered by the FPGA (`fpga
 * unrotate`), bit 0 = peak detect. 0 / -1 = stock's rotated format. */
static volatile fpga_acquire_t acq_mode = FPGA_ACQ_PLAIN;
static volatile int16_t acq_hw_fmt = -1;
bool fpga_acq_peak_set(bool on)
{
    return fpga_acq_mode_set(on ? FPGA_ACQ_PEAK : FPGA_ACQ_PLAIN);
}
bool fpga_acq_mode_set(fpga_acquire_t m)
{
    if (!FPGA_HW_EDGE_SELECT || (unsigned)m >= FPGA_ACQ_MODES) return false;
    acq_mode = m;
    return true;
}
fpga_acquire_t fpga_acq_mode_requested(void) { return acq_mode; }
/* Our design's fast engine (codes 0x00-0x06 and 0x08, M72) has neither mode,
 * and averaging needs the 25 converter readings per sample of 0x0B (M71). The
 * setting is kept; the FPGA gets plain samples until the timebase allows it. */
bool fpga_acq_mode_possible(fpga_acquire_t m)
{
    const uint8_t code = acq_rate_idx;
    if (m == FPGA_ACQ_PEAK)    return code == 0x07u || code >= 0x09u;
    if (m == FPGA_ACQ_AVERAGE) return code >= 0x0Bu;
    return true;
}
static inline bool acq_mode_now(fpga_acquire_t m) { return acq_mode == m && fpga_acq_mode_possible(m); }
fpga_acquire_t fpga_acq_mode_active(void)
{
    return acq_hw_fmt <= 0 ? FPGA_ACQ_PLAIN : (acq_hw_fmt & 1) ? FPGA_ACQ_PEAK :
           (acq_hw_fmt & 4) ? FPGA_ACQ_AVERAGE : FPGA_ACQ_PLAIN;
}
bool fpga_acq_peak_supported(void) { return FPGA_HW_EDGE_SELECT != 0; }
bool fpga_acq_peak_requested(void) { return acq_mode == FPGA_ACQ_PEAK; }
bool fpga_acq_peak_active(void)  { return acq_hw_fmt > 0 && (acq_hw_fmt & 1); }
static inline bool acq_hw_ordered(void) { return acq_hw_fmt > 0 && (acq_hw_fmt & 2); }
/* Trigger position, reg 0x0B (M68): the samples from the trigger to the end of
 * the record. -1 = never written, and the FPGA boots at 512. */
static volatile int32_t acq_hw_pos = -1;
bool    fpga_acq_pos_supported(void)     { return FPGA_HW_EDGE_SELECT != 0; }
int32_t fpga_acq_pos_samples_after(void) { return acq_hw_pos; }
static volatile uint8_t acq_foreign = 0;
bool fpga_wrong_design(void) { return acq_foreign >= ACQ_FOREIGN_LIMIT; }
bool fpga_acq_trig_index(const volatile uint8_t *rec, bool rising, int32_t *idx)
{
    /* Exact by construction in peak detect and at any moved position: our FPGA
     * counts from the sample that fired. In an averaged record the crossing
     * can look one sample early, because its counts are rounded. */
    if (fpga_acq_record_peak() || acq_pub_trig_idx != 512 ||
        (acq_pub_ordered && fpga_acq_frac(fpga.ch1_buf) != NULL)) {
        *idx = acq_pub_trig_idx;
        return true;
    }
    *idx = trig_edge_anchor(rec, (int)acq_trig_code + (int)FPGA_ADC_OFFSET, rising);
    return *idx >= 0;
}
int fpga_acq_trig_anchor(const volatile uint8_t *rec, bool rising)
{
    int32_t i;
    return (fpga_acq_trig_index(rec, rising, &i) && i >= 0 && i < (int32_t)FPGA_ADC_BUF_SIZE) ? (int)i : -1;
}
static volatile int16_t acq_hw_edge_reg = -1;    /* reg 0x09 in force; -1 = not written */
int16_t  fpga_acq_hw_edge_get(void)          { return acq_hw_edge_reg; }
void     fpga_acq_edge_filter_set(bool on)   { acq_edge_filter = on; }
bool     fpga_acq_edge_filter_get(void)      { return acq_edge_filter; }
uint16_t fpga_acq_poll_gap_get(void)         { return acq_poll_gap_ms; }
void fpga_acq_unrotate_set(bool on)           { acq_unrotate = on; }
bool fpga_acq_unrotate_get(void)              { return acq_unrotate; }
bool fpga_acq_record_time_ordered(void)       { return acq_pub_ordered; }
bool fpga_meter_wave_available(void)
{
    /* Mirrors the task-creation chain in fpga_init(): only the stock-path
     * branch creates fpga_meter_adc_sampler_task. */
#if FPGA_BUS_RELEASED_BOOT || FPGA_WARM_HANDOFF_TEST || FPGA_USART_SILENT_SCOPE
    return false;
#else
    return true;
#endif
}
void fpga_acq_unrotate_offset_set(int16_t n)  { acq_unrotate_offset = n; }
int16_t fpga_acq_unrotate_offset_get(void)    { return acq_unrotate_offset; }

#if FPGA_WARM_HANDOFF_TEST
static void fpga_acq_rotate(volatile uint8_t *buf, uint32_t k)
{
    static uint8_t tmp[FPGA_ADC_BUF_SIZE];
    uint8_t *b = (uint8_t *)buf;
    memcpy(tmp, b + k, FPGA_ADC_BUF_SIZE - k);
    memcpy(tmp + (FPGA_ADC_BUF_SIZE - k), b, k);
    memcpy(b, tmp, FPGA_ADC_BUF_SIZE);
}

/* Un-rotate a strobed record into time order (dev plan 2.3, 2026-09-22).
 *
 * The committed record is one continuous 1024-sample segment rotated so its
 * seam sits at the FPGA's write pointer, with the trigger 512 samples after
 * the seam (EXP-53/54). The pointer is not recoverable from MCU timestamps
 * (EXP-53 postscript: PC0 strobes 6-9 us after the read, so the EXP-52
 * latency model this replaces measured nothing), but the seam itself is
 * visible in the data: trig_edge_find_seam() returns the oldest sample when
 * the step there stands out (>= 2x every other step). Both channels share the
 * pointer, so both are rotated by the CH1 seam (CH2's if CH1 has none).
 * After this, index 0 is the oldest sample and the trigger is at index 512.
 *
 * Not applied when no seam stands out: for an integer number of periods the
 * wrap is already continuous; for a fast signal the pointer is not
 * recoverable and the record is left as read (and the soft trigger still
 * aligns the display). Not for reads that found no record (not strobed):
 * see fpga_acq_sort_roll().
 *
 * Returns the rotation applied (0..1023), or -1 when none was. */
static int32_t fpga_acq_unrotate_staging(bool handover)
{
    if (!handover) return -1;
    if (acq_hw_ordered()) return 0;              /* M67: arrived in time order */
    if (fpga_acq_peak_active()) return -1;       /* min/max pairs: no seam to find */
    volatile uint8_t *bufs[2] = { acq_write_ch1(), acq_write_ch2() };
    uint32_t k = 0;
    /* Value step first, then linear prediction (fast periodic records whose
     * segments meet at similar values; bench 2026-09-22: 3/10 records at
     * 201 Hz / 0x10 kept an internal break with the value step alone). */
    if (!trig_edge_find_seam_any(bufs[0], &k) && !trig_edge_find_seam_any(bufs[1], &k))
        return -1;
    if (!acq_unrotate) return (int32_t)k;        /* reported (status), not applied */
    if (k == 0) return 0;
    for (int c = 0; c < 2; c++)
        fpga_acq_rotate(bufs[c], k);
    return (int32_t)k;
}

#if !FPGA_HW_EDGE_SELECT
/* The memory itself at 5 kS/s and below (acq_seek.h). CH2 is read after CH1,
 * so the pointer has moved on 1 to 3 samples: each channel by its own seam. */
static void fpga_acq_sort_roll(void)
{
    volatile uint8_t *bufs[2] = { acq_write_ch1(), acq_write_ch2() };
    uint32_t k;
    for (int c = 0; acq_unrotate && c < 2; c++)
        if (trig_edge_find_seam_any(bufs[c], &k) && k != 0)
            fpga_acq_rotate(bufs[c], k);
}
#endif
#endif
void fpga_acq_read_br_set(uint8_t br)     { acq_read_br = br; }
uint8_t fpga_acq_read_br_get(void)      { return acq_read_br; }
uint16_t fpga_acq_pair_gap_get(void)    { return acq_pair_gap_ms; }
uint8_t fpga_acq_trig_code_get(void)      { return acq_trig_code; }

/* UI trigger level (-100..100, screen pixels about mid-scale, the renderer's
 * own convention: SCOPE_LEVEL_SPAN rows == 256 counts) -> reg 0x08 code. The height
 * comes from scope_geom.h, the renderer's own definition: until 2026-12-15 it
 * was a literal 206 here that had to be kept in step by hand; the softkey
 * bar changed it to 192 and the measurement strip to 168. */
_Static_assert((int)(-FPGA_ADC_OFFSET) == TRIG_LEVEL_FIRE_OFFSET,
               "trig_level.h's fire offset is the record's -28");
/* The saved/remote level counts from the trigger source's 0 V, which the
 * vertical position (#146) moves off code 156: this is where it is on the
 * wire, in sixteenths of a code. */
static int32_t trig_zero_q4(void);
static int32_t trig_q4_clamp(int32_t q4)
{
    return q4 < TRIG_LEVEL_Q4_MIN ? TRIG_LEVEL_Q4_MIN : q4 > TRIG_LEVEL_Q4_MAX ? TRIG_LEVEL_Q4_MAX : q4;
}
uint8_t fpga_trigger_code_from_level(int level)
{
    return trig_level_code(trig_level_q4_at(level, 0, trig_zero_q4()));
}
uint16_t fpga_acq_rearm_wait_get(void)  { return acq_rearm_wait_ms; }
bool fpga_acq_gate_get(void)          { return acq_gate_enable; }
uint32_t fpga_acq_gate_skips(void)    { return acq_gate_skips; }
void fpga_acq_rate_idx_set(uint8_t v) { acq_rate_idx = v; }
uint8_t fpga_acq_rate_idx_get(void)   { return acq_rate_idx; }

/* See fpga.h. Push a timebase code to the hardware NOW and record it as the
 * value in force, so the axis label and the sample rate cannot disagree.
 *
 * Writing immediately rather than leaving it to the re-arm is deliberate:
 * acq_rearm_enable defaults OFF, so relying on the re-arm loop would mean the
 * button still did nothing on a default build. Parking the acquisition task
 * first is the same discipline every shell command that touches SPI3 uses --
 * an interleaved CS frame corrupts both transfers. If the task will not park
 * we skip the register write and report failure rather than risk the bus;
 * the caller keeps the old rate, which is honest, where a torn write would
 * leave the hardware at an unknown rate the label could not describe. */
void fpga_reconcile_timebase_after_arm(void);                 /* below */

/* One CS-framed scope-engine register write: opcode byte, value byte.
 * Same shape as the five arm writes (fpga.c, FPGA_CONFIG_B_ARM block) — these
 * are runtime opcodes on the configured user design, NOT Gowin config-port
 * opcodes, and are bench-proven safe against a live design.
 * Defined OUTSIDE the FPGA_WARM_HANDOFF_TEST block deliberately: its callers
 * (fpga_apply_timebase below) exist in every build, and in non-warmtest
 * builds only reach it behind fpga_acq_pause(), whose constant-false stub
 * dead-codes the call — leaving the definition inside the block produced a
 * "used but never defined" warning on app/emu/guest builds. */
static void fpga_scope_write_reg(uint8_t reg, uint8_t val)
{
    SPI3_CS_ASSERT();
    spi3_xfer(reg);
    spi3_xfer(val);
    SPI3_CS_DEASSERT();
}

bool fpga_apply_timebase(uint8_t code)
{
    if (!fpga_acq_pause())
        return false;
    fpga_scope_write_reg(0x01, code);
    acq_rate_idx = code;
    acq_reprime_req = true;
    fpga_acq_resume();
    return true;
}

/* Trigger sibling of fpga_apply_timebase (EXP-41, 2026-09-14): write the
 * digital trigger level (reg 0x08, unsigned ADC code) and record what is in
 * force. The level is the UI's -100..100; the code is what the FPGA compares
 * the ADC against to complete a capture and pulse PC0. Returns false if the
 * acquisition task would not park, in which case nothing was written. */
bool fpga_apply_trigger_level(int level)
{
    return fpga_apply_trigger_q4(trig_level_q4_at(level, 0, trig_zero_q4()));
}

/* Reg 0x08 and the record of it; the caller owns SPI3. Our design takes the
 * sixteenths in a third byte (M70). */
static void trig_level_write(int32_t q4)
{
#if FPGA_HW_EDGE_SELECT
    SPI3_CS_ASSERT();
    spi3_xfer(0x08);
    spi3_xfer((uint8_t)(q4 >> 4));
    spi3_xfer((uint8_t)(q4 << 4));
    SPI3_CS_DEASSERT();
#else
    q4 = (q4 + 8) & ~15;
    fpga_scope_write_reg(0x08, (uint8_t)(q4 >> 4));
#endif
    acq_trig_q4 = q4;
    acq_trig_code = trig_level_code(q4);
}

int32_t fpga_acq_trig_q4_get(void) { return acq_trig_q4; }
bool    fpga_acq_fine_level(void)  { return FPGA_HW_EDGE_SELECT && acq_mode_now(FPGA_ACQ_AVERAGE); }

bool fpga_apply_trigger_q4(int32_t q4)
{
    scope_state_t *ss = scope_state_get();
    if (q4 < TRIG_LEVEL_Q4_MIN) q4 = TRIG_LEVEL_Q4_MIN;
    if (q4 > TRIG_LEVEL_Q4_MAX) q4 = TRIG_LEVEL_Q4_MAX;
    if (!fpga_acq_pause())
        return false;
    trig_level_write(q4);
    trig_level_split_at(acq_trig_q4, trig_zero_q4(), &ss->trigger.level, &ss->trigger.fine);
    acq_reprime_req = true;
    fpga_acq_resume();
    return true;
}

/* Trigger SOURCE: reg 0x06, 0x00 = CH1, 0x01 = CH2 (desk sweep 2026-08-15;
 * EXP-72: 0x01 with CH2 undriven gave zero handovers, 0x00 restored them).
 * Until 2026-12-16 nothing wrote it after the arm burst's 0x00, so the
 * "CH2" source in Settings moved the display's soft trigger and the mask's
 * refusal while the hardware kept triggering on CH1. */
static volatile uint8_t acq_trig_src;          /* 0 CH1, 1 CH2: what is in force */
uint8_t fpga_acq_trig_source_get(void) { return acq_trig_src; }
static int32_t trig_zero_q4(void)
{
    return ((int32_t)TRIG_LEVEL_ZERO_CODE + scope_zero_pos(acq_trig_src)) * 16;
}

/* A source with its 0 V somewhere else (vertical position) takes the level
 * with it: the code moves by the difference, so the level keeps its volts. */
bool fpga_apply_trigger_source(uint8_t src)
{
    if (src > 1u)
        return false;
    if (!fpga_acq_pause())
        return false;
    const int32_t d = ((int32_t)scope_zero_pos(src) - (int32_t)scope_zero_pos(acq_trig_src)) * 16;
    fpga_scope_write_reg(0x06, src);
    acq_trig_src = src;
    if (d != 0) {
        scope_state_t *ss = scope_state_get();
        trig_level_write(trig_q4_clamp(acq_trig_q4 + d));
        trig_level_split_at(acq_trig_q4, trig_zero_q4(), &ss->trigger.level, &ss->trigger.fine);
    }
    acq_reprime_req = true;
    fpga_acq_resume();
    return true;
}

int fpga_vpos_get(uint8_t ch) { return scope_zero_pos(ch ? 1u : 0u); }

/* Vertical position (#146): 0 V at record 128 + p on channel ch (0/1), by
 * re-arming its offset reference from the factory page at stock level
 * 28 + p (scope_zero.h). The plot keeps record 128 on the band's middle, so
 * the trace moves; when ch is the trigger source the level's code moves
 * with it and keeps its volts. Refused (false, nothing changed) without a
 * page pair for the channel, for CH2 in a build whose CH2 reference is not
 * driven, or when the acquisition task will not park. */
bool fpga_apply_vpos(uint8_t ch, int p)
{
    if (ch > 1u)
        return false;
#if !FPGA_CH2_TRIGGER
    if (ch == 1u)
        return false;
#endif
    if (!scope_zero_from_page(ch))
        return false;
    p = scope_vpos_clamp(p);
    const int old = scope_zero_pos(ch);
    if (p == old)
        return true;
    scope_state_t *ss = scope_state_get();
    uint8_t r = ch ? ss->ch2.vdiv_idx : ss->ch1.vdiv_idx;
    if (r >= VDIV_COUNT) r = (uint8_t)(VDIV_COUNT - 1);
    const bool src = (ch == acq_trig_src);
    if (src && !fpga_acq_pause())
        return false;
    scope_zero_set_pos(ch, p);
    scope_zero_arm(ch, r);
    if (src) {
        trig_level_write(trig_q4_clamp(acq_trig_q4 + (int32_t)(p - old) * 16));
        trig_level_split_at(acq_trig_q4, trig_zero_q4(), &ss->trigger.level, &ss->trigger.fine);
        acq_reprime_req = true;
        fpga_acq_resume();
    }
    return true;
}

/* Vertical sibling of fpga_apply_timebase(), for the same vintage of bug
 * found the same way (EXP-19, 2026-08-20: every Vpp in the badge-validation
 * grid refused). The UI's vdiv button mutated scope_state.vdiv_idx and
 * NOTHING else — the exact shape of the decorative timebase button (EXP-17):
 * since the labels became measured (2026-08-18), pressing it changed the
 * printed volts/div AND the counts->volts k while the relay bank stayed put,
 * i.e. a confidently wrong voltage. Relay writes are plain GPIO — no SPI3
 * frame — so no acq park is needed here.
 *
 * NOTE this drives the RELAYS only. The new range's vertical-offset
 * operating point is wherever DAC1 (CH1) / TMR13 (CH2) last left it, so the
 * trace can sit off-centre or clip until a re-center (`fpga scope center`).
 * Gain quantities (Vpp/Vrms) are offset-independent short of clipping. */
bool fpga_apply_vdiv(uint8_t ch, uint8_t idx)
{
    if ((ch != 1u && ch != 2u) || idx >= VDIV_COUNT)
        return false;
    fpga_scope_set_range_diag_ch((uint8_t)(ch - 1u), idx);
    return true;
}

#if FPGA_WARM_HANDOFF_TEST
/* (Pause-handshake flags acq_pause_req/ack live above fpga_acq_publish now —
 * shared by both acquisition tasks since 2026-08-20, audit P0.1.) */

/* PC0 (FPGA data-ready, active LOW) falling-edge counter. A polled level
 * read cannot see a short deassert pulse, which is exactly what made every
 * prior PC0 observation regime-blind; EXINT0 catches edges of any width.
 * No FreeRTOS calls here, so any NVIC priority is safe. */
void EXINT0_IRQHandler(void)
{
    exint_flag_clear(EXINT_LINE_0);
    fpga.pc0_edges++;
    fpga.pc0_last_tick = xTaskGetTickCountFromISR();
    fpga.pc0_last_cyc  = DWT->CYCCNT;
}
#endif

#if FPGA_WARM_HANDOFF_TEST
/* ─── Warm-handoff acquisition (2026-08-12) ──────────────────────────
 * The real per-channel read protocol from the issue-#18 stock capture,
 * bench-proven on this board by Stlkv's port: PC0 data-ready (active LOW),
 * then ONE 1026-byte CS-LOW window per channel — the opcode byte (0x04=CH1,
 * 0x05=CH2) plus ONE dummy byte, then 1024 samples.
 *
 * CORRECTED 2026-08-15 from stock's own dispatch (handlers 0x0803E5A4 for
 * op 0x04 and 0x0803E68C for op 0x05, decoded in
 * analysis_v120/spi3_runtime_dispatch_2026-08-15.md): stock discards exactly
 * TWO bytes — the opcode echo and one dummy — then captures 1024 samples into
 * state[0x5B0 + 0..1023] (CH1) / [1024..2047] (CH2). We had been discarding
 * three and keeping 1023, so every sample array was shifted one byte late and
 * one sample short. The old third "header" byte was in fact sample[0]; the
 * status line showed it as 0x7C/0x79, i.e. mid-scale sample values, never the
 * 0x01 "buffer-valid flag" it had been read as. Strictly read-only
 * on the FPGA: scope-engine opcodes only, never the Gowin config port
 * (0x11/0x41 there desynchronise a configured part — Exp L). Feeds the same
 * buffers/flags the scope UI already consumes, so success shows on the LCD:
 * the synthetic demo trace disappears on the first real frame (scope_ui.c
 * latch), and spi3_ok_count drives redraws (main.c new-data detector).
 *
 * NOTE the 0x05 hazard: as a 2-byte CS frame, 0x05 would be byte-identical
 * to the config prelude's ERASE_SRAM step. The 1026-byte frame shape is what
 * makes it a CH2 read — do not "shorten" this window. */
/*
 * CORRECTED AGAIN 2026-09-22 (EXP-58): the record starts at the THIRD byte
 * after the opcode, not the second. Reading held records twice over (2,060
 * bytes) on unit #1, the byte at wire index 2 + 1024n (n = 1, 2) continued
 * smoothly from the byte BEFORE it (residual 0-3 counts, 12/12, same as an
 * interior control byte) and broke into the byte AFTER it (8-35 counts): each
 * 1024-byte block ends at wire 2 + 1024n. So wire byte 2 is the tail of a
 * previous block -- a stale byte -- and the record is wire 3..1026. With the
 * 2-byte discard, "sample 0" was that stale byte (a stray value in 13/20
 * records) and the true last sample was never read. The 2026-08-15 change to
 * stock's 2-byte discard matched stock's CODE; at our read timing the first
 * byte out is stale. The window is now 1027 bytes: opcode, dummy, stale, then
 * 1024 samples. Longer windows (1043, 2063 bytes) caused no fault in EXP-58.
 */
static uint8_t fpga_warmtest_read_channel(uint8_t opcode, volatile uint8_t *buf)
{
    SPI3_CS_ASSERT();
    uint8_t s0 = spi3_xfer(opcode);        /* MISO during opcode: 0x80 marker
                                              expected in the first window
                                              after data-ready (Stlkv) */
    uint8_t h1 = spi3_xfer(0xFF);          /* the dummy byte stock discards */
    uint8_t h2 = spi3_xfer(0xFF);          /* EXP-58: stale, end of a previous block */
    {
        volatile uint8_t *hdr = (opcode == 0x04) ? fpga.acq_hdr_ch1
                                                 : fpga.acq_hdr_ch2;
        hdr[0] = s0; hdr[1] = h1; hdr[2] = h2;
    }
    if (opcode == 0x04)
        fpga.spi3_first_byte = s0;         /* debug overlay "1:" field */

    for (int i = 0; i < 1024; i++) {
        uint8_t raw = spi3_xfer(0xFF);
        if (i < 4) {
            if (opcode == 0x04) fpga.diag_ch1_raw[i] = raw;
            else                fpga.diag_ch2_raw[i] = raw;
        }
        int16_t cal = (int16_t)raw + (int16_t)FPGA_ADC_OFFSET;
        if (cal < 0)   cal = 0;
        if (cal > 255) cal = 255;
        buf[i] = (uint8_t)cal;
    }
    SPI3_CS_DEASSERT();
    return s0;
}

#if FPGA_HW_EDGE_SELECT
static void fpga_read_fractions(uint8_t opcode, int8_t *out)
{
    SPI3_CS_ASSERT();
    spi3_xfer(opcode);
    spi3_xfer(0xFF);
    spi3_xfer(0xFF);
    for (int i = 0; i < FPGA_ADC_BUF_SIZE; i++)
        out[i] = (int8_t)spi3_xfer(0xFF);
    SPI3_CS_DEASSERT();
}
#endif

#if !FPGA_HW_EDGE_SELECT
/* The user's level and source, as they are in force for everyone else. */
static void fpga_acq_user_level_write(void)
{
    fpga_scope_write_reg(0x06, acq_trig_src);
    fpga_scope_write_reg(0x08, (uint8_t)(acq_trig_q4 >> 4));
}
#endif

static void fpga_warmtest_acq_task(void *pv)
{
    (void)pv;
    uint32_t edges_consumed = 0;   /* pc0_edges value at our last pair read */
    /* EXP-43 (2026-09-14): a READ is what starts a capture (EXP-41), so a
     * triggered mode that waits for an edge before its first read waits
     * forever — NORMAL froze at level 0 on the bench with zero edges and
     * zero reads. capture_in_flight says whether a read has started a
     * capture that has not yet been consumed; when it is false in
     * NORMAL/SINGLE we do a PRIMING read (staging only, never published) to
     * start one. single_done implements SINGLE: one triggered record, then
     * hold until the mode is re-selected. */
    bool capture_in_flight = false;
    bool single_done = false;
    /* SINGLE arm (OK, RUN, or selecting the mode): the FPGA holds a completed
     * record until it is read (EXP-53), so the first read after an arm can
     * return one captured BEFORE it -- on the bench (2026-12-16) OK with the
     * signal already removed went straight to "Done" with the old signal.
     * That read is consumed unpublished; it also starts the fresh capture. */
    bool single_discard = false;
    uint32_t last_handover_tick = 0;   /* EXP-54: tick of the last PC0-strobed read */
    uint32_t last_read_tick = 0;
    uint32_t last_commit_tick = 0;
    uint32_t polls_since_handover = 0;
    trigger_mode_t last_mode = TRIG_AUTO;
    /* Set while a hold below reads nothing (STOP, SINGLE done, a mask
     * failure held); the first read after it drops a handover as stale. */
    bool held = false;
#if FPGA_HW_EDGE_SELECT
    bool asked = false;                /* reg 0x0C written since the last read */
    uint32_t asked_ready = 0;          /* and when that record should be whole */
    bool asked_again = false;          /* asked since the last handover */
    bool free_run = false;             /* the last handover had no trigger */
#else
    /* acq_seek.h. While `seek` the FPGA has AUTO's level, not the user's. */
    bool seek = false;
    uint32_t seek_tick = 0;
    bool free_run = false;             /* the last handovers came from aiming */
    uint8_t aimed_in_row = 0;
    bool seek_failed = false;          /* and nothing crossed it: show the memory until */
    uint32_t seek_retry = 0;
    bool seek_stale = false;           /* aiming was cut short: its record may still come until */
    uint32_t stale_until = 0;
#endif
    for (;;) {
        if (!fpga.initialized || fpga.bus_released) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }

        /* Park point for fpga_acq_pause(): always between CS frames, so a
         * shell-side bus user never interleaves with a half-read window. */
        if (acq_pause_req) {
            acq_pause_ack = true;
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }

        /* Mask pass/fail (docs/specs/scope/mask-pass-fail.md): apply posted
         * requests here, in the one task that mutates the mask; and while a
         * failed record is held (stop-on-fail) read nothing, so the failing
         * record stays in the buffers -- the same hold SINGLE uses. */
        scope_mask_service();
        if (scope_mask_hold_active()) {
            held = true;
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }

        /* EDGE-PACED ready wait — rewritten 2026-08-14 after the June-capture
         * re-read (analysis_v120/trigger_regime_findings_2026-08-14.md).
         *
         * Stock's runtime never reads on a LEVEL: it waits out a fresh
         * data-ready event per 04/05 pair (median 18 ms, zero partial
         * buffers in 348 windows) and sends nothing else — the paced read
         * pair itself completes the capture cycle. The old level-gated loop
         * here re-read whenever PC0 sat low, which works in the free-run
         * regime (quiet input) and collects stale/partial buffers the moment
         * real trigger crossings begin. Pace on EXINT0 falling edges instead:
         * proceed only when a data-ready edge has fired since our last pair.
         *
         * The probe-read fallback below stays, for two reasons: a STOPPED
         * engine emits no edges (the 2026-08-12 hard-gate deadlock lesson),
         * and if free-run turns out not to pulse PC0 per cycle (unmeasured —
         * the pc0_edges counter in `status` now answers this on the bench),
         * this build degrades to ~4 probe pairs/s instead of deadlocking. */
        /* Ready-wait policy branches on the scope trigger mode (Addendum 4).
         *
         *   AUTO   — free-run display. Wait only a short budget for a real
         *            trigger edge (so a triggered, stable capture is used WHEN
         *            available), then read the free-running buffer anyway. The
         *            buffer holds a coherent waveform regardless of triggering,
         *            so this updates smoothly on any input, including a quiet or
         *            below-threshold one that never pulses PC0.
         *   NORMAL — triggered display. Wait a longer budget for an edge; on
         *   /SINGLE  timeout, HOLD the last trace (skip the read) rather than
         *            overwriting it with an untriggered free-run buffer. That is
         *            the correct behaviour: no trigger => trace frozen.
         *
         * DAC1 (PA4) is the vertical OFFSET (Addendum 1), not a trigger
         * comparator reference, so it must NOT be slammed to mid on every
         * free-run poll — that would override the UI vertical-position control.
         * The defensive re-arm is now gated on a genuine dry spell (many
         * consecutive rejected reads), the only case where a dropped reference
         * is plausible; a normal AUTO free-run read is a SUCCESS, not a
         * timeout. */
        const scope_state_t *ss_acq = scope_state_get();
        bool auto_mode = (ss_acq == NULL) || (ss_acq->trigger.mode == TRIG_AUTO);
        trigger_mode_t mode_now = (ss_acq == NULL) ? TRIG_AUTO : ss_acq->trigger.mode;
        if (mode_now != last_mode) {           /* re-selecting SINGLE re-arms it */
            single_done = false;
            single_discard = (mode_now == TRIG_SINGLE);
            last_mode = mode_now;
        }
        if (acq_single_rearm_req) {            /* OK in SINGLE (F32, 2026-12-16) */
            acq_single_rearm_req = false;
            single_done = false;
            single_discard = true;
        }
        acq_single_done_pub = single_done;
#if !FPGA_HW_EDGE_SELECT
        {   /* This task owns SPI3 here. Only AUTO may hold a level of its own. */
            const float fs = scope_timebase_sample_rate(acq_rate_idx);
            const uint32_t t = xTaskGetTickCount();
            if (seek && (!auto_mode || !acq_seek_on || acq_reprime_req || (ss_acq != NULL && !ss_acq->running))) {
                fpga_acq_user_level_write();
                seek = false;
                seek_stale = true;
                stale_until = t + acq_seek_stale_ms(fs);
            }
            if (!auto_mode || acq_reprime_req) {
                free_run = seek_failed = false;
                aimed_in_row = 0;
            }
        }
#endif
        if (acq_reprime_req) {                 /* a register write dropped the capture */
            acq_reprime_req = false;
            capture_in_flight = false;
        }
        if (mode_now == TRIG_SINGLE && single_done) {
            held = true;
            vTaskDelay(pdMS_TO_TICKS(10));     /* hold the one record */
            continue;
        }
        /* STOP holds the published record (closes trigger-modes.md D7). This
         * task never tested `running`: AUTO kept committing free-run reads
         * and NORMAL every handover, so with STOP on the LCD a repaint (a
         * Position or range key) drew a newer record, and the frame
         * generation moved on (`spi3 frame` gen=, the remote protocol's
         * capture.gen; my unit: +20 in 2 s, stopped). Read
         * nothing, like the SINGLE hold above; stock does the same (ms[0x2E]
         * = 0 at 0x0800BE5E, docs/re/parity2_static.md section 3). The same
         * hold as deOliveira-R's 0d57241 (parity C14 review). Autoset sets
         * `running` before it waits for records; `fpga scope center`
         * refuses while stopped. */
        if (ss_acq != NULL && !ss_acq->running) {
            held = true;
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        /* EXP-53/54 (2026-09-20..22) — PC0 is a HANDOVER strobe, not a
         * completion flag: it pulses 6–9 µs after an opcode-0x04 read that
         * finds a completed record (50 cycles at 0x10/0x12, never more). The
         * FPGA runs its own cycle: handover → ~189 ms hold → roll → crossing
         * of (reg-0x08 − 28), either edge → 512 post samples → HELD until the
         * next read. So this loop is a POLL, stock's 29 ms cadence: read; if
         * the read strobed PC0 its data IS the fresh record → commit; else it
         * is the rolling buffer → discard (AUTO: commit it as free-run once
         * the budget expires; NORMAL/SINGLE: hold). Sleep until the earliest
         * possible next handover (last + fill + poll-start margin), then poll
         * every acq_poll_gap_ms. Reads during the FPGA's cycle are harmless
         * (EXP-53: the cycle ran at the same rate with reads inside it).
         * This also fixes NORMAL freezing on slow signals: the single arming
         * read of EXP-47/50 landed before the crossing and nothing read again. */
        uint32_t now = xTaskGetTickCount();
#if FPGA_HW_EDGE_SELECT
        /* Our design finishes a record on request when no trigger comes, so
         * AUTO need not read the buffer while it is written (EXP-101,
         * acq_force.h). One go round the loop per step, 50 ms at most: a
         * pause, a mode change or STOP is seen while a slow fill runs. */
        const bool may_force = auto_mode && !acq_gate_enable;
        if (!auto_mode) free_run = false;
        if (capture_in_flight) {
            const float fs = scope_timebase_sample_rate(acq_rate_idx);
            const int32_t n_after = acq_hw_pos < 0 ? (int32_t)TRIG_POS_N_STOCK : acq_hw_pos;
            uint32_t next = last_read_tick + acq_poll_gap_ms;
            if (asked) {
                next = asked_ready;
            } else {
                const uint32_t earliest = last_handover_tick + fpga_acq_post_edge_get();
                if ((int32_t)(earliest - next) > 0) next = earliest;
                if (may_force) {
                    const uint32_t ask_at = last_handover_tick +
                        acq_force_wait_ms(fs, n_after, free_run, acq_auto_wait_ms);
                    if ((int32_t)(now - ask_at) >= 0) {
                        fpga_scope_write_reg(0x0C, 0x01);
                        asked = true;
                        asked_ready = now + acq_force_record_ms(fs, n_after);
                        /* Asked before and nothing came: back to the poll's pace. */
                        if (asked_again && (int32_t)(next - asked_ready) > 0) asked_ready = next;
                        asked_again = true;
                        continue;
                    }
                    /* Nor poll just before asking: the record asked for is the
                     * next thing to read (16 records a second instead of 32). */
                    if ((int32_t)(ask_at - next) < (int32_t)acq_poll_gap_ms) next = ask_at;
                }
            }
            if ((int32_t)(next - now) > 0) {
                vTaskDelay(pdMS_TO_TICKS(next - now > 50u ? 50u : next - now));
                continue;
            }
        }
        asked = false;                           /* asked again if this read finds nothing */
#else
        /* 50 ms at most per go round the loop, so a pause is seen. Until
         * 2026-12-20 this slept a whole fill at once: 2.1 s at 500 S/s, twice
         * what fpga_acq_pause() waits, and a level, source or timebase key in
         * that time was refused. */
        if (capture_in_flight) {
            uint32_t next = last_read_tick + acq_poll_gap_ms;
            const uint32_t earliest = last_handover_tick + fpga_acq_post_edge_get();
            if ((int32_t)(earliest - next) > 0) next = earliest;
            if ((int32_t)(next - now) > 0) {
                vTaskDelay(pdMS_TO_TICKS(next - now > 50u ? 50u : next - now));
                continue;
            }
        }
#endif
#if FPGA_HW_EDGE_SELECT
        {   /* this task owns SPI3 here; also rewritten after any re-prime */
            uint8_t want = 0;
            /* A re-prime means the level, source or timebase changed. */
            bool refill = !capture_in_flight;
            /* Time view only: FFT and X-Y need evenly spaced samples. */
            const bool peak = acq_mode_now(FPGA_ACQ_PEAK) && scope_view == SCOPE_VIEW_TIME;
            const bool avg = acq_mode_now(FPGA_ACQ_AVERAGE);
            if (acq_edge_filter)
                want = (uint8_t)(((peak ? FPGA_HW_EDGE_HYST_PEAK : avg ? FPGA_HW_EDGE_HYST_AVG : FPGA_HW_EDGE_HYST) << 4) |
                       (fpga_stock_trigger_edge_byte() == (uint8_t)TRIG_RISING ? 1u : 2u));
            if (!capture_in_flight || acq_hw_edge_reg != (int16_t)want) {
                fpga_scope_write_reg(0x09, want);
                /* Away from 512 nothing after this checks the crossing, so
                 * drop a record the old settings may have triggered (below). */
                refill = true;
                acq_hw_edge_reg = (int16_t)want;
            }
            /* The FPGA restarts its fill when bit 0 or 2 changes, so no record
             * read after this mixes the two formats. */
            want = (uint8_t)((avg ? 4u : 0u) | (acq_unrotate ? 2u : 0u) | (peak ? 1u : 0u));
            if (!capture_in_flight || acq_hw_fmt != (int16_t)want) {
                fpga_scope_write_reg(0x0A, want);
                if (acq_hw_fmt >= 0 && ((acq_hw_fmt ^ (int16_t)want) & 5)) {
                    /* Until that fill completes the buffer is part old format.
                     * AUTO's old free-run fallback showed it once (bench,
                     * 2026-12-18: first record after the switch, 202 of 512
                     * pairs old). Count AUTO's wait from the switch. */
                    last_handover_tick = last_commit_tick = xTaskGetTickCount();
                    capture_in_flight = true;
                }
                acq_hw_fmt = (int16_t)want;
            }
            /* Trigger position, last: writing it restarts the fill, so no
             * record mixes two positions. Only a time-ordered record says
             * where its trigger is. */
            const int32_t n = acq_unrotate ? (int32_t)trig_pos_samples_after(scope_trig_x())
                                           : (int32_t)TRIG_POS_N_STOCK;
            if (n != acq_hw_pos || (refill && n != (int32_t)TRIG_POS_N_STOCK)) {
                SPI3_CS_ASSERT();
                spi3_xfer(0x0B);
                spi3_xfer((uint8_t)(n >> 8));
                spi3_xfer((uint8_t)n);
                SPI3_CS_DEASSERT();
                if (acq_hw_pos >= 0) {           /* as for the format switch above */
                    last_handover_tick = last_commit_tick = xTaskGetTickCount();
                    capture_in_flight = true;
                }
                acq_hw_pos = n;
            }
        }
#endif
        if (acq_read_br != 0xFF)
            spi3_set_br(acq_read_br);                       /* EXP-46 (b) */
        uint32_t edges_before = fpga.pc0_edges;
        uint16_t hw_to_before = fpga.spi3_hw_timeouts;
        /* Reads land in staging, not the published buffers (P0.2): a frame
         * the gate below rejects never reaches the display, and an accepted
         * one is committed atomically in fpga_acq_frames_commit(). */
        volatile uint8_t *w1 = acq_write_ch1();
        volatile uint8_t *w2 = acq_write_ch2();
        fpga.arm_read_cyc = DWT->CYCCNT;
        uint8_t s1 = fpga_warmtest_read_channel(0x04, w1);
        if (acq_pair_gap_ms) vTaskDelay(pdMS_TO_TICKS(acq_pair_gap_ms));
#if FPGA_HW_EDGE_SELECT
        /* The fractions, before the 05: that read ends the handover. CH2's
         * samples are not here yet, so its fractions are applied after it. */
        const bool avg_rec = fpga_acq_mode_active() == FPGA_ACQ_AVERAGE;
        if (avg_rec) {
            fpga_read_fractions(0x14, acq_stage_frac[0]);
            fpga_read_fractions(0x15, acq_stage_frac[1]);
        }
#endif
        uint8_t s2 = fpga_warmtest_read_channel(0x05, w2);
#if FPGA_HW_EDGE_SELECT
        for (int i = 0; avg_rec && i < FPGA_ADC_BUF_SIZE; i++) {
            avg_apply(&w1[i], &acq_stage_frac[0][i], (uint8_t)acq_stage_frac[0][i]);
            avg_apply(&w2[i], &acq_stage_frac[1][i], (uint8_t)acq_stage_frac[1][i]);
        }
        acq_stage_avg = avg_rec;
#endif
        last_read_tick = xTaskGetTickCount();
#if FPGA_HW_EDGE_SELECT
        acq_foreign = acq_foreign_step(acq_foreign, fpga.acq_hdr_ch1, fpga.acq_hdr_ch2);
        if (acq_foreign) {                      /* not our design's record: never show it */
            if (fpga_wrong_design()) data_ready = false;
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
#endif
        bool triggered = (fpga.pc0_edges != edges_before);
        if (!triggered) {                       /* the strobe is µs after the read; give the ISR a tick */
            vTaskDelay(pdMS_TO_TICKS(1));
            triggered = (fpga.pc0_edges != edges_before);
        }
        edges_consumed = fpga.pc0_edges;
        /* A complete record was handed over; `triggered` below also means a
         * trigger made it. */
        const bool handover = triggered;
#if FPGA_HW_EDGE_SELECT
        if (handover) {
            asked_again = false;
            free_run = (fpga.acq_hdr_ch1[2] & 0x80u) != 0;
            if (free_run) { triggered = false; fpga.acq_forced++; }
        }
#else
        if (handover) {
            aimed_in_row = seek ? (uint8_t)(aimed_in_row < 255u ? aimed_in_row + 1u : 255u) : 0u;
            free_run = acq_seek_free_run(aimed_in_row);
            if (seek) {                          /* whole, but not the user's trigger */
                seek = false;
                triggered = false;
                fpga.acq_forced++;
                fpga_acq_user_level_write();     /* the FPGA pauses now: it listens next */
            }
        }
        const bool stale = seek_stale && (int32_t)(last_read_tick - stale_until) < 0;
        if (handover || !stale) seek_stale = false;
        if (handover && stale) {                 /* made at a level no longer in force */
            fpga.acq_held_dropped++;
            held = false;
            last_handover_tick = last_read_tick;
            polls_since_handover = 0;
            capture_in_flight = true;
            continue;
        }
#endif
        /* The FPGA does not stop with us. A record it completed during a
         * hold is HELD until a read (EXP-53/54), so the first read after
         * RUN, a SINGLE re-arm or a mask resume hands over a record from
         * inside the hold, however long ago. Unit #1, review of #118
         * (2026-12-15): NORMAL, sine triggering -> STOP -> unplug CH1 ->
         * 30 s -> RUN showed the sine, with one PC0 strobe, then held. Drop
         * that handover: it restarts the FPGA's cycle, and the next one is
         * captured after the hold. A first read that finds no completed
         * record proves nothing was held, and the loop goes on as usual. */
        if (held) {
            held = false;
            if (handover) {
                fpga.acq_held_dropped++;
                last_handover_tick = last_read_tick;
                polls_since_handover = 0;
                capture_in_flight = true;
                continue;
            }
        }
        bool first_read = !capture_in_flight;
        capture_in_flight = true;
        if (handover || first_read) {
            if (handover && !first_read && acq_holdlog_on && acq_holdlog_n < FPGA_HOLDLOG_N) {
                uint32_t dt = last_read_tick - last_handover_tick;
                uint32_t ne = fpga.pc0_edges - edges_before;
                fpga_holdlog_ent_t *e = &acq_holdlog[acq_holdlog_n];
                e->dt_ms = (uint16_t)(dt > 0xFFFFu ? 0xFFFFu : dt);
                e->polls = (uint8_t)(polls_since_handover > 255u ? 255u : polls_since_handover);
                e->edges = (uint8_t)(ne > 255u ? 255u : ne);
                acq_holdlog_n++;
            }
            last_handover_tick = last_read_tick;
            fpga.acq_polls_last = polls_since_handover;
            polls_since_handover = 0;
        } else {
            polls_since_handover++;
            fpga.acq_poll_reads++;
        }
        if (single_discard) {
            single_discard = false;            /* a pre-arm record: not this shot */
            fpga.acq_single_discards++;
            continue;
        }
        if (!triggered) {
            if (auto_mode && acq_gate_enable) {
                acq_gate_skips++;                /* GATE ON: never show the roll */
                continue;
            }
#if FPGA_HW_EDGE_SELECT
            /* Only whole records. One asked for in AUTO can still arrive after
             * a change to NORMAL or SINGLE: not a trigger, so not theirs. */
            if (!handover || !auto_mode) continue;
#else
            const float fs = scope_timebase_sample_rate(acq_rate_idx);
            if (auto_mode && acq_seek_on && !handover && !acq_roll_sorts(fs)) {
                /* 0 = flat, or off: nothing to see a jump in. */
                const uint8_t code1 = (ss_acq == NULL || ss_acq->ch1.enabled) ? acq_seek_code(w1) : 0;
                const uint8_t code2 = (ss_acq == NULL || ss_acq->ch2.enabled) ? acq_seek_code(w2) : 0;
                const bool other = (acq_trig_src ? code2 : code1) == 0;
                const uint8_t src = other ? (uint8_t)!acq_trig_src : acq_trig_src;
                const uint8_t code = src ? code2 : code1;
                if (seek_failed && (int32_t)(last_read_tick - seek_retry) >= 0) seek_failed = false;
                if (seek) {
                    if (last_read_tick - seek_tick < acq_seek_limit_ms(fs)) continue;
                    fpga_acq_user_level_write();
                    seek = false;
                    seek_failed = true;          /* the memory is all there is to show */
                    seek_retry = last_read_tick + ACQ_SEEK_RETRY_MS;
                    seek_stale = true;
                    stale_until = last_read_tick + acq_seek_stale_ms(fs);
                } else if (code != 0 && !seek_failed) {
                    if (last_read_tick - last_handover_tick >= acq_seek_wait_ms(fs, free_run)) {
                        if (src != acq_trig_src) fpga_scope_write_reg(0x06, src);
                        fpga_scope_write_reg(0x08, code);
                        seek = true;
                        seek_tick = last_read_tick;
                    }
                    continue;                    /* keep the last whole record */
                }
            }
            uint32_t since = acq_auto_live ? (last_read_tick - last_handover_tick)
                                           : (last_read_tick - last_commit_tick);
            bool budget_up = (int32_t)since >= (int32_t)fpga_acq_auto_wait_get();
            if (!(auto_mode && (handover || budget_up || first_read))) {
                /* NORMAL/SINGLE (or AUTO inside its budget): the rolling
                 * buffer is not a record. Hold the last trace, poll again. */
                continue;
            }
            /* AUTO fallback: a record made by aiming, or the memory itself (a
             * flat or very slow input, 5 kS/s and below) so it still moves. */
#endif
        }
        /* Edge filter (2026-09-22). A strobed record whose trigger crossing
         * runs the wrong way is handled like a read that found the roll:
         * NORMAL/SINGLE keep holding (SINGLE is not consumed). AUTO shows it,
         * as free-run, once nothing has been committed for a whole budget
         * (trig_edge_show_wrong_edge, 2026-11-27: AUTO froze when every
         * record was the other edge). Classified on the SOURCE channel's
         * record (reg 0x06; CH1 until 2026-12-16). UNKNOWN (seam not recoverable -- typically a
         * fast periodic signal, whose display the soft trigger already
         * aligns to the chosen edge) is committed unfiltered and counted. */
        if (triggered && acq_edge_filter &&
            (fpga_acq_mode_active() != FPGA_ACQ_PLAIN || (acq_hw_pos >= 0 && acq_hw_pos != (int32_t)TRIG_POS_N_STOCK))) {
            /* Chosen in the FPGA. A min/max record has no slope to check, an
             * averaged one may be smaller than the check needs, and
             * a moved trigger may not be in the record at all. */
            fpga.acq_edge_kept++;
        } else if (triggered && acq_edge_filter) {
            const volatile uint8_t *wt = acq_trig_src ? w2 : w1;
            const int cross = (int)acq_trig_code + (int)FPGA_ADC_OFFSET;
            trig_edge_class_t ec = acq_hw_ordered() ? trig_edge_classify_at(wt, 0, cross)
                                                    : trig_edge_classify(wt, cross);
            bool want_rising = (fpga_stock_trigger_edge_byte() == (uint8_t)TRIG_RISING);
            if (ec == TRIG_EDGE_CLASS_UNKNOWN) {
                fpga.acq_edge_unknown++;
            } else if ((ec == TRIG_EDGE_CLASS_RISING) != want_rising) {
                if (!trig_edge_show_wrong_edge(auto_mode,
                                               (int32_t)(last_read_tick - last_commit_tick),
                                               fpga_acq_auto_wait_get())) {
                    fpga.acq_edge_dropped++;
                    continue;
                }
                /* Shown, and committed as free-run like the budget's own
                 * fallback above: it is not a record of the chosen edge, so
                 * no un-rotation (no hardware anchor), the mask does not
                 * judge it as triggered, and the latency stays the last
                 * real handover's. Counted here only, not in dropped. */
                fpga.acq_edge_starved++;
                triggered = false;
            } else {
                fpga.acq_edge_kept++;
            }
        }
        /* Anchor the success flags on frame validity — a fully dead bus
         * reads 0xFF everywhere (pull-up idle / spi3_xfer timeout), which
         * after the -28 offset is a plausible flat 227, and one spurious
         * PC0 glitch would otherwise latch the scope UI's demo-kill flag on
         * garbage (the same unanchored-measurement trap as the /2 reads).
         * Accepted until 2026-11-26: the 0x80 data-ready marker in either
         * window, or a non-constant CH1 buffer (the marker appears only in
         * the FIRST window after data-ready per Stlkv, so a marker-only gate
         * could false-negative; varying data is accepted on its own merits).
         * Now acq_gate.h (EXP-82): the marker, either channel varying, or both
         * opcode-phase status bytes driven (not the pull-up's 0xFF). The last
         * term is what lets a RAILED input through: its samples are a flat
         * 227 exactly like a dead bus, and until 2026-11-26 such a frame was
         * never committed, so a clipped input froze the last trace. It is
         * trusted only when this boot's config either left the port closed
         * or set DONE_FINAL: a failed config drives MISO too (EXP-31), see
         * acq_gate.h. */
        bool live = acq_frame_live(s1, s2, w1, w2, 1024, fpga_opphase_trusted());
        /* The old third gate term tested acq_hdr_ch1[2]==0x01 as a stock
         * "buffer-valid" flag. Refuted 2026-08-15 by stock's own dispatch:
         * stock discards only two bytes, so that byte is sample[0], and on
         * this board it reads mid-scale (0x7C/0x79) and never 0x01. The term
         * was therefore always false here — dropping it changes nothing. */
        /* Third gate term (audit 2026-08-20, P0.3): the marker/varies gate
         * catches an all-0xFF dead bus, but a poll expiry PARTWAY through a
         * read yields a frame that is half real data, half fabricated 0xFF —
         * which "varies" and would pass. If spi3_hw_timeouts moved during the
         * two reads, at least one byte is fabricated: reject. */
        if (live && fpga.spi3_hw_timeouts == hw_to_before) {
            /* Dev plan 2.3: seam-based. Every record handed over is whole, so
             * sort it, also one with no trigger at 512 to line up on: of the
             * other edge (shown in AUTO) or made by aiming. */
            fpga.acq_last_rot = fpga_acq_unrotate_staging(handover);
            acq_stage_ordered = triggered && acq_unrotate && fpga.acq_last_rot >= 0;
#if !FPGA_HW_EDGE_SELECT
            if (!handover && acq_seek_on && acq_roll_sorts(scope_timebase_sample_rate(acq_rate_idx)))
                fpga_acq_sort_roll();
#endif
            acq_stage_peak = fpga_acq_peak_active();
            acq_stage_trig_idx = acq_hw_pos < 0 ? 512 : 1024 - acq_hw_pos;
            fpga_acq_frames_commit();
            /* Judge (or teach from) the record just committed: exactly once,
             * from the published buffers, in the only task that writes them. */
            scope_mask_on_commit(fpga.ch1_buf, fpga.ch2_buf, triggered,
                                 acq_stage_ordered, fpga_acq_frame_generation());
            last_commit_tick = last_read_tick;
            fpga.spi3_ok_count++;
            fpga.spi3_timeout_count = 0;
            data_ready = true;
            if (triggered)
                fpga.acq_last_latency_ms = xTaskGetTickCount() - fpga.pc0_last_tick;
            if (triggered) {
                acq_trig_last_tick = xTaskGetTickCount();
                acq_trig_any = true;
            }
            if (mode_now == TRIG_SINGLE && triggered) {
                single_done = true;            /* one triggered record, then hold */
                acq_single_done_pub = true;
            }
        } else {
            fpga.spi3_total_timeouts++;    /* rejected frame — shows in TO: */
            /* Dry-spell recovery only: after a run of rejected reads (a dead
             * bus / dropped reference, not the normal free-run path), restore
             * DAC1 to mid so a lost vertical reference cannot silently freeze
             * capture. Rare by construction, so it does not fight the UI
             * vertical-position control the way a per-poll re-arm would. */
            if (++fpga.spi3_timeout_count >= 32) {
                scope_zero_arm(0, scope_state_get()->ch1.vdiv_idx < VDIV_COUNT
                                  ? scope_state_get()->ch1.vdiv_idx : (uint8_t)(VDIV_COUNT - 1));
                fpga.spi3_timeout_count = 0;
            }
        }

        /* RE-ARM (stock's shape; off by default, `fpga rearm on` to enable).
         * Stock writes reg 0x01 with the timebase index after each 0x04/0x05
         * pair, which completes the capture cycle and starts the next one.
         * Placed AFTER the accept/reject logic so a rejected frame still
         * re-arms — otherwise one bad read would wedge acquisition, which is
         * the deadlock this task's fallback path exists to avoid. */
        if (acq_rearm_enable) {
            fpga_scope_write_reg(0x01, acq_rate_idx);
            /* Let the re-armed capture COMPLETE before the next read (EXP-40).
             * With 0 this is exactly EXP-29's re-arm-then-read-immediately. */
            if (acq_rearm_wait_ms)
                vTaskDelay(pdMS_TO_TICKS(acq_rearm_wait_ms));
        }

        /* Bound the read rate lightly; the display's own 50 ms frame loop
         * caps rendering, so reading faster than it draws only costs SPI
         * time (~275 µs per CH1+CH2 pair at /2). */
        vTaskDelay(pdMS_TO_TICKS(1));
    }
}
#endif /* FPGA_WARM_HANDOFF_TEST */

/* See fpga.h. Real in EVERY build since 2026-08-20 (audit P0.1). The old
 * non-warmtest body was `return true` — justified by "the queue-driven task
 * only touches SPI3 on explicit triggers, which the shell user controls",
 * which was false: the display loop's fpga_scope_heartbeat() posts a trigger
 * every 7 frames whenever the scope is running, so every shell command that
 * 'parked' was unprotected on the shared bus in default builds. */
bool fpga_acq_pause(void)
{
    if (acq_task_handle == NULL)
        return true;
    acq_pause_req = true;
    acq_pause_ack = false;      /* demand a FRESH ack from the park point */
    /* Worst-case ack latency = one full loop pass. Warm-handoff task: the
     * trigger-mode edge wait (≤FPGA_NORMAL_TRIG_WAIT_MS) + two 1026-byte
     * reads + 10 ms. Queue task: one acquisition (≤ a few ms) or the 100 ms
     * bounded queue wait. 1 s is comfortable margin for both. */
    for (int i = 0; i < 100; i++) {
        if (acq_pause_ack)
            return true;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    acq_pause_req = false;      /* don't leave a half-armed request behind */
    return false;
}

void fpga_acq_resume(void)
{
    acq_pause_req = false;
}

#ifdef FPGA_SWITCH_BENCH
/* Before task creation or under the shell's SC_SPI3 lease. */
bool fpga_design_check(void)
{
    if (!fpga.initialized || fpga.bus_released || !fpga.h2_upload_done)
        return false;
    unsigned id = fpga_design_id();
    uint16_t before = fpga.spi3_hw_timeouts;
    for (unsigned pass = 0; pass < 2; pass++) {
        bool ok = true;
        SPI3_CS_ASSERT();
        for (unsigned i = 0; i < 576; i++) {
            uint8_t value = spi3_xfer(i ? 0xff : 0x0e);
            if (!design_byte(id, i, value)) ok = false;
        }
        SPI3_CS_DEASSERT();
        if (!ok || before != fpga.spi3_hw_timeouts) return false;
    }
    return true;
}

/* SC_SPI3 has obtained a fresh ack between transactions. Recheck the
 * guard after the reply drains, before committing to a reset. */
void fpga_design_reset(unsigned id)
{
    taskENTER_CRITICAL();
    if (!design_valid(id) || id == fpga_design_id() ||
        !acq_pause_req || !acq_pause_ack || !fpga.initialized || fpga.bus_released ||
        current_mode != MODE_OSCILLOSCOPE || ui_modal_active ||
        siggen_get_config()->output_enabled || settings_store_pending() ||
        fpga_holdlog_active() || fw_loader_state() != FW_LOADER_IDLE) {
        taskEXIT_CRITICAL();
        return;
    }
    uint16_t before = fpga.spi3_hw_timeouts;
    fpga_scope_write_reg(0x01, 0x0c);
    if (before != fpga.spi3_hw_timeouts) {
        fpga_scope_write_reg(0x01, acq_rate_idx);
        acq_reprime_req = true;
        taskEXIT_CRITICAL();
        return;
    }
    /* Terminal path only. No task or interrupt can touch SPI3 during
     * the 20 ms slow-engine settling interval. SysTick is now ours. */
    __disable_irq();
    systick_delay_ms(20);
    fpga_design_post(id);
    __DSB();
    NVIC_SystemReset();
}
#endif

/* ═══════════════════════════════════════════════════════════════════
 * SPI3 FPGA config handshake (shared by fpga_init and `fpga reinit`)
 *
 * Sequence is the stock-captured order (issue-#18 Saleae capture):
 *   [PB11 HIGH, 1ms] CS↑00 | CS↓ 05 00 CS↑00 | gap | CS↓ 12 00 CS↑00 | gap
 *   | CS↓ 15 00 CS↑00 | CS↓ 3B <115638-byte bitstream> CS↑00
 *   | CS↓ 3A <close> CS↑00 | CS↓00 CS↑00 | [post_close delay]
 *   | CS↓ 01 08 CS↑ | 02 03 | 06 00 | 07 00 | 08 AD | CS↓ 03 <status×4> CS↑
 * ═══════════════════════════════════════════════════════════════════ */
/* ── Exp J helpers: the anchored opcode-discrimination probe ───────────────
 * Read a Gowin register in the sibling's framing (openFPGALoader
 * read_register32): a bare clock with CS HIGH to frame, then CS LOW, the 4-byte
 * command word <opcode 00 00 00>, then clock the reply out.
 *
 * We clock EIGHT bytes, not four. A Gowin register is 32 bits, so the second
 * four are "extra" — and that is the point: if the FPGA is free-running a fixed
 * 4-byte pattern instead of answering, the read shows it directly as
 * <abcd abcd> rather than leaving us to infer it. Exp I established that every
 * status number this project has recorded was such a pattern; four bytes cannot
 * tell the two cases apart, eight can.
 *
 * CALLER MUST already be at /256 — SSPI reads are garbage at /2 (fpga.c:1564). */
static void spi3_read_reg8(uint8_t opcode, volatile uint8_t *out8)
{
    spi3_xfer(0x00);                      /* bare clock, CS HIGH (frame) */
    SPI3_CS_ASSERT();
    spi3_xfer(opcode);
    spi3_xfer(0x00); spi3_xfer(0x00); spi3_xfer(0x00);
    for (unsigned i = 0; i < 8; i++)
        out8[i] = spi3_xfer(0x00);
    SPI3_CS_DEASSERT();
}

/* Slide a 32-bit window across all 33 bit alignments of the 64-bit reply and
 * look for the known IDCODE 0x0120681B (GW1N-2 family; independently confirmed
 * in the Gowin .fs preamble at file offset 0x4AD19).
 *
 * The bit-offset search is deliberate, not defensive. Every measurement artifact
 * this project has hit — garbage reads at /2, floating MISO, the SWD script's
 * byte rotation — manifests as a PHASE SHIFT of otherwise-correct data. An
 * exact-match test would report "IDCODE absent" when the IDCODE is present but
 * misaligned, which is precisely the mistake that kept 0x8001C810 alive for six
 * weeks. Returns the offset (0..32), or -1 if the IDCODE is genuinely not there. */
static int8_t spi3_find_idcode(const volatile uint8_t *b8)
{
    uint64_t w = 0;
    for (unsigned i = 0; i < 8; i++)
        w = (w << 8) | b8[i];
    for (unsigned s = 0; s <= 32; s++) {
        if ((uint32_t)((w >> (32 - s)) & 0xFFFFFFFFu) == 0x0120681Bu)
            return (int8_t)s;
    }
    return -1;
}

/* Assemble the 8-byte reply and take the 32-bit window at bit offset s. */
static uint32_t spi3_win32(const volatile uint8_t *b8, int8_t s)
{
    uint64_t w = 0;
    for (unsigned i = 0; i < 8; i++)
        w = (w << 8) | b8[i];
    return (uint32_t)((w >> (32 - s)) & 0xFFFFFFFFu);
}

/* One checkpoint of the step-resolved trace: anchor on the IDCODE, then read
 * STATUS through the same alignment. Both at /256; the command clock is restored
 * on the way out so the sequence continues exactly as it would have.
 *
 * If the anchor fails the STATUS value is DISCARDED and 0xFFFFFFFF is stored.
 * Keeping an unvalidated number here would reintroduce the exact failure mode
 * that produced "80 01 C8 10 = READY POR" and survived six weeks on it.
 *
 * MUST be called only at a CS-frame boundary — it opens its own frames. */
static void cfg_trace_capture(const fpga_cfg_seq_opts_t *opt, unsigned idx)
{
    if (!opt->cfg_trace || idx >= FPGA_CFG_TRACE_N)
        return;

    volatile uint8_t idb[8], stb[8];

    spi3_set_br(7);                       /* /256 — the only valid read clock */
    spi3_read_reg8(0x11, idb);
    int8_t off = spi3_find_idcode(idb);
    spi3_read_reg8(0x41, stb);
    spi3_set_br(opt->cmd_br);

    fpga.cfg_trace_anchor[idx] = off;
    fpga.cfg_trace[idx] = (off >= 0) ? spi3_win32(stb, off) : 0xFFFFFFFFu;
}

#if FPGA_PIN_SWEEP_BUILD
/* ═══════════════════════════════════════════════════════════════════
 * RECONFIG_N candidate pin sweep
 *
 * Exp N: no config command moves the STATUS register, while every read command
 * answers correctly — the documented behaviour of a running auto-booted GW1N
 * that will not accept configuration until RECONFIG_N is pulsed or the part is
 * power-cycled. This searches for that pin.
 *
 * CANDIDATE SELECTION — conservative, and the reasoning matters more than the
 * list. Driving a pin something else is already driving is contention, and this
 * is the only bench unit. So the table contains ONLY pins that stock itself
 * configures as outputs before the FPGA handshake (per
 * stock_pre_fpga_gpio_state.md), which proves the MCU owns them.
 *
 * Deliberately excluded, with cause:
 *   PC9              power hold — driving it low kills the device instantly
 *   PC8, PC13        passive button inputs (stock pulls them up)
 *   PB3/PB4/PB5/PB6  SPI3 — the bus under test
 *   PA13/PA14        SWD
 *   PA2/PA3          USART2
 *   PA4              DAC1: CH1 offset
 *   PA5              DAC2: signal generator (GEN jack)
 *   PB8              LCD backlight — safe, but its function is known and
 *                    pulsing it just flickers the screen
 *   PD*, PE7-PE15    EXMC/LCD bus
 *
 * Note the frontend bank (PC12, PE4/5/6, PA15, PA10, PB10) is included even
 * though Exp C refuted it: Exp C ablated stock's static POSTURE, whereas this
 * pulses the pin. Exp E is likewise blind to transitions. Different test.
 * PC2 and PB12 are included to redo Exp G, which "refuted" them while watching
 * a status value we now know was unreadable.
 * ═══════════════════════════════════════════════════════════════════ */
typedef struct {
    gpio_type  *port;
    uint8_t     pin;
    const char *name;
} sweep_cand_t;

/* SWEEP v2 CANDIDATES — chosen by the Exp P static scan, not a priori.
 *
 * Exp P resolved every GPIO level write in stock up to CONFIG_ENABLE and paired
 * them by pin mask. These are the pins stock drives BOTH low and high, i.e. the
 * only ones that are pulse-shaped at all:
 *
 *   PA15 PB10 PB11 PC1 PC2 PC4 PC9 PC11 PD12 PE4 PE5 PE6   (+ PD13, LOW only)
 *
 * PC9 is power hold and is excluded — driving it low kills the device.
 *
 * Versus Exp O this ADDS PC1, PC4, PD12 and DROPS twelve pins (PA6, PA10, PB0,
 * PB7, PB9, PB12, PC5, PC6, PC10, PC12, PE2, PE3) that stock never drives LOW at
 * all, so they were never pulse candidates.
 *
 *   PC1  — entirely new; in no pinout doc, never previously considered
 *   PC4  — hunted 2026-06 (3c53e53, "negative") but under the unreadable-status
 *          regime, so it has never had a valid test
 *   PD12 — strap_pd1213 tested it as a HELD level; a pulse is a different test
 *          (Exp E is blind to transitions by construction)
 *
 * All are pins stock itself drives, so the MCU owns them: no contention. */
static const sweep_cand_t sweep_cands[] = {
    /* Newly surfaced by Exp P — the reason this build exists */
    { GPIOC,  1, "PC1"  },
    { GPIOC,  4, "PC4"  },
    { GPIOD, 12, "PD12" },
    { GPIOD, 13, "PD13" },   /* driven LOW by stock; HIGH not paired, included anyway */
    /* Pulse-shaped and already refuted at +1ms — retested with transient sampling */
    { GPIOC,  2, "PC2"  },
    { GPIOC, 11, "PC11" },
    { GPIOB, 11, "PB11" },
    { GPIOB, 10, "PB10" },
    { GPIOA, 15, "PA15" },
    { GPIOE,  4, "PE4"  },
    { GPIOE,  5, "PE5"  },
    { GPIOE,  6, "PE6"  },
};
#define SWEEP_N ((uint8_t)(sizeof(sweep_cands) / sizeof(sweep_cands[0])))

const char *fpga_sweep_pin_name(uint8_t idx)
{
    return (idx < SWEEP_N) ? sweep_cands[idx].name : "--";
}

/* Anchored STATUS read at /256. Returns 0xFFFFFFFF if the IDCODE anchor fails,
 * so an unvalidated value is never mistaken for a measurement. */
static uint32_t sweep_read_status(void)
{
    volatile uint8_t idb[8], stb[8];

    spi3_set_br(7);
    spi3_read_reg8(0x11, idb);
    int8_t off = spi3_find_idcode(idb);
    spi3_read_reg8(0x41, stb);
    spi3_set_br(0);

    return (off >= 0) ? spi3_win32(stb, off) : 0xFFFFFFFFu;
}

void fpga_reconfig_pin_sweep(void)
{
    if (fpga.sweep_state == 1)
        return;                       /* already running — never re-enter */

    fpga.sweep_state       = 1;
    fpga.sweep_total       = SWEEP_N;
    fpga.sweep_tested      = 0;
    fpga.sweep_hits        = 0;
    fpga.sweep_anchor_fail = 0;
    fpga.sweep_first_hit   = 0xFF;
    fpga.sweep_hit_status  = 0;
    fpga.sweep_hit_phase   = 0;

    int sched_running = (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING);
    if (sched_running && acq_task_handle) vTaskSuspend(acq_task_handle);

    fpga.sweep_baseline = sweep_read_status();

    for (uint8_t i = 0; i < SWEEP_N; i++) {
        gpio_type *port = sweep_cands[i].port;
        uint8_t    pin  = sweep_cands[i].pin;
        uint32_t   mask = (1u << pin);

        wdt_counter_reload();

        /* Save the pin's 4-bit CNF/MODE field and its output latch, so the pin
         * is left exactly as found whether or not it turns out to be a hit. */
        volatile uint32_t *cfg = (pin < 8) ? &port->cfglr : &port->cfghr;
        uint32_t shift    = (uint32_t)(pin & 7u) * 4u;
        uint32_t saved    = *cfg;
        uint32_t saved_od = port->odt & mask;

        /* Drive it: output push-pull, 50MHz. */
        *cfg = (saved & ~(0xFu << shift)) | (0x3u << shift);

        port->clr = mask;                 /* LOW  — the RECONFIG_N assertion */
        fpga_scope_delay_ms(10);          /* spec needs >=25ns; 10ms is generous */
        port->scr = mask;                 /* HIGH — release */
        fpga_scope_delay_ms(1);

        /* PHASE 1 — watch the pulse alone. Exp O's blind spot: it sampled ONCE at
         * a fixed +1ms. If pulsing the real RECONFIG_N makes the part reload its
         * design from NV flash, that is a TRANSIENT — the status moves and then
         * settles, plausibly back to something indistinguishable from baseline by
         * the time a single late snapshot lands. Sample across the window instead
         * and flag ANY deviation at ANY point. */
        uint8_t  phase = 0;
        uint32_t hit   = 0;
        uint8_t  afail = 0;

        for (unsigned k = 0; k < 12 && !phase; k++) {
            uint32_t st = sweep_read_status();
            if (st == 0xFFFFFFFFu)            afail = 1;
            else if (st != fpga.sweep_baseline) { phase = 1; hit = st; }
            fpga_scope_delay_ms(10);
        }

        /* PHASE 2 — did the pulse make CONFIG_ENABLE land? */
        if (!phase) {
            SPI3_CS_ASSERT();
            spi3_xfer(0x15);
            spi3_xfer(0x00);
            SPI3_CS_DEASSERT();

            for (unsigned k = 0; k < 12 && !phase; k++) {
                uint32_t st = sweep_read_status();
                if (st == 0xFFFFFFFFu)            afail = 1;
                else if (st != fpga.sweep_baseline) { phase = 2; hit = st; }
                fpga_scope_delay_ms(10);
            }
        }

        /* Restore before evaluating, so an early exit can never leave a pin driven. */
        *cfg = saved;
        if (saved_od) port->scr = mask; else port->clr = mask;

        if (phase) {
            if (fpga.sweep_first_hit == 0xFF) {
                fpga.sweep_first_hit  = i;
                fpga.sweep_hit_status = hit;
                fpga.sweep_hit_phase  = phase;
            }
            fpga.sweep_hits++;
        } else if (afail) {
            /* Anchor failed at some point and never produced a valid deviation.
             * Not a hit — but not nothing either: a pin that CLOSES the config
             * port would look exactly like this (Exp L). */
            fpga.sweep_anchor_fail++;
        }
        fpga.sweep_tested = i + 1;
    }

    if (sched_running && acq_task_handle) vTaskResume(acq_task_handle);
    fpga.sweep_state = 2;
}
#endif /* FPGA_PIN_SWEEP_BUILD */

#if FPGA_CONFIG_B
/* ═══════════════════════════════════════════════════════════════════
 * Build B (2026-08-13, `make guest-configB`) — true bit-bang transplant
 * of the maksidze/Stlkv 2C23T-V0.4 loader that cold-started the 2C53T FPGA
 * on issue #18 (STATUS 0x00039020 → 0x0003F460, DONE_FINAL set, 4/4 boots).
 *
 * Ported byte-for-byte from Stlkv/OpenScope-2C23T-2C53T-port `2c53t-port`
 * (src/fpga.c fpga53_v04_configure): GPIO-mode PB3/4/5/6 (NOT SPI3 AF),
 * mode-3 MSB-first, and the V0.4 framing —
 *   IDCODE(0x11) → USERCODE(0x13) → STATUS(0x41) → INIT_ADDR(0x12 00)
 *   → CONFIG_ENABLE(0x15 00) → CS-LOW 0x3B + full payload → STATUS → 0x3A.
 * NOTE the V0.4 sequence has NO 0x05 ERASE_SRAM prelude (unlike our
 * hardware-SPI sequence) and NO reset pulse (the 2C53T reset pin maps to
 * the POWER button). This is the last remaining variable after Build A:
 * GPIO-mode/bit-bang clocking vs hardware-SPI AF. If A held and B breaks
 * the wall, GPIO-vs-AF is the answer; if both hold, the difference is off
 * our pins entirely. Reads land in the same fpga.* fields Build A uses, so
 * the LCD overlay verdict is identical: CFG line D1 = DONE_FINAL.
 * ═══════════════════════════════════════════════════════════════════ */
#define BB_SCK   (1u << 3)   /* PB3 */
#define BB_MISO  (1u << 4)   /* PB4 */
#define BB_MOSI  (1u << 5)   /* PB5 */
#define BB_CS    (1u << 6)   /* PB6 */

/* One mode-3 byte: CLK falls, drive MOSI, CLK rises, sample MISO. MSB first.
 * No explicit delay — the GPIO write latency IS the slow/gapped clock that
 * distinguishes this from hardware SPI3 (the whole point of the A/B). */
#ifndef FPGA_BB_HALF_DELAY
#define FPGA_BB_HALF_DELAY 0   /* nops per SCK half-period; 0 = as fast as GPIO writes go */
#endif
/* Logic-analyzer builds (`make guest-coldtrace-la`, issue #18 2026-08-15):
 * maksidze's Saleae tops out at 24 MS/s and the undelayed loop clocks faster
 * than that resolves (his 1508.zip bit-bang captures came back aliased).
 * FPGA_BB_HALF_DELAY=60 gives a ~1-2 MHz SCK — trivially resolvable — at the
 * cost of ~1 s extra config time. Config entry is not timing-sensitive
 * (Exp B2 / the whole bit-bang-vs-AF story), so this should not change the
 * outcome; if it does, that is itself a finding. */
static inline void bb_half_delay(void)
{
#if FPGA_BB_HALF_DELAY > 0
    for (volatile int d = 0; d < FPGA_BB_HALF_DELAY; d++) { __asm__ volatile("nop"); }
#endif
}

static uint8_t bb_xfer(uint8_t value)
{
    uint8_t result = 0;
    for (uint8_t i = 0; i < 8u; ++i) {
        GPIOB->clr = BB_SCK;
        if (value & 0x80u) GPIOB->scr = BB_MOSI;
        else               GPIOB->clr = BB_MOSI;
        bb_half_delay();
        GPIOB->scr = BB_SCK;
        bb_half_delay();
        result = (uint8_t)(result << 1);
        value  = (uint8_t)(value << 1);
        if (GPIOB->idt & BB_MISO) result |= 1u;
    }
    return result;
}

/* Register read: dummy byte (CS high), CS low, opcode + 3 pad, read n, CS
 * high. Stores the bytes in wire order (out[0] = first byte). */
static void bb_read_reg(uint8_t opcode, uint8_t *out, uint8_t n)
{
    (void)bb_xfer(0);
    GPIOB->clr = BB_CS;
    (void)bb_xfer(opcode);
    (void)bb_xfer(0);
    (void)bb_xfer(0);
    (void)bb_xfer(0);
    for (uint8_t i = 0; i < n; ++i) out[i] = bb_xfer(0);
    GPIOB->scr = BB_CS;
}

/* 32-bit register read, MSB first (out4[0] = first byte). */
static void bb_read_reg32(uint8_t opcode, uint8_t *out4)
{
    bb_read_reg(opcode, out4, 4u);
}

/* 2-byte command: dummy byte (CS high), CS low, 2 bytes, CS high. */
static void bb_cmd16(uint8_t hi, uint8_t lo)
{
    (void)bb_xfer(0);
    GPIOB->clr = BB_CS;
    (void)bb_xfer(hi);
    (void)bb_xfer(lo);
    GPIOB->scr = BB_CS;
}

uint8_t fpga_bitbang_config_sequence(void)
{
    fpga_reader_t reader;
    if (!fpga_reader_open(&reader)) {
        fpga.h2_bytes_sent = 0;
        fpga.h2_upload_done = 0;
        return 0;
    }
    gpio_init_type gpio_cfg;
    gpio_default_para_init(&gpio_cfg);

    fpga.probe_id_bit       = -1;
    fpga.probe_id_bit_close = -1;
    fpga.probe_close_read   = false;
    fpga.diag_spi_ctrl1     = 0xBBBBu;   /* S1 marker: this was the bit-bang build */

    int sched_running = (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING);
    if (sched_running && acq_task_handle) vTaskSuspend(acq_task_handle);

    /* Switch PB3(SCK)/PB5(MOSI)/PB6(CS) to GPIO push-pull outputs, PB4(MISO)
     * to floating input — exactly Stlkv's setup. Pre-load idle levels first
     * (CLK HIGH, CS HIGH, MOSI LOW = mode-3 idle) to avoid a config glitch. */
    GPIOB->scr = BB_SCK | BB_CS;
    GPIOB->clr = BB_MOSI;
    gpio_cfg.gpio_pins = BB_SCK | BB_MOSI | BB_CS;
    gpio_cfg.gpio_mode = GPIO_MODE_OUTPUT;
    gpio_cfg.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
    gpio_cfg.gpio_drive_strength = GPIO_DRIVE_STRENGTH_STRONGER;
    gpio_init(GPIOB, &gpio_cfg);
    gpio_cfg.gpio_pins = BB_MISO;
    gpio_cfg.gpio_mode = GPIO_MODE_INPUT;
    gpio_cfg.gpio_pull = GPIO_PULL_NONE;   /* floating, as Stlkv's transplant */
    gpio_init(GPIOB, &gpio_cfg);

#if FPGA_CONFIG_B_FAITHFUL
    /* Stock's captured prelude, byte-exact (windows 0-3): empty CS pulse,
     * 100 ms, 05 00 ERASE_SRAM, 100 ms, 12 00, 100 ms, 15 00, then straight
     * into the 3B frame. No reads of any kind. */
    GPIOB->clr = BB_CS;
    GPIOB->scr = BB_CS;
    fpga_scope_delay_ms(100);
    bb_cmd16(0x05, 0x00);   /* ERASE_SRAM (stock sends it; V0.4 omitted it) */
    fpga_scope_delay_ms(100);
    bb_cmd16(0x12, 0x00);   /* INIT_ADDR */
    fpga_scope_delay_ms(100);
    bb_cmd16(0x15, 0x00);   /* CONFIG_ENABLE */
#else
    /* Prelude reads (populate the anchor + overlay). */
    bb_read_reg32(0x11, (uint8_t *)fpga.probe_idcode);
    bb_read_reg32(0x13, (uint8_t *)fpga.probe_user);
    bb_read_reg32(0x41, (uint8_t *)fpga.probe_status);
    /* Cleanly-framed 4-byte read: IDCODE is aligned at bit 0 when it matches. */
    if (fpga.probe_idcode[0] == 0x01 && fpga.probe_idcode[1] == 0x20 &&
        fpga.probe_idcode[2] == 0x68 && fpga.probe_idcode[3] == 0x1B)
        fpga.probe_id_bit = 0;

    bb_cmd16(0x12, 0x00);   /* INIT_ADDR */
    bb_cmd16(0x15, 0x00);   /* CONFIG_ENABLE */
#endif

    /* 0x3B + full payload in one CS-LOW frame. */
    (void)bb_xfer(0);
    GPIOB->clr = BB_CS;
    (void)bb_xfer(0x3B);
    while (reader.remaining) {
        unsigned length;
        const uint8_t *page = fpga_reader_next(&reader, &length);
        for (unsigned i = 0; i < length; ++i)
            (void)bb_xfer(page[i]);
    }
    GPIOB->scr = BB_CS;
    fpga.h2_bytes_sent  = fpga_payload.size;
    fpga.h2_upload_done = 1;

#if FPGA_CONFIG_B_FAITHFUL
    /* Stock closes IMMEDIATELY after the payload — no 0x41/0x13/0x11 reads
     * (delta 1, the leading suspect for the engine-state divergence). Then the
     * lone 00-byte frame (window 6, 7 us after the close). */
    bb_cmd16(0x3A, 0x00);   /* CONFIG_DISABLE */
    GPIOB->clr = BB_CS;
    (void)bb_xfer(0x00);    /* stock window 6: single 00 byte in its own frame */
    GPIOB->scr = BB_CS;
    fpga_scope_delay_ms(100);
#else
    /* Post-upload STATUS — this drives CFG + the D (DONE_FINAL) overlay flag. */
    bb_read_reg32(0x41, (uint8_t *)fpga.cfg_status_reg);
    /* Post-config IDCODE anchor (Exp L: a configured part stops answering, so
     * an all-zero / mismatched read here is the SUCCESS signature). */
    /* Eight bytes and every alignment, as the hardware path does (review of
     * #109): a failed config answering a bit out of phase must not read as
     * a closed port. */
    bb_read_reg(0x11, (uint8_t *)fpga.probe_idcode_close, 8u);
    fpga.probe_id_bit_close = spi3_find_idcode(fpga.probe_idcode_close);
    fpga.probe_close_read = true;   /* acq_opphase_trusted(): the read ran */

    bb_cmd16(0x3A, 0x00);   /* CONFIG_DISABLE */
    fpga_scope_delay_ms(100);
#endif

    /* Restore PB3/4/5 to SPI3 AF so the acquisition task can read 0x04/0x05
     * over hardware SPI3 if config took. PB6 stays GPIO (software CS). */
    gpio_cfg.gpio_pins = BB_SCK | BB_MOSI;
    gpio_cfg.gpio_mode = GPIO_MODE_MUX;
    gpio_cfg.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
    gpio_cfg.gpio_drive_strength = GPIO_DRIVE_STRENGTH_STRONGER;
    gpio_init(GPIOB, &gpio_cfg);
    /* MISO: input PULL-UP, stock's idle level (Exp E), the same as
     * fpga_init() sets before this sequence. Until 2026-11-27 this left it
     * floating (CRL nibble 4, read back on my unit), so an undriven MISO had no
     * defined level for the rest of the boot and the acquisition gate's
     * "a dead bus reads 0xFF" (dsp/acq_gate.h) did not hold. */
    gpio_cfg.gpio_pins = BB_MISO;
    gpio_cfg.gpio_mode = GPIO_MODE_INPUT;
    gpio_cfg.gpio_pull = GPIO_PULL_UP;
    gpio_init(GPIOB, &gpio_cfg);
    gpio_cfg.gpio_pull = GPIO_PULL_NONE;   /* restore shared struct default */
    SPI3_CS_DEASSERT();

#if FPGA_CONFIG_B_ARM
    /* Engine-arm attempt (bench plan item 4) — Build B breaks the config wall
     * (DONE_FINAL set) but the capture engine starts UNARMED (one buffer then
     * halt). Replicate stock's post-config shape: ~600 ms gap, then the five
     * runtime control writes, then a 0x03 status read. Per the #18 netlist
     * answer the arm bit is committed by one of these addresses (candidate
     * 0x08→0xAD); watch SS byte 1 for 01 = armed, and the demo trace for
     * disappearance. Runs over hardware SPI3 (AF restored just above): a
     * configured part's SSPI pins are now the user design's runtime control SPI.
     * SSPI reads are valid only at a slow clock, so read 0x03 at /256. */
#if FPGA_CONFIG_B_FAITHFUL
    /* Stock timeline: 0x3A close at t=4.448, arm burst at t=5.055 (~607 ms;
     * 100 ms already spent above), writes back-to-back at the runtime clock
     * (/2), 0x03 status read likewise at /2 — no /256, no inter-write gaps. */
    fpga_scope_delay_ms(500);
    spi3_set_br(0);                      /* /2 — stock's runtime clock */
#else
    fpga_scope_delay_ms(600);
    spi3_set_br(7);                      /* /256 */
#endif
    {
        static const uint8_t arm_cfg[][2] = {
            { 0x01, 0x08 }, { 0x02, 0x03 }, { 0x06, 0x00 },
            { 0x07, 0x00 }, { 0x08, 0xAD },
        };
        for (unsigned i = 0; i < 5; i++) {
            SPI3_CS_ASSERT();
            spi3_xfer(arm_cfg[i][0]);
            spi3_xfer(arm_cfg[i][1]);
            SPI3_CS_DEASSERT();
#if !FPGA_CONFIG_B_FAITHFUL
            fpga_scope_delay_ms(2);
#endif
        }
        SPI3_CS_ASSERT();
        spi3_xfer(0x03);
        for (unsigned i = 0; i < 4; i++)
            fpga.scope_status[i] = spi3_xfer(0xFF);
        SPI3_CS_DEASSERT();
    }
    fpga_reconcile_timebase_after_arm();
    spi3_set_br(0);                      /* restore /2 for normal acquisition */
#endif

    if (sched_running && acq_task_handle) vTaskResume(acq_task_handle);
    return fpga.cfg_status_reg[3];
}
#endif /* FPGA_CONFIG_B */

/*
 * Reconcile the display's timebase with the register the arm block just wrote.
 * Before 2026-08-19 nothing did this, so a stock boot came up with the display
 * on 0x0A and the hardware on 0x08 and no way to notice.
 *
 * MUST be called from EVERY arm path. There are two — the hardware-SPI one in
 * fpga_spi3_config_sequence() and the bit-bang one under FPGA_CONFIG_B_ARM —
 * and the first attempt patched only the first, which is dead code in the
 * shipping guest-coldtrace build. The device reported the mismatch unchanged;
 * that is the whole reason `fpga scope freq` prints both codes.
 *
 * The arm sequences themselves are NOT touched: they are the bench-proven
 * 2026-08-13 cold-boot bring-up and stay byte-identical. This runs after, and
 * only in one of two directions:
 *
 *   - persisted code has a MEASURED rate -> push it to the hardware, so a
 *     user's timebase choice survives a power cycle;
 *   - persisted code has no rate         -> pull the display down to the 0x08
 *     the arm block wrote. Neither code can be labelled, so moving the
 *     hardware would be change for its own sake on the one path that took
 *     months to get working.
 *
 * Caller must hold the SPI3 bus with a clock the FPGA accepts for writes.
 *
 * ALSO called from main() immediately after settings_store_init(). That is not
 * belt-and-braces, it is required: settings_store_init() runs AFTER fpga_init()
 * — deliberately, so the bench-validated config sequence keeps the electrical
 * environment it was validated in — and it overwrites timebase_idx with the
 * persisted value. So the in-fpga_init call can never win, and on the first
 * flash it did not: the reconcile ran, reported "pulled", and the display still
 * read 0x0A. The call after the restore is the authoritative one; the one in
 * the arm path keeps acq_rate_idx honest about what the arm block wrote in
 * case no settings record exists.
 *
 * Safe to call pre-scheduler: it takes no lock, and every caller runs before
 * fpga_create_tasks(), so no acquisition task can be mid-frame on SPI3.
 */
/* 0 = never ran, 1 = pushed the display's code to the FPGA, 2 = pulled the
 * display down to the arm block's 0x08. Reported by `fpga scope timebase`.
 *
 * This exists because the first version of this fix was placed in ONE of the
 * two arm paths and the other is what the shipping build uses. It compiled,
 * it was correct, and it never executed. "Did this code path run" was only
 * answerable by inference from a symptom; now it is a readable fact. */
static volatile uint8_t fpga_tb_reconcile_action;

uint8_t fpga_timebase_reconcile_action(void)
{
    return fpga_tb_reconcile_action;
}

void fpga_reconcile_timebase_after_arm(void)
{
    scope_state_t *ss = scope_state_get();

    if (scope_timebase_sample_rate(ss->timebase_idx) > 0.0f) {
        SPI3_CS_ASSERT();
        spi3_xfer(0x01);
        spi3_xfer(ss->timebase_idx);
        SPI3_CS_DEASSERT();
        acq_rate_idx = ss->timebase_idx;
        fpga_tb_reconcile_action = 1u;
    } else {
        ss->timebase_idx = 0x08;
        acq_rate_idx     = 0x08;
        fpga_tb_reconcile_action = 2u;
    }
}

/* Trigger sibling of the reconcile above (EXP-41): the arm burst leaves reg
 * 0x08 at stock's captured 0xAD, above every bench signal this project has
 * applied; hand it to the (possibly restored) UI level. Runs before the acq
 * task exists, so a bare write is correct here, as for the timebase. */
static volatile uint8_t fpga_trig_reconcile_code;
uint8_t fpga_trigger_reconcile_code(void) { return fpga_trig_reconcile_code; }

void fpga_reconcile_trigger_after_arm(void)
{
    scope_state_t *ss = scope_state_get();
    /* And the source, which the arm burst leaves at 0x00 (CH1). */
    const uint8_t src = (ss->trigger.source == TRIG_SRC_CH2) ? 1u : 0u;
    trig_level_write(trig_level_q4_at(ss->trigger.level, ss->trigger.fine,
                                      ((int32_t)TRIG_LEVEL_ZERO_CODE + scope_zero_pos(src)) * 16));
    fpga_trig_reconcile_code = acq_trig_code;
    SPI3_CS_ASSERT();
    spi3_xfer(0x06);
    spi3_xfer(src);
    SPI3_CS_DEASSERT();
    acq_trig_src = src;
}

/* Vertical sibling of the reconcile above: fpga_init() applies the frontend
 * relays from scope_state BEFORE settings_store_init() restores it, so a
 * persisted volts/div would relabel the axis and change the counts->volts k
 * at boot while the relays stayed at the defaults. Re-applying from the
 * restored state closes the gap (EXP-19, 2026-08-20). */
void fpga_reconcile_frontend_after_arm(void)
{
    scope_state_t *ss = scope_state_get();
    fpga_set_scope_frontend_ranges(ss);
    /* Coupling too (2026-10-03): init drives PD12/PD13 HIGH (DC) regardless,
     * so a restored AC would otherwise label a DC relay. A restored GND has
     * no hardware path (see fpga_apply_coupling) and falls back to DC, so the
     * label never claims a state the relay is not in. */
    for (uint8_t ch = 0; ch < 2; ch++) {
        channel_state_t *c = ch ? &ss->ch2 : &ss->ch1;
        if (c->coupling == COUPLING_GND) c->coupling = COUPLING_DC;
        (void)fpga_apply_coupling(ch, c->coupling);
    }
}

/* AC/DC coupling relays: PD12 = CH1, PD13 = CH2, HIGH = DC (desk sweep
 * 2026-08-15 from stock; CH1 bench-confirmed the same week -- PD12 LOW is the
 * ~9 Hz high-pass we spent a morning characterising, PD12 HIGH passed a DC
 * step). The one writer of those pins after init.
 *
 * Until 2026-10-03 nothing drove them after init: CH1/CH2 cycled a DC/AC/GND
 * LABEL, the popup and info bar said "AC", and the relay stayed DC -- an
 * inert control that looked correct (the timebase button's shape, EXP-17).
 *
 * Returns true only when the pin is a GPIO push-pull output AND reads back at
 * the level asked for. In builds that leave PD12/PD13 to EXMC (alternate
 * function, ODR ignored) that is false, and so is GND: no ground path for the
 * input is known on this board, so it is refused rather than labelled. */
bool fpga_apply_coupling(uint8_t ch, uint8_t coupling)
{
    const coupling_t c = (coupling_t)coupling;
    if (ch > 1u || (c != COUPLING_DC && c != COUPLING_AC)) return false;
    const uint32_t pin = ch ? 13u : 12u;
    const uint32_t mode = (GPIOD->cfghr >> ((pin - 8u) * 4u)) & 0xFu;
    if (mode != 0x1u && mode != 0x2u && mode != 0x3u)
        return false;                       /* not a push-pull GPIO output */
    if (c == COUPLING_DC) GPIOD->scr = (1u << pin);
    else                  GPIOD->clr = (1u << pin);
    const bool high = (GPIOD->odt >> pin) & 1u;
    return high == (c == COUPLING_DC);
}

uint8_t fpga_spi3_config_sequence(const fpga_cfg_seq_opts_t *opt)
{
    fpga_reader_t reader;
    if (!fpga_reader_open(&reader)) {
        fpga.h2_bytes_sent = 0;
        fpga.h2_upload_done = 0;
        return 0;
    }
    gpio_init_type gpio_cfg;
    gpio_default_para_init(&gpio_cfg);

    /* -1 = "IDCODE not found". Must be set explicitly: fpga is zero-initialised,
     * and 0 is a VALID bit offset (perfectly aligned), so leaving these at 0
     * would report a successful match on a probe that never ran. */
    fpga.probe_id_bit       = -1;
    fpga.probe_id_bit_post  = -1;
    fpga.probe_id_bit_close = -1;
    fpga.probe_close_read   = false;
    for (unsigned i = 0; i < FPGA_CFG_TRACE_N; i++) {
        fpga.cfg_trace[i]        = 0xFFFFFFFFu;  /* "not measured", same as anchor-fail */
        fpga.cfg_trace_anchor[i] = -1;
    }

    /* Keep the acquisition task off the SPI3 bus during the handshake.
     * No-op pre-RTOS; essential when replayed live via `fpga reinit`. */
    int sched_running = (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING);
    if (sched_running && acq_task_handle) vTaskSuspend(acq_task_handle);

    (void)FPGA_SPI->dt;                  /* Discard any stale RX data */
    fpga.diag_spi_sts = FPGA_SPI->sts;   /* STS before handshake */

    /* Optional FPGA reset pulse (rosenrot00's working 2C23T loader does this;
     * our 2C53T sequence lacks it). Configure the chosen pin as push-pull
     * output, drive LOW for reset_low_ms, then HIGH 1ms before the handshake. */
    if (opt->reset_port >= 1 && opt->reset_port <= 5) {
        gpio_type *rport = (gpio_type *)((const gpio_type *[]){
            GPIOA, GPIOB, GPIOC, GPIOD, GPIOE }[opt->reset_port - 1]);
        uint32_t rmask = (1u << opt->reset_pin);
        gpio_cfg.gpio_pins = rmask;
        gpio_cfg.gpio_mode = GPIO_MODE_OUTPUT;
        gpio_cfg.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
        gpio_cfg.gpio_drive_strength = GPIO_DRIVE_STRENGTH_STRONGER;
        gpio_init(rport, &gpio_cfg);
        rport->clr = rmask;                 /* RESET LOW */
        fpga_scope_delay_ms(opt->reset_low_ms ? opt->reset_low_ms : 10);
        rport->scr = rmask;                 /* RESET HIGH */
        fpga_scope_delay_ms(1);
    }

    /* Strap-hold (2026-06-13 GPIO-audit lead): drive Port-D pins that stock
     * asserts on scope-mode entry but our firmware never touches, HELD through
     * the entire handshake (prelude→0x3B→0x3A→status). NOT a pulse — a held
     * level, matching stock. PD2 is the prime config-entry-lever candidate.
     * See unmapped_mcu_fpga_pin_candidates.md §4a. */
    if (opt->strap_pd2) {
        gpio_cfg.gpio_pins = (1u << 2);                    /* PD2 */
        gpio_cfg.gpio_mode = GPIO_MODE_OUTPUT;
        gpio_cfg.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
        gpio_cfg.gpio_drive_strength = GPIO_DRIVE_STRENGTH_STRONGER;
        gpio_init(GPIOD, &gpio_cfg);
        if (opt->strap_pd2 == 1) GPIOD->scr = (1u << 2);   /* hold HIGH (stock) */
        else                     GPIOD->clr = (1u << 2);   /* hold LOW */
    }
    if (opt->strap_pd1213) {
        gpio_cfg.gpio_pins = (1u << 12) | (1u << 13);      /* PD12, PD13 */
        gpio_cfg.gpio_mode = GPIO_MODE_OUTPUT;
        gpio_cfg.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
        gpio_cfg.gpio_drive_strength = GPIO_DRIVE_STRENGTH_STRONGER;
        gpio_init(GPIOD, &gpio_cfg);
        if (opt->strap_pd1213 == 1) GPIOD->scr = (3u << 12);  /* hold HIGH */
        else                        GPIOD->clr = (3u << 12);  /* hold LOW */
    }

    if (opt->arm_pb11) {
        /* PB11 HIGH ~1ms before the CS pulse — stock raises it 1.0ms before
         * the bare CS pulse and holds it HIGH through the upload (capture). */
        gpio_cfg.gpio_pins = GPIO_PINS_11;
        gpio_cfg.gpio_mode = GPIO_MODE_OUTPUT;
        gpio_cfg.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
        gpio_cfg.gpio_drive_strength = GPIO_DRIVE_STRENGTH_STRONGER;
        gpio_init(GPIOB, &gpio_cfg);
        GPIOB->scr = PB11_MASK;
        fpga_scope_delay_ms(1);
    }

    /* WIRE-EXACT to the issue-#18 stock capture. The capture clocks NOTHING
     * while CS is high; every byte sits inside a CS-LOW frame. Our previous
     * version clocked flush 0x00 bytes with CS HIGH between frames — 8 stray
     * SCK edges per gap that, if the GW1N SSPI shift register isn't strictly
     * CS-gated, desync the command parser so CONFIG_ENABLE (0x15) never lands.
     * Removed entirely below. See SPI3_STOCK_BOOT_CAPTURE_ANALYSIS.md. */

    /* Command-phase clock. The SSPI read path is clock-limited (IDCODE reads
     * garbage at /2, clean at /256), so the prelude/close/status all run at
     * opt->cmd_br here; only the bulk 0x3B payload switches to opt->upload_br
     * and then returns to cmd_br for the close/status reads. Restored to /2 at
     * function exit.
     *
     * single_br (EXP-34): skip this entirely. spi3_set_br() toggles SPE off/on,
     * and this call fires BEFORE the 05/12/15 prelude — the one pre-0x15 SPE
     * glitch stock never produces (stock sets BR once at SPI3 init and leaves
     * it). Leaving it out runs the whole transaction at the caller's divider
     * (fpga_init leaves /2 = stock's rate) with SPE untouched through 0x15. */
    if (!opt->single_br) spi3_set_br(opt->cmd_br);

    /* Re-capture SPI3 CTRL1 HERE, at the config-frame clock (S1 overlay field).
     * fpga_init captured it at Step-4 init time (always the /2 default), so a
     * cmd_br=7 build still read S1:0347 — misleading (the overlay legend claims
     * S1 shows the config clock). Now S1 reflects the ACTUAL prelude/upload BR:
     * 0347 = /2, 037F = /256. Bench 2026-08-13: Build A read S1:0347 pre-fix
     * because of this capture-point bug, NOT because /256 failed to apply. */
    fpga.diag_spi_ctrl1 = FPGA_SPI->ctrl1;

    /* [0-] Exp J (probe_idcode): ANCHORED opcode-discrimination probe, run on a
     * pristine bus BEFORE the prelude — the FPGA is running its NV design and we
     * have not yet touched it.
     *
     * This is the first test in the investigation with a known correct answer.
     * Read four opcodes at /256: 0x11 READ_IDCODE (answer: 0x0120681B),
     * 0x13 USERCODE, 0x41 STATUS, and 0x00 no-op as the control.
     *
     *   IDCODE found, and 0x11 != 0x00  => the FPGA DOES decode SSPI opcodes.
     *                                      The 2026-06-13 "not in config-receive
     *                                      mode" conclusion — the one that sent
     *                                      this project toward JTAG — collapses.
     *   all four identical, repeating   => the FPGA free-runs a fixed pattern and
     *                                      ignores MOSI. June's conclusion finally
     *                                      rests on a valid measurement, and the
     *                                      FT232H JTAG route is the answer.
     *
     * Note this ADDS CS frames ahead of the config attempt, so it is off by
     * default; a stock-faithful run must leave probe_idcode = 0. */
    if (opt->probe_idcode) {
        spi3_set_br(7);                      /* /256 — the only valid read clock */
        spi3_read_reg8(0x11, fpga.probe_idcode);
        spi3_read_reg8(0x00, fpga.probe_noop);
        spi3_read_reg8(0x41, fpga.probe_status);
        spi3_read_reg8(0x13, fpga.probe_user);

        fpga.probe_id_bit = spi3_find_idcode(fpga.probe_idcode);

        uint8_t same = 1;
        for (unsigned i = 0; i < 8; i++)
            if (fpga.probe_idcode[i] != fpga.probe_noop[i]) { same = 0; break; }
        fpga.probe_all_same = same;

        uint8_t rep = 1;
        for (unsigned i = 0; i < 4; i++)
            if (fpga.probe_idcode[i] != fpga.probe_idcode[i + 4]) { rep = 0; break; }
        fpga.probe_repeats = rep;

        spi3_set_br(opt->cmd_br);
    }

    /* [0a] DIAGNOSTIC (reload_3c): Gowin SSPI RELOAD (0x3C) — software reconfig
     * trigger, sent at /256 in its own CS frame before the prelude, with a settle
     * delay. Tests whether it knocks the running NV design back toward config
     * (clears GWVLD/FLASH_LOCK so CONFIG_ENABLE can engage SYSTEM_EDIT_MODE). */
    if (opt->reload_3c) {
        spi3_set_br(7);                  /* /256 */
        SPI3_CS_ASSERT();
        spi3_xfer(0x3C);
        spi3_xfer(0x00);
        SPI3_CS_DEASSERT();
        spi3_set_br(opt->cmd_br);
        fpga_scope_delay_ms(50);
    }

    /* [0] bare CS pulse — CS low→high with ZERO clocks (stock t=3.6082).
     * A CS assertion is the SSPI frame-sync that resets the command FSM. */
    SPI3_CS_DEASSERT();
    (void)FPGA_SPI->dt;                  /* drain stale RX without clocking */
    SPI3_CS_ASSERT();
    for (volatile int d = 0; d < 50; d++) { __asm__ volatile("nop"); }
    SPI3_CS_DEASSERT();
    fpga_scope_delay_ms(opt->prelude_gap_ms);   /* stock waits ~100ms → 0x05 */

    cfg_trace_capture(opt, 0);   /* T0: pristine, before any config command */

    /* [1-3] CONFIG_ENABLE prelude — 05 00 / 12 00 / 15 00.
     * Framing per opt->prelude_frame_mode (sweep knob; 0 = stock-faithful):
     *   0 split    : CS↓05 00↑ | CS↓12 00↑ | CS↓15 00↑   (then 3B in its own frame)
     *   1 combined : CS↓05 00 12 00 15 00↑                (then 3B in its own frame)
     *   2 merge    : CS↓05 00↑ | CS↓12 00↑ | CS↓15 00 3B <table>↑  (15 shares upload frame)
     * init_hs[] capture indices are identical across all three. */
    if (opt->prelude_frame_mode == 1) {
#if FPGA_HW_CS_DUMMY
        (void)spi3_xfer(0x00);          /* [H2] CS-HIGH dummy, mirrors bb_cmd16 */
#endif
        SPI3_CS_ASSERT();
        if (!opt->omit_05) {
            fpga.init_hs[1] = spi3_xfer(0x05);
            fpga.init_hs[2] = spi3_xfer(0x00);
        }
        fpga.init_hs[4] = spi3_xfer(0x12);
        fpga.init_hs[5] = spi3_xfer(0x00);
        fpga.init_hs[7] = spi3_xfer(0x15);
        fpga.init_hs[8] = spi3_xfer(0x00);
        SPI3_CS_DEASSERT();
    } else {
        /* [1] 05 00 — skipped entirely when omit_05 is set. init_hs[1]/[2] stay
         * at their zero-init value, which is how the bench tells the frame was
         * not sent (a real 0x05 frame records the MISO bytes here). */
        if (!opt->omit_05) {
#if FPGA_HW_CS_DUMMY
            (void)spi3_xfer(0x00);      /* [H2] CS-HIGH dummy, mirrors bb_cmd16 */
#endif
            SPI3_CS_ASSERT();
#if FPGA_HW_PRELUDE_GAPLESS
            spi3_xfer2_gapless(0x05, 0x00, &fpga.init_hs[1], &fpga.init_hs[2]);
#else
            fpga.init_hs[1] = spi3_xfer(0x05);
            fpga.init_hs[2] = spi3_xfer(0x00);
#endif
            SPI3_CS_DEASSERT();
        }
        cfg_trace_capture(opt, 1);   /* T1: after ERASE_SRAM (or in place of it) */
        fpga_scope_delay_ms(opt->prelude_gap_ms);

        /* [1b] Build A (2026-08-13): the maksidze/Stlkv V0.4 "richer prelude"
         * reads, positioned HERE — between ERASE_SRAM and INIT_ADDR, immediately
         * before CONFIG_ENABLE, matching the order Stlkv's working cold-start
         * loader uses (0x11 → 0x13 → 0x41 → 0x12 → 0x15). Our probe_idcode reads
         * (if also on) sit far earlier, before the bare CS pulse; this tests
         * whether reads *adjacent* to config-enable are the load-bearing bit.
         * Forced to /256 (SSPI reads are garbage at /2); restores opt->cmd_br. */
        if (opt->prelude_reads) {
            spi3_set_br(7);
            spi3_read_reg8(0x11, fpga.probe_idcode);
            spi3_read_reg8(0x13, fpga.probe_user);
            spi3_read_reg8(0x41, fpga.probe_status);
            fpga.probe_id_bit = spi3_find_idcode(fpga.probe_idcode);
            spi3_set_br(opt->cmd_br);
        }

        /* [2] 12 00 */
#if FPGA_HW_CS_DUMMY
        (void)spi3_xfer(0x00);          /* [H2] CS-HIGH dummy, mirrors bb_cmd16 */
#endif
        SPI3_CS_ASSERT();
#if FPGA_HW_PRELUDE_GAPLESS
        spi3_xfer2_gapless(0x12, 0x00, &fpga.init_hs[4], &fpga.init_hs[5]);
#else
        fpga.init_hs[4] = spi3_xfer(0x12);
        fpga.init_hs[5] = spi3_xfer(0x00);
#endif
        SPI3_CS_DEASSERT();
        cfg_trace_capture(opt, 2);   /* T2: after INIT_ADDR */
        fpga_scope_delay_ms(opt->prelude_gap_ms);

        /* [3] 15 00 — own frame (mode 0) or held LOW into the upload (mode 2) */
#if FPGA_HW_CS_DUMMY
        (void)spi3_xfer(0x00);          /* [H2] CS-HIGH dummy, mirrors bb_cmd16 */
#endif
        SPI3_CS_ASSERT();
#if FPGA_SPIN_AT_CONFIG_ENABLE
        /* Experiment E (2026-07-27): park forever with the bus in EXACTLY the
         * state stock has at flash 0x0802DA42 — prelude 05/12 already sent, CS
         * LOW, 0x15 not yet clocked — so SWD can dump the full peripheral state
         * and diff it against the stock spin image (which has `b .` patched in
         * at that same instruction). Feed the IWDG in the loop: our firmware
         * starts it late, but it survives a soft reset from a previous boot and
         * must not reset us mid-dump. */
        for (;;) { wdt_counter_reload(); }
#endif
#if FPGA_HW_PRELUDE_GAPLESS
        /* The primary variable: clock 0x15 and its 0x00 back-to-back, no mid-frame
         * SCK idle. CS is untouched by the helper, so this is correct for mode 0
         * (own frame) and mode 2 (held LOW into the upload) alike. */
        spi3_xfer2_gapless(0x15, 0x00, &fpga.init_hs[7], &fpga.init_hs[8]);
#else
        fpga.init_hs[7] = spi3_xfer(0x15);
        fpga.init_hs[8] = spi3_xfer(0x00);
#endif
        if (opt->prelude_frame_mode != 2) {
            SPI3_CS_DEASSERT();
            cfg_trace_capture(opt, 3);   /* T3: after CONFIG_ENABLE */
        }
    }

    /* [3b] DIAGNOSTIC (probe_edit): read STATUS(0x41) at /256 IMMEDIATELY after
     * CONFIG_ENABLE — does 0x15 engage SYSTEM_EDIT_MODE (bit7)? Reads are only
     * valid at slow clock. Skipped in merge mode (CS held LOW into the upload).
     * Default off so the real attempt stays byte-unchanged. */
    if (opt->probe_edit && opt->prelude_frame_mode != 2) {
        spi3_set_br(7);                  /* /256 — valid SSPI read clock */
        spi3_xfer(0x00);                 /* bare clock, CS HIGH (frame) */
        SPI3_CS_ASSERT();
        spi3_xfer(0x41);
        spi3_xfer(0x00); spi3_xfer(0x00); spi3_xfer(0x00);
        for (unsigned i = 0; i < 4; i++)
            fpga.edit_mode_status[i] = spi3_xfer(0x00);
        SPI3_CS_DEASSERT();
        spi3_set_br(opt->cmd_br);        /* restore command clock */
    }

    /* [3c] Exp J, second half: read IDCODE again AFTER CONFIG_ENABLE. The
     * pre-prelude probe asks "does the FPGA answer at all?"; this asks "did 0x15
     * change that?" A part that ignores 0x11 before but answers it after would
     * mean CONFIG_ENABLE is landing and only the upload is broken — the opposite
     * of the current working theory, and worth one CS frame to rule out. */
    if (opt->probe_idcode && opt->prelude_frame_mode != 2) {
        spi3_set_br(7);                  /* /256 */
        spi3_read_reg8(0x11, fpga.probe_idcode_post);
        fpga.probe_id_bit_post = spi3_find_idcode(fpga.probe_idcode_post);
        spi3_set_br(opt->cmd_br);
    }

    /* Optional digest gap between CONFIG_ENABLE and the data stream (stock ~8µs
     * → default 0). Skipped in merge mode, where CS stays LOW into the upload. */
    if (opt->prelude_frame_mode != 2)
        fpga_scope_delay_ms(opt->pre_upload_gap_ms);

    /* [4] bitstream upload — 0x3B + full table. mode 2 continues the CS frame
     * opened by 15 00; modes 0/1 open a fresh CS frame here. */
    if (opt->prelude_frame_mode != 2) SPI3_CS_ASSERT();
    fpga.init_hs[10] = spi3_xfer(0x3B);  /* open upload */
    if (!opt->single_br) spi3_set_br(opt->upload_br);  /* EXP-34: keep SPE untouched */
    fpga.h2_rx_00_count = 0;
    fpga.h2_rx_ff_count = 0;
    fpga.h2_rx_other_count = 0;
    fpga.h2_close_rx_len = 0;
    memset((void *)fpga.h2_close_rx, 0, sizeof(fpga.h2_close_rx));
    while (reader.remaining) {
        unsigned length;
        const uint8_t *page = fpga_reader_next(&reader, &length);
        spi3_pump_h2_record(page, length);
    }
    if (!opt->single_br) spi3_set_br(opt->cmd_br);  /* EXP-34: keep SPE untouched */
    /* Trailing clocks: Gowin runs the CRC-check / DONE / wakeup on CCLK cycles
     * AFTER the last config byte. Our sequence sent none; rosenrot00's working
     * 2C23T SPI loader clocks ~200 dummy 0x00 here. Stay inside the upload CS
     * frame. Default 0 = stock-faithful; sweep via `fpga reinit tcN`. */
    for (uint32_t i = 0; i < opt->trailing_clocks; i++)
        spi3_xfer(0x00);
    SPI3_CS_DEASSERT();
    fpga.h2_bytes_sent = fpga_payload.size;
    fpga.h2_upload_done = 1;
    cfg_trace_capture(opt, 4);   /* T4: full bitstream sent, before the 3A close */

    /* [5] 3A 00 — close/commit in its own CS-LOW frame. Stock → 0xF8. */
    SPI3_CS_ASSERT();
    fpga_h2_record_close_rx(spi3_xfer(0x3A));
    fpga.h2_close_status = spi3_xfer(0x00);
    fpga_h2_record_close_rx(fpga.h2_close_status);
    SPI3_CS_DEASSERT();
    cfg_trace_capture(opt, 5);   /* T5: after CONFIG_DISABLE / close */

    /* [6] single 0x00 byte, CS LOW (stock flush frame at t=4.4484). */
    SPI3_CS_ASSERT();
    fpga_h2_record_close_rx(spi3_xfer(0x00));
    SPI3_CS_DEASSERT();

    /* [6b] Gowin STATUS_REGISTER read (opcode 0x41) — the authoritative config
     * status, which our sequence never read. Framed like rosenrot00's working
     * read_register32(0x41000000): a bare dummy byte (CS HIGH), then CS LOW,
     * opcode 0x41 + 3 pad bytes, then clock 4 bytes back. Decoded by the shell.
     * All-0xFF = FPGA not driving MISO (never entered config-receive) → config-
     * entry wall; CRC_ERROR/ID_VERIFY_FAILED set = bytes reached the engine →
     * wire/content problem. See sibling_loader_config_diff.md.
     *
     * CLOCK: forced to /256 here, NOT opt->cmd_br. SSPI reads are only valid at
     * a slow clock (fpga.c:1564); at /2 the MISO data arrives after the sampling
     * edge and we latch the PREVIOUS bit. That is not hypothetical — it is what
     * this very read has been doing since it was added. Every historical value
     * of this register ("stable 80 01 C8 10 across repeats", decoded as
     * "READY POR" in sibling_loader_config_diff.md:85-86) was taken at /2, and
     * 0x8001C810 is bit-for-bit 0x00039020 sampled one bit early:
     *
     *   0x00039020 = 0000 0000 0000 0011 1001 0000 0010 0000
     *   prepend the trailing 1 of the preceding word, shift right one:
     *              = 1000 0000 0000 0001 1100 1000 0001 0000 = 0x8001C810
     *
     * 0x8001C810 sets bits 4/11/31, which are not defined bits in the Gowin map
     * at all — the giveaway that it was never a real register value. Same bug
     * family as the /2 status reads and the floating-MISO reads. */
    spi3_set_br(7);                           /* /256 — the only valid SSPI read clock */

    /* ANCHOR FIRST. Read the IDCODE in the same window and at the same clock as
     * the status below, so cfg_status_reg is only believed on a read path proven
     * against a known answer (0x0120681B). This runs on every build, not just the
     * probe build: an unanchored status read is precisely what produced
     * "80 01 C8 10 = READY POR" and kept it alive for six weeks.
     *
     * It doubles as the configured/not-configured test. Exp L (2026-07-28): once
     * stock has configured the FPGA, the SSPI config port CLOSES and 0x11 returns
     * zeros, because the port then belongs to the user design carrying ADC data.
     * So an IDCODE that still answers HERE — after our full 115,638-byte upload
     * and the 0x3A close — means the config port never closed and we are
     * definitively not configured. */
    spi3_read_reg8(0x11, fpga.probe_idcode_close);
    fpga.probe_id_bit_close = spi3_find_idcode(fpga.probe_idcode_close);
    fpga.probe_close_read = true;   /* acq_opphase_trusted(): the read ran */

    spi3_xfer(0x00);                          /* bare clock, CS HIGH (frame) */
    SPI3_CS_ASSERT();
    spi3_xfer(0x41);
    spi3_xfer(0x00); spi3_xfer(0x00); spi3_xfer(0x00);
    for (unsigned i = 0; i < 4; i++)
        fpga.cfg_status_reg[i] = spi3_xfer(0x00);
    SPI3_CS_DEASSERT();
    spi3_set_br(opt->cmd_br);                 /* restore the command clock */

    /* Step 7c: post-upload scope config (5 register writes + status read). */
    fpga_scope_delay_ms(opt->post_close_ms);

    static const uint8_t scope_cfg[][2] = {
        { 0x01, 0x08 }, { 0x02, 0x03 }, { 0x06, 0x00 },
        { 0x07, 0x00 }, { 0x08, 0xAD },
    };
    for (unsigned i = 0; i < sizeof(scope_cfg) / sizeof(scope_cfg[0]); i++) {
        SPI3_CS_ASSERT();
        spi3_xfer(scope_cfg[i][0]);
        spi3_xfer(scope_cfg[i][1]);
        SPI3_CS_DEASSERT();
    }

    SPI3_CS_ASSERT();
    spi3_xfer(0x03);                          /* status read */
    for (unsigned i = 0; i < 4; i++)
        fpga.scope_status[i] = spi3_xfer(0xFF);
    SPI3_CS_DEASSERT();

    fpga_reconcile_timebase_after_arm();

    spi3_set_br(0);                      /* restore /2 (60MHz) for normal acq */

    if (sched_running && acq_task_handle) vTaskResume(acq_task_handle);

    return fpga.h2_close_status;
}

/* ═══════════════════════════════════════════════════════════════════
 * Initialization
 * ═══════════════════════════════════════════════════════════════════ */

void fpga_init(void)
{
    /* Clear state */
    memset(&fpga, 0, sizeof(fpga));
    fpga_stock_diag_reset();

    /* ---------------------------------------------------------------
     * Step 1: AFIO remap — disable JTAG-DP, keep SW-DP
     * This frees PB3/PB4/PB5 for SPI3 use.
     * Stock's (reg & ~0xF000) | 0x2000 at AFIO+0x08 is EXTICR1, not this.
     * Here: SWJ_CFG in IOMUX->remap plus the remap7 GMUX field (below).
     * --------------------------------------------------------------- */
    /* Enable IOMUX clock (should already be enabled from main.c) */
    crm_periph_clock_enable(CRM_IOMUX_PERIPH_CLOCK, TRUE);

    /* Disable JTAG and configure SPI3 pin mapping.
     *
     * AT32F403A has TWO remap systems:
     *   1. STM32-compatible: IOMUX->remap (offset 0x04) — same as GD32 AFIO_PCF0
     *      - Bits [26:24] swjtag_mux: 010 = disable JTAG, keep SWD
     *      - Bit [28] spi3_mux: 0 = PB3/PB4/PB5 (DEFAULT), 1 = PC10/PC11/PC12
     *   2. Extended GMUX: IOMUX->remap5/remap7 — AT32-specific
     *
     * The stock GD32 firmware uses system 1: writes AFIO_PCF0 bits [26:24]=010
     * and leaves bit 28=0 (SPI3 on PB3/PB4/PB5 by default). We must use the
     * same compatible register so both remap systems agree.
     */
    /* Read-modify-write the compatible remap register:
     * - Set bits [26:24] = 010 (JTAG off, SWD on)
     * - Clear bit [28] = 0 (SPI3 on PB3/PB4/PB5)
     * Stock's (reg & ~0xF000) | 0x2000 at AFIO+0x08 is EXTICR1 (EXTI3 to
     * PC3, the continuity buzzer line; EXP-93), not SWJ_CFG. */
    /* AT32F403A pin remapping: keep legacy SWJ_CFG and SWJTAG_GMUX aligned.
     *
     * The legacy SWJ_CFG in IOMUX->remap (offset 0x04) defaults to 000
     * (full JTAG enabled) on reset. PB3=JTDO, PB4=NJTRST in that state.
     * The GMUX SWJTAG in remap7 (offset 0x30) is a SEPARATE register.
     * Both must be set to free PB3/PB4 for SPI3 use.
     *
     * Legacy: SWJ_CFG bits [26:24] = 010 → JTAG off, SWD on
     *         Do NOT touch bit 28 (SPI3_MUX), stock leaves SPI3 on PB3/PB4/PB5.
     * GMUX:  SWJTAG = 010 only; leave SPI3_GMUX cleared like stock/scopediag.
     */
    /* Legacy JTAG disable — write-only bits, only modify SWJ_CFG [26:24] */
    {
        uint32_t remap = IOMUX->remap;
        remap &= ~(0x7u << 24);   /* Clear SWJ_CFG bits */
        remap |= (0x2u << 24);    /* Set SWJ_CFG = 010 (JTAG off, SWD on) */
        IOMUX->remap = remap;
    }

    /*
     * GMUX remap (AT32-specific).
     *
     * Stock V1.2.0 proves only the JTAG/SWD remap plus PB3/PB4/PB5 GPIO
     * configuration. It does not write SPI3_GMUX/remap5. B1 fix intentionally
     * keeps SPI3_GMUX_0010 set TRUE to preserve the default AT32 pin route.
     * This does not prove DMM calibration/range semantics by itself; it is a
     * routing-level correction only.
     */
    gpio_pin_remap_config(SWJTAG_GMUX_010, TRUE);
    gpio_pin_remap_config(SPI3_GMUX_0010, TRUE);

    /* ---------------------------------------------------------------
     * Step 2: USART2 init — 9600 baud, 8N1, TX+RX with interrupts
     * --------------------------------------------------------------- */
    crm_periph_clock_enable(CRM_USART2_PERIPH_CLOCK, TRUE);

    /* PA2 = USART2_TX: AF push-pull, 50MHz */
    gpio_init_type gpio_cfg;
    gpio_default_para_init(&gpio_cfg);
    gpio_cfg.gpio_pins = GPIO_PINS_2;
    gpio_cfg.gpio_mode = GPIO_MODE_MUX;
    gpio_cfg.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
    gpio_cfg.gpio_drive_strength = GPIO_DRIVE_STRENGTH_STRONGER;
    gpio_init(GPIOA, &gpio_cfg);

    /* PA3 = USART2_RX: Input floating */
    gpio_cfg.gpio_pins = GPIO_PINS_3;
    gpio_cfg.gpio_mode = GPIO_MODE_INPUT;
    gpio_cfg.gpio_pull = GPIO_PULL_NONE;
    gpio_init(GPIOA, &gpio_cfg);

    /* USART2 config: 9600 baud, 8N1 */
    USART2->baudr = system_core_clock / 2 / FPGA_USART_BAUD;  /* APB1 = HCLK/2 */
    USART2->ctrl1 = 0;
#if FPGA_USART_SILENT_SCOPE
    /* Experiment: leave USART2 fully DISABLED (UEN clear) like stock's scope boot.
     * No RE/TE/RDBFIEN/UEN, no NVIC — zero USART2 traffic on PA2/PA3. */
    (void)0;
#else
    USART2->ctrl1 |= (1 << 2);   /* RE: Receiver enable */
    USART2->ctrl1 |= (1 << 3);   /* TE: Transmitter enable */
    USART2->ctrl1 |= (1 << 5);   /* RDBFIEN: RX interrupt enable */
    USART2->ctrl1 |= (1 << 13);  /* UEN: USART enable */

    /* Enable USART2 interrupt in NVIC */
    NVIC_EnableIRQ(USART2_IRQn);
    NVIC_SetPriority(USART2_IRQn, 5);  /* Below FreeRTOS max syscall priority */
#endif

    /* ---------------------------------------------------------------
     * Step 3: USART init only, then wait for FPGA to finish booting
     *
     * The stock firmware does ~2-3 seconds of LCD init, boot screen
     * animation (including a power-button-release wait loop), SPI flash
     * reads, and timer/FreeRTOS setup BEFORE touching SPI3. During all
     * that time, the FPGA is loading its bitstream from internal flash
     * and initializing its SPI slave.
     *
     * Our custom firmware reaches this point much faster (~500ms after
     * power-on). If we start SPI3 before the FPGA finishes booting,
     * the SPI slave won't be active yet → MISO stuck at 0xFF.
     *
     * Add an explicit delay to match the stock firmware's implicit
     * boot time. Try 2000ms as a conservative starting point.
     *
     * Stock xQueueSend sites at 0x08026DCE..0x08026E2A target the SPI3 trigger
     * queue at 0x20002D78, not the USART/DVOM wire queue. The local queue does
     * not exist until fpga_create_tasks(), so those bytes are queued there after
     * the SPI3 task queue is created.
     * --------------------------------------------------------------- */
#if FPGA_WARM_HANDOFF_TEST
    /* FPGA is already configured by stock — don't wait 2s (that long float
     * is what stopped capture in round 1). PC6/PB11/PC11 were driven to scope
     * posture at the very top of main(); just settle briefly. */
    systick_delay_ms(50);
#else
    systick_delay_ms(2000);
#endif

    /* ---------------------------------------------------------------
     * Step 4: SPI3 peripheral init — Mode 3, Master, /2 prescaler
     *
     * AT32 SPI4 peripheral is at 0x40003C00 (same address as GD32 SPI3).
     * The AT32 HAL calls this SPI4, but we use direct register access
     * to match the stock firmware exactly.
     * --------------------------------------------------------------- */
    /* Enable SPI3 clock (bit 15 of APB1EN).
     * BUG FIX: was CRM_SPI4_PERIPH_CLOCK (bit 16) — wrong peripheral!
     * On AT32F403A, SPI3 (0x40003C00) and SPI4 (0x40004000) are separate.
     * PB3/PB4/PB5 map to SPI3, not SPI4. */
    crm_periph_clock_enable(CRM_SPI3_PERIPH_CLOCK, TRUE);

    /* PB3 = SPI3_SCK: AF push-pull. GPIO_DRIVE_STRENGTH_STRONGER (=0x01) yields
     * CRL nibble 0x9 = MODE[1:0]=01 = 10 MHz slew — matches stock's PB3 exactly
     * (Exp E/R SWD dump; H6, 2026-08-25). NOT 50 MHz as an earlier comment said. */
    gpio_cfg.gpio_pins = GPIO_PINS_3;
    gpio_cfg.gpio_mode = GPIO_MODE_MUX;
    gpio_cfg.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
    gpio_cfg.gpio_drive_strength = GPIO_DRIVE_STRENGTH_STRONGER;
    gpio_init(GPIOB, &gpio_cfg);

    /* PB4 = SPI3_MISO.
     * Exp E (2026-07-28) measured stock as input PULL-UP here (GPIOB CRL pin4
     * nibble 8 = CNF 10, with ODR bit4 set) while ours was input FLOATING
     * (nibble 4 = CNF 01). Stock's pull-up is exactly why an undriven MISO
     * reads 0xFF in the issue-#18 capture; a floating input has no defined
     * idle level, which makes every status byte we sample suspect. */
    gpio_cfg.gpio_pins = GPIO_PINS_4;
    gpio_cfg.gpio_mode = GPIO_MODE_INPUT;
#if FPGA_STOCK_FIDELITY || FPGA_WARM_HANDOFF_TEST
    /* Warm-handoff also wants stock's defined idle level: the acquisition
     * loop samples MISO with no config-port anchor available (Exp L), so a
     * floating input would make idle bytes unreadable noise. */
    gpio_cfg.gpio_pull = GPIO_PULL_UP;
#else
    gpio_cfg.gpio_pull = GPIO_PULL_NONE;
#endif
    gpio_init(GPIOB, &gpio_cfg);
    gpio_cfg.gpio_pull = GPIO_PULL_NONE;   /* restore shared struct default */

    /* PB5 = SPI3_MOSI: AF push-pull, 50MHz */
    gpio_cfg.gpio_pins = GPIO_PINS_5;
    gpio_cfg.gpio_mode = GPIO_MODE_MUX;
    gpio_cfg.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
    gpio_cfg.gpio_drive_strength = GPIO_DRIVE_STRENGTH_STRONGER;
    gpio_init(GPIOB, &gpio_cfg);

    /* PB6 = SPI3_CS: GPIO output push-pull (software CS) */
    gpio_cfg.gpio_pins = GPIO_PINS_6;
    gpio_cfg.gpio_mode = GPIO_MODE_OUTPUT;
    gpio_cfg.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
    gpio_cfg.gpio_drive_strength = GPIO_DRIVE_STRENGTH_STRONGER;
    gpio_init(GPIOB, &gpio_cfg);

    /* CS deassert (idle HIGH) */
    SPI3_CS_DEASSERT();

    /* PC6 = FPGA SPI enable: output push-pull, set HIGH */
#if FPGA_STOCK_FIDELITY
    /* Experiment F: the two pins stock drives that Exp C never covered.
     * At the CONFIG_ENABLE instant the Exp E dump measured stock as
     *   PC2  : GPIOC CRL nibble 1 (output push-pull 10MHz), ODR bit2  = 1 -> HIGH
     *   PB12 : GPIOB CRH nibble 1 (output push-pull 10MHz), ODR bit12 = 1 -> HIGH
     * and our firmware as floating input (nibble 4) on both. The Exp C ablation
     * covered only the analog-frontend bank (PC12/PE4/PE5/PE6/PA15/PA10/PB10),
     * so neither of these is refuted. PB12 is plausibly SPI2 NSS = SPI-flash CS
     * (stock enables SPI2 and drives PB13/14/15 AF-PP) and therefore probably
     * benign, but that is unproven and it costs nothing to match. */
    gpio_cfg.gpio_mode = GPIO_MODE_OUTPUT;
    gpio_cfg.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
    gpio_cfg.gpio_drive_strength = GPIO_DRIVE_STRENGTH_STRONGER;

    gpio_cfg.gpio_pins = GPIO_PINS_2;
    gpio_init(GPIOC, &gpio_cfg);
    GPIOC->scr = (1U << 2);    /* PC2 HIGH */

    gpio_cfg.gpio_pins = GPIO_PINS_12;
    gpio_init(GPIOB, &gpio_cfg);
    GPIOB->scr = (1U << 12);   /* PB12 HIGH */

#if FPGA_FIDELITY_DRIVE_PB9
    /* Stock has PB9 AF push-pull; level unknown (AF output is not in ODR).
     * Driving it HIGH as GPIO is a guess — sweep knob only. */
    gpio_cfg.gpio_pins = GPIO_PINS_9;
    gpio_init(GPIOB, &gpio_cfg);
    GPIOB->scr = (1U << 9);
#endif

#if FPGA_FIDELITY_DRIVE_PC1
    /* ── PC1: the pin Exp F's enumeration could not see ─────────────────
     *
     * Exp F closed five differences and CLAUDE.md concluded from it that
     * "static MCU state is EXCLUDED". That conclusion was scoped to what the
     * diff could detect, and the diff compared output LEVELS. PC1 is invisible
     * to that method: at the CONFIG_ENABLE instant both firmwares read ODT
     * bit1 = 0. The difference is entirely in the config nibble —
     *
     *   stock  GPIOC CRL nibble 1 = 0x1  -> output push-pull 10MHz, driven LOW
     *   ours   GPIOC CRL nibble 1 = 0x4  -> floating input
     *
     * A driven-low output and a floating input whose ODT happens to read 0 are
     * the same number in every level-based comparison, and different signals on
     * the wire. (Re-derived 2026-08-11 by diffing swd_stock.txt against
     * swd_ours.txt on CRL/CRH rather than ODT.)
     *
     * Stock reaches this state through the 4-way selector at 0x0802C608, which
     * drives a 2-bit code onto PC2:PC1 from GPIOC BSRR/BRR:
     *
     *   [r9,#20]==0  neither pin touched
     *   ==1  (0x0802C624)  BSRR=4, BSRR=2   -> PC2 H, PC1 H
     *   ==2  (0x0802C64A)  BRR =4, BRR =2   -> PC2 L, PC1 L
     *   ==3  (0x0802C632)  BSRR=4, BRR =2   -> PC2 H, PC1 L
     *
     * The Exp E dump pins stock to the ==3 arm (ODT bit2 set, bit1 clear), so
     * PC2 HIGH + PC1 LOW is the code held when CONFIG_ENABLE goes out. Exp F
     * already matched PC2; this closes the other half of the pair.
     *
     * Note this is NOT the "paired pulse" the session plan proposed. Both
     * writes in the ==1 arm target BSRR, so no arm of the selector produces a
     * low-then-high edge — stock never pulses these pins. The untested
     * dimension is the HELD code, which is what this does. PC1 is `Unknown` in
     * HARDWARE_PINOUT.md and our firmware has never driven it in any build.
     *
     * No contention risk: stock itself drives this pin push-pull both ways from
     * eight sites in the image, so the net is MCU-owned. */
    gpio_cfg.gpio_pins = GPIO_PINS_1;
    gpio_init(GPIOC, &gpio_cfg);
    GPIOC->clr = (1U << 1);    /* PC1 LOW — stock's level at CONFIG_ENABLE */
#endif

#if FPGA_FIDELITY_DRIVE_UNCOVERED
    /* ── The rest of the pins stock drives and we leave floating ──────────
     *
     * From the same CRL/CRH diff. Every pin here is push-pull output in stock
     * at the CONFIG_ENABLE instant and a floating input in ours, and none has a
     * known function that would already exclude it:
     *
     *   PA6   AF-PP in stock, level not observable (AF output bypasses ODT).
     *         Driven LOW here as a guess; CLAUDE.md lists it as undocumented
     *         "analog frontend control".
     *   PC11  meter MUX enable — known function, but stock holds it LOW here
     *         and we float it, so it is still an open difference.
     *   PD2 PD3 PD6 PD13   stock drives all four as plain GPIO. PD2/PD3 were
     *         hunted in 2026-06 and called negative, but that was under the
     *         unreadable-status regime (reads at /2), so neither has ever had a
     *         valid test. PD13 appeared in the Exp P census as LOW-only.
     *
     * Deliberately NOT included:
     *   PA15 PA10 PB10 PC12 PE4 PE5 PE6   analog frontend bank — Exp C refuted
     *   PA7 PB0 PC5 PE2                   button matrix rows; we own these and
     *                                     need them for the SAVE/POWER gates
     *   PB13 PB14 PB15                    SPI2 AF; the clock gate is already
     *                                     matched above and the peripheral is
     *                                     unused by us
     *   PD12                              diverges the other way (AF in ours,
     *                                     GPIO in stock) — our EXMC uses it
     *
     * Safe because our EXMC leaves PD2/PD3/PD6/PD13 floating, so driving them
     * cannot disturb the LCD — which is how the result gets read. */
    gpio_cfg.gpio_pins = GPIO_PINS_6;
    gpio_init(GPIOA, &gpio_cfg);
    GPIOA->clr = (1U << 6);    /* PA6 LOW */

    gpio_cfg.gpio_pins = GPIO_PINS_11;
    gpio_init(GPIOC, &gpio_cfg);
    GPIOC->clr = (1U << 11);   /* PC11 LOW */

    gpio_cfg.gpio_pins = GPIO_PINS_2 | GPIO_PINS_13;
    gpio_init(GPIOD, &gpio_cfg);
    GPIOD->clr = (1U << 2) | (1U << 13);    /* PD2, PD13 LOW */

    gpio_cfg.gpio_pins = GPIO_PINS_3 | GPIO_PINS_6;
    gpio_init(GPIOD, &gpio_cfg);
    GPIOD->scr = (1U << 3) | (1U << 6);     /* PD3, PD6 HIGH */
#endif

    /* Stock sets APB1EN bit14 (SPI2) before the config sequence; we never did.
     * The peripheral itself is unused by us — this only matches the clock-gate
     * state so the enumerable diff closes to zero. */
    crm_periph_clock_enable(CRM_SPI2_PERIPH_CLOCK, TRUE);
#endif  /* FPGA_STOCK_FIDELITY */

    /* PB11 = FPGA active mode — DO NOT configure as output yet!
     *
     * Stock firmware sets PB11 HIGH in "step 52" (just before
     * vTaskStartScheduler), but critically does NOT configure PB11
     * as a GPIO output before SPI3 init. On reset, PB11 defaults
     * to floating input. If the FPGA has an internal pull-up on its
     * PB11-connected pin, floating = HIGH = active mode.
     *
     * Previously we configured PB11 as output push-pull here, which
     * drives it LOW (GPIO output default). If the FPGA gates its
     * SPI slave interface on PB11, this would explain MISO stuck at
     * 0xFF and zero USART echo frames.
     *
     * PB11 gpio_init + set HIGH is deferred until the post-H2 meter
     * frontend projection, before the meter activation command block. */

    /*
     * SPI3 register configuration (direct, matching stock firmware):
     *   CTRL1: Master, CPOL=1, CPHA=1, 8-bit, MSB first, SSM=1, SSI=1, /2
     *
     * Bit layout of SPI_CTRL1:
     *   [0]   CPHA   = 1 (Mode 3)
     *   [1]   CPOL   = 1 (Mode 3)
     *   [2]   MSTEN  = 1 (Master)
     *   [5:3] MDIV   = 000 (/2 prescaler → 60MHz from 120MHz APB1)
     *   [6]   SPIEN  = 0 (enable later)
     *   [7]   LTF    = 0 (MSB first)
     *   [8]   SWCSIN = 1 (SSI high)
     *   [9]   SWCSEN = 1 (SSM enable)
     *   [10]  RONLY  = 0 (full duplex)
     *   [11]  FBN    = 0 (8-bit)
     */
    FPGA_SPI->ctrl1 = (1 << 0)   /* CPHA = 1 */
               | (1 << 1)   /* CPOL = 1 */
               | (1 << 2)   /* MSTEN = 1 */
               /* BR[2:0] = 000 → /2 prescaler = 60MHz from 120MHz APB1.
                * Compliance audit (2026-04-06): stock uses /2 (60MHz),
                * confirmed by fpga_task_annotated.c, FPGA_TASK_ANALYSIS.md,
                * and remaining_unknowns.md. We had (1<<3) = /4 = 30MHz
                * which was WRONG — half the expected clock rate. */
               | (1 << 8)   /* SWCSIN (SSI) = 1 */
               | (1 << 9);  /* SWCSEN (SSM) = 1 */

    /* Stock firmware sets CTL1 |= 0x03 (RXDMAEN + TXDMAEN).
     * Compliance audit (2026-04-06): our previous comment that "DMA must
     * be DISABLED or the data register won't work" was WRONG. On AT32/STM32F1,
     * setting DMA enable bits without configuring DMA channels just causes
     * ignored DMA requests — polled DR access still works fine. The FPGA
     * may depend on seeing these DMA request signals as part of its SPI
     * slave handshake. Match stock exactly. */
    FPGA_SPI->ctrl2 = 0x03;  /* RXDMAEN + TXDMAEN (match stock) */

    /* Enable SPI */
    FPGA_SPI->ctrl1 |= (1 << 6) /* SPE */;

    /* Enable SPI3 interrupt in NVIC (stock enables IRQ #51).
     * We use polled transfers, but the stock firmware enables this and the
     * FPGA may expect it. Stub handler below clears any pending flags. */
    NVIC_EnableIRQ(SPI3_I2S3EXT_IRQn);

    /*
     * PC6 = FPGA SPI enable.
     *
     * Stock V1.2.0 enables/configures SPI3 first, then configures GPIOC.6 and
     * drives it high before the 100 ms pre-handshake delay. The previous open
     * firmware raised PC6 before SPI3 CTRL1/CTRL2/SPE were programmed, which
     * could expose an unready SPI master to the FPGA. Keep this ordering close
     * to the stock boot trace instead of treating PC6 as a harmless early GPIO.
     * This is still not H2 acceptance proof; live low-DCV validation decides
     * whether the FPGA actually applied the table.
     */
    gpio_cfg.gpio_pins = GPIO_PINS_6;
    gpio_cfg.gpio_mode = GPIO_MODE_OUTPUT;
    gpio_cfg.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
    gpio_cfg.gpio_drive_strength = GPIO_DRIVE_STRENGTH_STRONGER;
    gpio_init(GPIOC, &gpio_cfg);
    GPIOC->scr = PC6_MASK;

    /* Capture register state for diagnostics */
    fpga.diag_remap5 = IOMUX->remap;   /* STM32-compatible remap */
    fpga.diag_remap7 = IOMUX->remap5;  /* AT32 GMUX remap5: spi3_gmux lives here */
    fpga.diag_spi_ctrl1 = FPGA_SPI->ctrl1;
    fpga.diag_spi_sts = FPGA_SPI->sts;

    /* ---------------------------------------------------------------
     * Step 5: SysTick delay
     * Stock firmware has ~100ms delay after SPI3 enable before
     * handshake. Previous value was 20ms total — too short.
     * --------------------------------------------------------------- */
    systick_delay_ms(100);

    /* ---------------------------------------------------------------
     * Step 6: SPI3 FPGA handshake — CS-framed commands (stock-faithful)
     *
     * GROUND-TRUTHED 2026-06-10 from arm-none-eabi-objdump of the raw
     * stock V1.2.0 binary. The sequence lives in master init
     * (FUN_08023A50) at 0x0802676E–0x08026D8x; the bulk-upload loop at
     * 0x08026B28 occurs exactly once in the image. Register tracking:
     *   r4 = 0x40011000 (GPIOC base), lr = 0xFFFFFC10, ip = 0xFFFFFC14
     *   [r4,lr] = 0x40010C10 = GPIOB_BSRR → PB6 HIGH = CS DEASSERT
     *   [r4,ip] = 0x40010C14 = GPIOB_BRR  → PB6 LOW  = CS ASSERT
     *
     * This INVERTS the CS polarity claimed by
     * SPI3_HANDSHAKE_BYTE_ACCURATE.md (which also mis-attributed the
     * code to FUN_08027a50 — that doc's warmup bursts and held-low CS
     * are not in the stock image). Stock frames EACH command in its own
     * CS-LOW window and clocks one dummy byte with CS HIGH in between:
     *
     *   CS↑ 00 | CS↓ 05 00 CS↑ 00 | ~100ms
     *          | CS↓ 12 00 CS↑ 00 | ~100ms
     *          | CS↓ 15 00 CS↑ 00 |
     *          | CS↓ 3B <115,638-byte bitstream> CS↑ 00
     *          | CS↓ 3A 00 CS↑ 00 | CS↓ 00 CS↑ 00
     *
     * The H2 blob is the Gowin FPGA bitstream, not a cal table — same
     * 0x3B/0x3A bracket, size ±1 byte, and 160-byte frame structure as
     * the working rosenrot00/OpenScope-2C23T HW4 loader. See
     * analysis_v120/h2_extracted/h2_is_gowin_bitstream_2c23t_evidence.md
     * and docs/fpga_bitstream_replay_plan.md.
     *
     * Every stock byte is a full-duplex polled exchange (wait TXE →
     * write → wait RXNE → read); spi3_xfer matches that exactly, and
     * spi3_pump_h2_record is the gap-free equivalent for the bulk stream.
     * --------------------------------------------------------------- */

    /* The full PB11-arm → prelude → bitstream upload → close → scope-config
     * handshake now lives in fpga_spi3_config_sequence() so the debug shell
     * (`fpga reinit`) can replay it on demand for fast iteration without a
     * reflash. Parameters let us sweep the variables under investigation. */
#if FPGA_BUS_RELEASED_BOOT
    /* Boot-into-bus-released: hand SPI3 to an external master and stay off it.
     * Do NOT run the MCU's SSPI config upload — leave the FPGA's config port
     * pristine for an FT232H (JTAG TAP) or ESP32 (SSPI pads). fpga_bus_release()
     * tri-states PB3/PB5/PB6, stages PC6/PB11 HIGH, keeps PC9 power-hold, and the
     * acq task is gated off via fpga.bus_released. Mark init done and bail before
     * the meter-frontend routing + meter USART traffic (keep the wire quiet). */
    fpga.initialized = true;
    fpga_bus_release();
    return;
#elif FPGA_WARM_HANDOFF_TEST
    /* Warm-handoff test: the FPGA was already configured (scope) by stock
     * before the no-power-loss handoff. Do NOT run the SSPI config sequence —
     * the running design's config port is closed anyway, and reading it
     * desynchronises acquisition (Exp L). Arm PB11 (active mode) to match
     * stock's scope-run posture (PC6 is already HIGH from above), then set up
     * the two things the acquisition task needs, mark init done, and bail
     * before the meter-frontend routing + meter USART commands. */
    gpio_cfg.gpio_pins = GPIO_PINS_11;
    gpio_cfg.gpio_mode = GPIO_MODE_OUTPUT;
    gpio_cfg.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
    gpio_cfg.gpio_drive_strength = GPIO_DRIVE_STRENGTH_STRONGER;
    gpio_init(GPIOB, &gpio_cfg);
    GPIOB->scr = PB11_MASK;   /* PB11 HIGH — FPGA active (match stock scope) */

#if FPGA_CONFIG_B
    /* Cold-config + live-readout rig (2026-08-13): instead of relying on a stock
     * pre-config (the plain warm handoff), DO the bit-bang cold config HERE, then
     * fall through to the warmtest read/render pipeline. This is the reliable
     * arm-test bench: real config (Build B breaks the wall, DONE_FINAL set) plus
     * the fpga_warmtest_acq_task 0x04/0x05 readout that latches the demo trace off
     * on real data. Runs AFTER PB11 (IOR1B) and with PC6 (IOB7B) already HIGH from
     * Step 4, so the engine-arm co-enables are asserted when the FPGA_CONFIG_B_ARM
     * writes fire inside the sequence. `make guest-coldtrace`. */
    fpga_bitbang_config_sequence();
#elif FPGA_CONFIG_A_HWSPI
    /* H7 confirmation: HARDWARE-SPI config at /2 (stock's write rate), then the
     * same five-write arm coldtrace uses. If the demo trace latches off, HW-SPI
     * config-entry works and the wall was write-rate (/256) all along. */
    fpga_spi3_config_sequence(&(fpga_cfg_seq_opts_t){
        .upload_br = 0,          /* /2 (60MHz) — stock's upload rate */
        .cmd_br    = 0,          /* /2 (60MHz) — stock's prelude WRITE rate */
        .prelude_gap_ms = 100,
        .post_close_ms  = 600,
        .arm_pb11  = 1,
        .probe_edit = 1,
    });
    /* Five-write engine arm (coldtrace's FPGA_CONFIG_B_ARM burst), at /256 —
     * runtime opcodes on the now-configured user design. PB11/PC6 already HIGH. */
    fpga_scope_delay_ms(600);
    spi3_set_br(7);
    fpga_scope_write_reg(0x01, 0x08);
    fpga_scope_write_reg(0x02, 0x03);
    fpga_scope_write_reg(0x06, 0x00);
    fpga_scope_write_reg(0x07, 0x00);
    fpga_scope_write_reg(0x08, 0xAD);
    spi3_set_br(0);              /* back to /2 for acquisition */
#endif

    /* PC0 = FPGA data-ready, active LOW. Nothing else in the image ever
     * configures this pin — every prior read relied on the reset-default
     * floating input. Make it an explicit input with PULL-UP: undriven ⇒
     * HIGH ⇒ "not ready", so a floating line on an unconfigured FPGA cannot
     * fake a data-ready and poison the cold-boot negative control. A
     * configured FPGA actively driving the line wins over the weak pull. */
    gpio_cfg.gpio_pins = GPIO_PINS_0;
    gpio_cfg.gpio_mode = GPIO_MODE_INPUT;
    gpio_cfg.gpio_pull = GPIO_PULL_UP;
    gpio_init(GPIOC, &gpio_cfg);
    gpio_cfg.gpio_pull = GPIO_PULL_NONE;   /* restore shared struct default */

    /* PC0 falling-edge counter on EXINT0 (2026-08-14) — the data-ready EDGE
     * instrument. Counts fresh ready events regardless of pulse width (a
     * polled level read is blind to short deasserts, which kept every prior
     * PC0 observation regime-ambiguous) and paces the acquisition task the
     * way stock's runtime is paced (June capture: one 04/05 pair per ready
     * event, never a level re-read). Read the count in `status`. */
    IOMUX->exintc1_bit.exint0 = 2;         /* EXINT line 0 <- port C */
    {
        exint_init_type ei;
        exint_default_para_init(&ei);
        ei.line_select   = EXINT_LINE_0;
        ei.line_mode     = EXINT_LINE_INTERRUPT;
        ei.line_polarity = EXINT_TRIGGER_FALLING_EDGE;
        ei.line_enable   = TRUE;
        exint_init(&ei);
    }
    nvic_irq_enable(EXINT0_IRQn, 6, 0);

    /* Trigger DAC — THE missing link (Stlkv, issue #18, 2026-08-12): the MCU
     * reset zeroes DAC1 (PA4, DHR12R1 @ 0x40007408), the FPGA's trigger
     * comparator loses its reference, and every capture reads flat zeros
     * until it is restored. Arm mid-scale. Touches only MCU-internal state
     * (CRM clocks, PA4 analog, DAC registers) — cannot disturb the FPGA.
     * The signal generator is DAC2 and leaves this alone. */
    scope_trigger_dac_raw(2048);

#if FPGA_CH2_TRIGGER
    /* CH2 trigger reference — TMR13 CH1 PWM-DAC on PA6, the CH2 analog of the
     * DAC1 arm above (ripcord contract 38; bench plan item 5, 2026-08-13). Our
     * firmware never programmed TMR13, so CH2's comparator had no reference and
     * was predicted dead. Bring TMR13 up (stock config, decoded from master_init)
     * and arm mid-scale. Like the DAC1 write this is MCU-internal (CRM/PA6/TMR13)
     * and cannot disturb the FPGA. ⚠ Drives PA6 as AF PWM — confirm on the bench
     * that PA6 is really the CH2 reference and not a conflicting frontend line. */
    scope_trigger_ch2_init();
    /* Arm at the code that CENTERS CH2, not raw mid-scale. DAC1 (CH1) centers at
     * 2048 because it is a true 12-bit DAC — 2048 is mid voltage. TMR13 is a
     * PWM-DAC through an RC filter, so its centering code is NOT 2048: bench
     * unit #1, range 5 (2026-08-27, JDS6600 on CH2) measured 2048->mean 65,
     * 3072->mean 195, which interpolates to ADC 128 at code 2544. Arming 2048
     * left CH2 at mean ~65 (low, looked like "railed noise" with no signal);
     * 2544 boots CH2 centered, mirroring CH1's fixed-arm pattern. The runtime
     * `fpga scope center ch2` servo refines this per-range / per-unit. */
    scope_trigger_ch2_raw(2544);
#endif

    /* Frontend relays — bench run 3 (2026-08-12, first live capture): the
     * engine free-runs after a pinhole handoff, but the trace sat at the
     * baseline and ignored a 4.2 V battery, because the MCU reset floats
     * the relay bank (PC12/PE4/PE5/PE6/PA15/PA10/PB10) and the coils drop —
     * input path disconnected. Configure the bank as outputs (Step 9
     * normally does this but warmtest returns before it) and drive stock's
     * scope posture for the UI's default range. Pure GPIO relay writes:
     * Exp C proved these are signal relays, not config straps, so this
     * cannot disturb the FPGA. (PA15 is free — SWJ_CFG remap ran above.) */
    gpio_cfg.gpio_mode = GPIO_MODE_OUTPUT;
    gpio_cfg.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
    gpio_cfg.gpio_drive_strength = GPIO_DRIVE_STRENGTH_STRONGER;
    gpio_cfg.gpio_pins = GPIO_PINS_12;
    gpio_init(GPIOC, &gpio_cfg);
    gpio_cfg.gpio_pins = GPIO_PINS_4 | GPIO_PINS_5 | GPIO_PINS_6;
    gpio_init(GPIOE, &gpio_cfg);
    gpio_cfg.gpio_pins = GPIO_PINS_15 | GPIO_PINS_10;
    gpio_init(GPIOA, &gpio_cfg);
    gpio_cfg.gpio_pins = GPIO_PINS_10;
    gpio_init(GPIOB, &gpio_cfg);

    /* AC/DC COUPLING RELAYS — PD12 (CH1), PD13 (CH2), HIGH = DC.
     * Found 2026-08-15 in stock's scope settings handler (0x0800BD60 item 2 ->
     * GPIOD BSRR/BRR at 0x0800C846..0x0800C93E; boot restore at 0x0802C58E;
     * state bytes ms[0x00]/ms[0x01], 0=AC 1=DC), and BENCH-CONFIRMED the same
     * evening: with PD12 driven HIGH a 300 mV -> 3 V DC step moved the captured
     * mean 218 -> railed, where before it did not move at all.
     *
     * ⚠ WHY THIS WAS INVISIBLE: our reset default leaves PD12 in EXMC ALTERNATE
     * FUNCTION (address line A17) — GPIOD CRH read 0xBB4BBBBB on the bench, and
     * an AF pin ignores ODR, so writing BSRR did nothing. None of our LCD
     * accesses assert A17 (the LCD's RS is A16/PD11 — 0x6001FFFE vs 0x60020000
     * differ in HADDR bit 17 = A16, despite the comment in lcd.c), so EXMC held
     * PD12 LOW forever = permanently AC-coupled, with a ~9 Hz high-pass that we
     * spent a morning characterising as an analog property of the front end.
     * Taking the pins as plain GPIO outputs is what stock does (its GPIOD CRH
     * nibbles for PD12/PD13 are 1 = output push-pull in the Exp E SWD dump).
     *
     * DC is the default for scope work; a coupling menu should drive these. */
    gpio_cfg.gpio_pins = GPIO_PINS_12 | GPIO_PINS_13;
    gpio_init(GPIOD, &gpio_cfg);
    GPIOD->scr = (1U << 12) | (1U << 13);   /* both channels DC-coupled */

    fpga_set_scope_frontend_ranges(scope_state_get());
    /* (The PC12-HIGH override that used to sit here is gone: PC12 is the input
     * PATH select, not the DC-coupling select — the range table now sets it
     * per range, and coupling is PD12/PD13 above. Bench 2026-08-15.) */

    /* Scope-engine restart — the fallback knob, promoted to the main path
     * after the first bench run (2026-08-12): with DAC1 restored but nothing
     * else sent, PC0 stayed HIGH forever (OK:0, TO climbing) — the capture
     * engine does not resume on its own after an MCU reset. Stock's runtime
     * init sends these five writes ~600 ms after the 0x3A close; per Stlkv
     * register 0x02 is the acquisition-mode selector (03 = run) and 0x08
     * carries the digital trigger level (offset-binary, 0xAD = level 0x2D).
     * These are SCOPE-ENGINE opcodes (0x01/0x02/0x06/0x07/0x08), each in its
     * own CS frame — NOT Gowin config-port opcodes — and Stlkv bench-proved
     * them safe against a live design. The 0x03 status read populates the
     * overlay's SS: field (stock boot capture: 00 01 42 2E 2E; Stlkv's
     * inherited state: 80 00 00 00). */
#if FPGA_WARMTEST_SEND_CFG_WRITES
    /* DISABLED BY DEFAULT after bench run 2 (2026-08-12): sending these did
     * not move anything (SS: read back all zeros, PC0 still stuck HIGH), and
     * Stlkv's issue-#18 report says that in HIS rig "after the five writes
     * PC0 goes constant-high" — i.e. they may STALL a free-running engine
     * rather than start a stopped one. His working capture never sent them
     * at boot. Kept compilable behind this flag for a future variant. */
    {
        static const uint8_t warm_cfg[][2] = {
            {0x01, 0x08}, {0x02, 0x03}, {0x06, 0x00}, {0x07, 0x00}, {0x08, 0xAD},
        };
        for (unsigned wi = 0; wi < sizeof(warm_cfg) / sizeof(warm_cfg[0]); wi++) {
            SPI3_CS_ASSERT();
            spi3_xfer(warm_cfg[wi][0]);
            spi3_xfer(warm_cfg[wi][1]);
            SPI3_CS_DEASSERT();
            systick_delay_ms(2);
        }
        SPI3_CS_ASSERT();
        spi3_xfer(0x03);
        for (unsigned si = 0; si < 4; si++)
            fpga.scope_status[si] = spi3_xfer(0xFF);
        SPI3_CS_DEASSERT();
    }
#endif

    fpga.initialized = true;
    return;
#elif FPGA_CONFIG_B
    /* Build B: the bit-bang transplant runs INSTEAD of the hardware-SPI
     * sequence (it owns PB3/4/5/6 as GPIO for the handshake, then restores
     * SPI3 AF). Everything else in fpga_init is identical. */
    fpga_bitbang_config_sequence();
#else
    fpga_spi3_config_sequence(&(fpga_cfg_seq_opts_t){
#if FPGA_CONFIG_A
        /* Build A: both phases at /256 (NOT just the reads). upload_br=7 makes
         * the 115,638-byte 0x3B payload clock at /256 too — ≈115638×8×256/120MHz
         * ≈ 2.0s, which the bench plan accepts. cmd_br takes the /256 branch
         * below (this is not a fidelity build). prelude_reads inserts the V0.4
         * reads before INIT_ADDR; probe_edit reads the wall (ED) after 0x15. */
        .upload_br      = 7,
        .prelude_reads  = 1,
        .probe_edit     = 1,
#else
        .upload_br      = SPI3_UPLOAD_BR,
#endif
#if FPGA_OMIT_05
        /* 2026-08-13, issue #18: hardware-SPI path with 0x05 ERASE_SRAM omitted.
         * The single-variable test maksidze proposed and we committed to running
         * in parallel — it separates "bit-bang vs AF" from "no-0x05 vs 0x05",
         * the confound our own Build A/B comparison could not break. probe_edit
         * reads STATUS(0x41) after CONFIG_ENABLE so the overlay shows whether
         * SYSTEM_EDIT_MODE engaged, which is the wall test proper. */
        .omit_05        = 1,
        .probe_edit     = 1,
#endif
        .prelude_gap_ms = 100,
        .post_close_ms  = 600,
        .arm_pb11       = 1,
        /* 2026-07-27: the boot path had never set these two, so both took the
         * zero default — and both defaults were wrong.
         *
         * cmd_br = 7 (/256): the SSPI READ path is clock-limited (this file,
         * L1564: "IDCODE reads garbage at /2, clean at /256"). At the previous
         * default of 0 (/2, 60MHz) every status read — 0x3A close, the 0x03
         * scope status, and the 0x41 STATUS_REGISTER — was clocked in the known-
         * garbage domain, which is exactly what the bench showed (CL=FF instead
         * of stock's F8; SS/CFG returning rotations of a repeating 00 01 C8 10
         * pattern). Only the bulk 0x3B payload uses upload_br, so this does not
         * slow the 115KB upload.
         *
         * KNOWN TRADEOFF: stock clocks its prelude writes at /2, so /256 is a
         * deliberate divergence on the WRITE side. It is currently the right
         * call because stock never gates on the config status reply (it ignores
         * it entirely) whereas we depend on reading it, and switching br mid-CS-
         * frame would glitch the frame. Revisit if write timing is ever
         * implicated. Bench-checked 2026-07-27: prelude at /256 changed nothing
         * behaviourally, and turned CFG from 8001C810 into 00039020.
         * CORRECTED TWICE, read both. Exp I (2026-07-28) claimed 00039020 was
         * NOT a real value but a bit-rotation of a free-running 0xC8100001 MISO
         * pattern, just as 8001C810 was. **Exp J WITHDREW that same day and it
         * must not be re-derived.** The rotation is real (0xC8100001 is
         * 00039020 rotated left 15) but the causality was inverted: 00039020 is
         * the GENUINE register value, and 0xC8100001 was a misaligned /2 read of
         * it. Exp J proved this by anchoring — reading IDCODE first and matching
         * the independently-known 0x0120681B from the .fs preamble — after which
         * four opcodes returned four distinct correct replies. So 8001C810 is
         * 00039020 sampled one bit early (it sets bits 4/11/31, which are not
         * defined Gowin bits), and /256 buys a VALID READ, not a lucky phase.
         * See expE_swd_state_diff_2026-07-28.md §§ Experiment I, J.
         *
         * trailing_clocks: left at the stock-faithful 0. Gowin runs CRC-check /
         * DONE / wakeup on CCLK cycles after the last config byte and
         * rosenrot00's 2C23T loader clocks ~200 dummy bytes, so 256 was tried
         * on the bench 2026-07-27 — it did NOT produce DONE (status unchanged at
         * 00039020). Reverted rather than left as untested drift. Caveat: that
         * run was at /256 so the read was valid, but it predates the anchoring
         * discipline (Exp J, 2026-07-28), so it was never confirmed against a
         * known-correct IDCODE. Low-cost re-run, kept in the backlog. */
#if FPGA_STOCK_FIDELITY
        /* Experiment F (2026-07-28): close the KNOWN TRADEOFF above. Exp E
         * measured stock's SPI3 CTRL1 as 0x347 (BR=0, /2) at the CONFIG_ENABLE
         * instant against our 0x37f (BR=7, /256), so the config frame now runs
         * at stock's /2 — and we do NOT lose the readout, because probe_edit
         * takes the 0x41 STATUS read at /256 in its own CS frame afterwards.
         * That is the best of both: stock-faithful writes, valid reads. */
        .cmd_br         = 0,
        .probe_edit     = 1,
        /* Experiment G: optional RECONFIG_N pulse on the candidate pin BEFORE
         * the prelude (0/0 = no pulse = plain Exp F behaviour). */
        .reset_port     = FPGA_FIDELITY_RECONFIG_PORT,
        .reset_pin      = FPGA_FIDELITY_RECONFIG_PIN,
        .reset_low_ms   = 10,
#else
        .cmd_br         = 7,
#endif
        /* Experiment J (2026-07-28): anchored opcode-discrimination probe.
         * Off unless built with -DFPGA_IDCODE_PROBE=1 (`make guest-idcode`),
         * since it adds CS frames before the config attempt. */
        .probe_idcode   = FPGA_IDCODE_PROBE,
        .cfg_trace      = FPGA_CFG_TRACE_BUILD,
        /* Experiment S (2026-08-11): Gowin SSPI RELOAD (0x3C) before the
         * prelude. The knob and its send code (see [0a]) have existed since June
         * but were only ever reachable from the debug shell — which needs USB CDC
         * (never enumerated on this unit) or RTT (impossible while RDP is set).
         * So RELOAD has NEVER been run on a validated readout; it sits in the
         * re-run backlog for exactly that reason. `make guest-reload`. */
        .reload_3c      = FPGA_RELOAD_3C_BUILD,
    });
#endif

    /* Post-H2 stock boot bytes 1/2/6/7/8 are SPI3 trigger-queue items, not
     * USART frames. They are queued after spi3_acq_queue exists in
     * fpga_create_tasks(). */

    /*
     * PC4 post-H2 stock boundary, deliberately unresolved in open firmware.
     *
     * Stock V1.2.0 at 0x08026E2E..0x08026E8A has just queued SPI3 triggers
     * 1/2/6/7/8,
     * enables/configures GPIOC.4, then reads DAT_2000010f / ms[0x17].  The
     * STATE_STRUCTURE note identifies that byte as scope trigger_run_mode.  PC4
     * is set only when the byte equals 2; otherwise stock clears PC4.
     * That makes PC4 a post-H2 scope-state boundary, not DMM ms[0x02]/ms[0x03],
     * not an H2 ACK/apply signal, and not a low-DCV correction.  Leave it
     * alone until a stock .data default, trace, or
     * measured multi-mode effect proves what the open firmware should drive.
     */

    /* ---------------------------------------------------------------
     * Step 8: Analog frontend + Meter IC activation
     * Stock firmware configures PB9 and PA6 as outputs during init
     * (discovered in master_init Phase 1 decompilation).
     * These pins may control the analog MUX or meter IC enable.
     * PC11 = meter analog MUX (from mode_switch decompilation).
     * --------------------------------------------------------------- */

    /* ---------------------------------------------------------------
     * Step 9: Analog frontend relay/gain control.
     *
     * The stock mux writer bodies are recovered as FUN_080018A4
     * (PC12/PE4/PE5/PE6) and FUN_08001A58 (PA15/PA10/PB10/PB11).
     * Configure the hardware pins here, then apply the same
     * fpga_meter_plan table used by runtime mode transitions. This keeps boot
     * DCV from becoming a second handwritten frontend state.
     * --------------------------------------------------------------- */
    gpio_cfg.gpio_mode = GPIO_MODE_OUTPUT;
    gpio_cfg.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
    gpio_cfg.gpio_drive_strength = GPIO_DRIVE_STRENGTH_STRONGER;

    /* Port C/E relay pins and PC11 meter analog MUX enable. */
    gpio_cfg.gpio_pins = GPIO_PINS_12;
    gpio_init(GPIOC, &gpio_cfg);
    gpio_cfg.gpio_pins = GPIO_PINS_4 | GPIO_PINS_5 | GPIO_PINS_6;
    gpio_init(GPIOE, &gpio_cfg);
    gpio_cfg.gpio_pins = GPIO_PINS_11;
    gpio_init(GPIOC, &gpio_cfg);

    /*
     * PB9 = onboard buzzer (TMR4_CH4 PWM; issue #25) — configured as a plain
     * output held LOW here = buzzer silent; a future beep driver should take
     * it over as TMR4 CH4. PA6: stock init configures it as an output but no
     * stock BOP/BCR level write has been recovered.  Keep it low rather
     * than applying the old bench-inferred high level. PB11 is configured only
     * after SPI3/H2, then driven by the same mux projection as runtime DMM
     * transitions before the meter activation command block.
     */
    gpio_cfg.gpio_pins = GPIO_PINS_9;
    gpio_init(GPIOB, &gpio_cfg);
    gpio_cfg.gpio_pins = GPIO_PINS_6;
    gpio_init(GPIOA, &gpio_cfg);

    /* Gain resistor / FPGA active-mode pins from gpio_mux_porta_portb. */
    gpio_cfg.gpio_pins = GPIO_PINS_15 | GPIO_PINS_10;
    gpio_init(GPIOA, &gpio_cfg);
    gpio_cfg.gpio_pins = GPIO_PINS_10 | GPIO_PINS_11;
    gpio_init(GPIOB, &gpio_cfg);

    fpga_set_meter_frontend_for_submode(0);

    systick_delay_ms(50);  /* Let relays settle */

    /* Meter activation: cmd_hi=0x05 routes to meter IC subsystem!
     * Stock firmware TX queue items: 0x0508, 0x0509, 0x0507, 0x0514.
     * This was discovered by tracing direct TX queue writes in the binary. */
#if !FPGA_USART_SILENT_SCOPE
    /* All UNOBEYED (00 00 header): 0x0A is the SoC's Capacitance selector and
     * 0x14 is Auto -- obeyed at boot they would pick a function before the
     * UI does. The block stays as traffic because that is what it always was. */
    usart2_send_cmd_ex(0x05, 0x08, false);  /* "configure" -- a display word */
    systick_delay_ms(10);
    usart2_send_cmd_ex(0x05, 0x09, false);  /* "start" -- a display word */
    systick_delay_ms(10);

    /* Stock PC7 command tail: high -> 0x07, low -> 0x0A. */
    if (GPIOC->idt & (1U << 7)) {
        usart2_send_cmd_ex(0x05, 0x07, false);
    } else {
        usart2_send_cmd_ex(0x05, 0x0A, false);
    }
    systick_delay_ms(10);

    usart2_send_cmd_ex(0x05, 0x14, false);  /* Auto */
    systick_delay_ms(50);

    /*
     * Do not replay the FUN_0800B908 `0x1A..0x1E` meter-basic bank as raw
     * USART words here. Stock queues those one-byte selectors through
     * 0x20002D6C; the recovered raw FPGA/DVOM path is the separate 0x20002D74
     * halfword queue used by 0x05xx materializers such as 0x0508, 0x0509, and
     * 0x0514. Sending zero-parameter 0x1A..0x1E UART frames during DMM boot
     * was a guessed bridge from scope command families, not a stock-proven
     * DMM range/calibration step.
     */
#endif  /* !FPGA_USART_SILENT_SCOPE — keep the wire quiet for the config test */

    /* ---------------------------------------------------------------
     * Step 10: Post-init SPI3 probe
     * --------------------------------------------------------------- */
    systick_delay_ms(100);  /* Give FPGA time to settle */

    /* Test 1: SPI peripheral probe */
    SPI3_CS_ASSERT();
    fpga.init_hs[11] = spi3_xfer(0xFF);  /* Post-init probe byte */
    SPI3_CS_DEASSERT();
    fpga.diag_probe_valid = 1;           /* witness: this byte WAS measured.
                                          * The warm-handoff and bus-released
                                          * paths return before Step 10, and
                                          * 0x00 is a legal MISO byte, so the
                                          * shell cannot infer it from the
                                          * value. See usb_debug.c cmd_status. */

    systick_delay_ms(10);

    /* Bit-bang test removed: direct GPIO probing can disturb the live SPI3
     * path. GMUX forcing is not accepted as a DMM/H2 fix; stock/scopediag keep
     * SPI3_GMUX clear and live DMM evidence is still judged from actual frames. */

    fpga.initialized = true;
    fpga.acq_mode = FPGA_ACQ_NORMAL + 1;  /* Default to normal scope mode */
}

/* ═══════════════════════════════════════════════════════════════════
 * Task Creation
 * ═══════════════════════════════════════════════════════════════════ */

QueueHandle_t fpga_create_tasks(void)
{
    /* Only create FPGA tasks if init succeeded.
     * If fpga_init() failed or was skipped, the rest of the
     * firmware still works — just no scope/meter data. */
    if (!fpga.initialized) {
        return NULL;
    }

    /* Create queues */
    usart_tx_queue = xQueueCreate(10, sizeof(uint32_t));
    spi3_acq_queue = xQueueCreate(15, sizeof(uint8_t));
    meter_rx_queue = xQueueCreate(8, sizeof(fpga_meter_rx_event_t));

    /* P0.2 frame staging (see fpga_acq_frames_commit). Heap, not BSS — the
     * boot-stack headroom over BSS is ~2 KB (flash_fs.c has the same note).
     * A failed alloc falls back to the pre-2026-08-20 in-place writes. */
    acq_stage_ch1 = (uint8_t *)pvPortMalloc(FPGA_ADC_BUF_SIZE);
    acq_stage_ch2 = (uint8_t *)pvPortMalloc(FPGA_ADC_BUF_SIZE);
    if (acq_stage_ch1 == NULL || acq_stage_ch2 == NULL) {
        if (acq_stage_ch1) { vPortFree(acq_stage_ch1); }
        if (acq_stage_ch2) { vPortFree(acq_stage_ch2); }
        acq_stage_ch1 = acq_stage_ch2 = NULL;
    } else {
        memset(acq_stage_ch1, 128, FPGA_ADC_BUF_SIZE);   /* mid-scale */
        memset(acq_stage_ch2, 128, FPGA_ADC_BUF_SIZE);
    }

#if FPGA_BUS_RELEASED_BOOT
    /* Bus-released boot: create NO auto-tasks — the MCU has handed SPI3 to an
     * external master and must not drive the bus or send USART traffic. */
    (void)tx_task_handle; (void)rx_task_handle; (void)acq_task_handle;
#elif FPGA_WARM_HANDOFF_TEST
    /* Warm-handoff test: ONE task — the PC0-gated read-only loop speaking
     * the real 0x04/0x05 protocol (fpga_warmtest_acq_task above). No
     * dvom_TX/dvom_RX/meter_poll: USART2 is dark (FPGA_USART_SILENT_SCOPE is
     * paired by the Makefile target) and nothing may re-posture the FPGA out
     * of the scope mode stock left it in. */
    xTaskCreate(fpga_warmtest_acq_task, "fpga", 256, NULL, 3, &acq_task_handle);
    /* The meter tasks ARE created here now (2026-08-17). The comment above used
     * to say USART2 is dark in these builds and nothing may re-posture the FPGA
     * — the first half is no longer true by choice (PC11 + UEN now follow the UI
     * mode) and the second is respected because every one of these tasks is
     * gated on current_mode == MODE_MULTIMETER, so scope mode still sees a quiet
     * wire. Without them PC11 high produces an audible relay click and a frozen
     * DMM screen: nothing polls, nothing decodes. */
    xTaskCreate(fpga_usart_tx_task,    "dvom_TX",   64,  NULL, 2, &tx_task_handle);
    xTaskCreate(fpga_usart_rx_task,    "dvom_RX",   128, NULL, 3, &rx_task_handle);
    /* 192, not 64: function changes (fpga_set_meter_mode) now run here. */
    xTaskCreate(fpga_meter_poll_task,  "meter_poll", 192, NULL, 2, &meter_poll_handle);
#elif FPGA_USART_SILENT_SCOPE
    /* USART-silent scope test: create NO USART/meter tasks (dvom_TX/dvom_RX/
     * meter_poll) — they are the ongoing PA2/PA3 traffic we're eliminating — and
     * no acquisition task (it would compete on the SPI3 bus). Drive `fpga reinit`
     * + `spi3 xfer` from the debug shell on a quiet wire. */
    (void)tx_task_handle; (void)rx_task_handle; (void)acq_task_handle;
#else
    /* Create tasks (stack sizes and priorities match stock firmware) */
    xTaskCreate(fpga_usart_tx_task,    "dvom_TX",   64,  NULL, 2, &tx_task_handle);
    xTaskCreate(fpga_usart_rx_task,    "dvom_RX",   128, NULL, 3, &rx_task_handle);
    xTaskCreate(fpga_acquisition_task, "fpga",      256, NULL, 3, &acq_task_handle);
    xTaskCreate(fpga_meter_poll_task,  "meter_poll", 192, NULL, 2, &meter_poll_handle);
    xTaskCreate(fpga_meter_adc_sampler_task, "mtr_wave", 64, NULL, 2, NULL);
#endif

    fpga_enqueue_stock_post_h2_spi3_boot_triggers();

    return spi3_acq_queue;
}

/* ═══════════════════════════════════════════════════════════════════
 * Public API
 * ═══════════════════════════════════════════════════════════════════ */

BaseType_t fpga_send_cmd(uint8_t cmd_high, uint8_t cmd_low)
{
    if (!fpga.initialized) return pdFALSE;

    /* Use interrupt-driven TX via the dvom_TX task queue.
     * Non-blocking send — don't stall the calling task.
     * The scheduler-state check matters (audit 2026-08-20, P0.5): main()
     * enters the boot mode (fpga_set_meter_mode / fpga_enter_scope_mode)
     * AFTER fpga_create_tasks() but BEFORE vTaskStartScheduler(), so the
     * queue exists with no consumer running — a long mode-entry sequence
     * silently overflowed the depth-10 queue and truncated mid-sequence.
     * Pre-scheduler, send polled instead (safe: the ISR TX engine cannot be
     * mid-frame before the scheduler starts). fpga_timed_send_cmd() has
     * always carried this same guard. */
    if (usart_tx_queue != NULL &&
        xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        uint32_t item = ((uint32_t)cmd_high << 8) | cmd_low | FPGA_TX_OBEY_BIT;
        return xQueueSend(usart_tx_queue, &item, 0);  /* non-blocking */
    }
    /* Fallback to polled if queue not created yet / scheduler not started */
    usart2_send_cmd(cmd_high, cmd_low);
    return pdTRUE;
}

BaseType_t fpga_send_cmd_unobeyed(uint8_t cmd_high, uint8_t cmd_low)
{
    if (usart_tx_queue != NULL &&
        xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        uint32_t item = ((uint32_t)cmd_high << 8) | cmd_low;  /* OBEY clear */
        return xQueueSend(usart_tx_queue, &item, 0);
    }
    return pdFALSE;  /* best-effort; never block the caller */
}

BaseType_t fpga_send_cmd_keepalive(uint8_t cmd_high, uint8_t cmd_low)
{
    return fpga_send_cmd_unobeyed(cmd_high, cmd_low);
}

bool fpga_usart_tx_task_exists(void)
{
    return tx_task_handle != NULL;
}

void fpga_send_cmd_direct(uint8_t cmd_high, uint8_t cmd_low)
{
    /* Straight to the polled byte pump — no queue, so nothing can swallow it
     * on a build that never creates dvom_TX. */
    usart2_send_cmd(cmd_high, cmd_low);
}

BaseType_t fpga_trigger_acquisition(uint8_t mode)
{
    if (spi3_acq_queue == NULL) return pdFALSE;
    return xQueueSend(spi3_acq_queue, &mode, 0);
}

BaseType_t fpga_trigger_scope_read(void)
{
    BaseType_t ok;

    if (spi3_acq_queue == NULL) return pdFALSE;

    if (fpga.acq_mode == (FPGA_ACQ_DUAL + 1)) {
        /* Stock firmware queues two back-to-back reads for the bulk/dual
         * acquisition path. Keep the first half explicit so the second
         * transfer has fresh data to consume. */
        ok = xQueueSend(spi3_acq_queue, &(uint8_t){FPGA_ACQ_NORMAL + 1}, 0);
        if (ok != pdTRUE) return ok;
        return xQueueSend(spi3_acq_queue, &(uint8_t){FPGA_ACQ_DUAL + 1}, 0);
    }

    return xQueueSend(spi3_acq_queue, (const void *)&fpga.acq_mode, 0);
}

bool fpga_data_ready(void)
{
    return data_ready;
}

const volatile uint8_t *fpga_get_ch1_buf(void)
{
    return fpga.initialized ? fpga.ch1_buf : NULL;
}

const volatile uint8_t *fpga_get_ch2_buf(void)
{
    return fpga.initialized ? fpga.ch2_buf : NULL;
}

void fpga_set_active(bool active)
{
    if (active) {
        GPIOB->scr = PB11_MASK;   /* PB11 HIGH */
    } else {
        GPIOB->clr = PB11_MASK;   /* PB11 LOW */
    }
    fpga.spi3_active = active;
}

/* ═══════════════════════════════════════════════════════════════════
 * SPI3 bus release — hand the bus to an external SSPI master (ESP32)
 * ═══════════════════════════════════════════════════════════════════
 *
 * EXPERIMENTAL — UNTESTED ON HARDWARE (2026-06-14). See the experimental/
 * esp32-bringup branch README (tools/esp32_sspi_bringup/).
 *
 * Purpose: make the MCU let go of the SPI3 lines (PB3 SCK, PB5 MOSI, PB6 CS)
 * so an external 3.3 V SPI master soldered to the back-side SPI3 test pads
 * (maksidze's #18 pad map) can drive the Gowin SSPI config interface itself —
 * at a controlled slow clock — WITHOUT bus contention, and without the
 * build → flash → pinhole-reset loop. The MCU keeps the board alive (PC9
 * power hold is untouched) and stages the FPGA enables, then yields the bus.
 *
 * Why this lets the ESP32 win the bus:
 *   - SPI3 is point-to-point (one master). Two masters driving SCK/MOSI/CS at
 *     once = contention = garbage. So we MUST tri-state our driven lines.
 *   - PB4 (MISO) is FPGA→MCU; it's already an input — the ESP32 also only
 *     reads it, so no contention there. Left as-is.
 *   - PB3 (SCK) and PB5 (MOSI) were AF push-pull outputs; PB6 (CS) was a GPIO
 *     output. All three become floating inputs (true Hi-Z) here.
 *
 * Staging held for the FPGA (not on the ESP32's 4 pads, so the MCU owns them):
 *   - PC6 = HIGH  (FPGA SPI enable)
 *   - PB11 = HIGH (FPGA active mode)
 *
 * The acquisition task checks fpga.bus_released and stays off the bus while
 * this is set (see fpga_acquisition_task). Re-flash to undo (no un-release
 * command on purpose — the bench operator power-cycles or reflashes). */
void fpga_bus_release(void)
{
    gpio_init_type gpio_cfg;

    /* Latch the flag first so the acq task bails before re-touching SPI3. */
    fpga.bus_released = true;
    fpga.spi3_active = false;

    /* Disable the SPI3 peripheral so it stops driving SCK/MOSI. */
    FPGA_SPI->ctrl1 &= ~(1u << 6);   /* SPE = 0 */

    /* Tri-state the MCU-driven SPI3 lines: PB3 (SCK), PB5 (MOSI), PB6 (CS).
     * Floating input = Hi-Z, so the ESP32 owns these nets. */
    gpio_default_para_init(&gpio_cfg);
    gpio_cfg.gpio_mode = GPIO_MODE_INPUT;
    gpio_cfg.gpio_pull = GPIO_PULL_NONE;
    gpio_cfg.gpio_pins = GPIO_PINS_3 | GPIO_PINS_5 | GPIO_PINS_6;
    gpio_init(GPIOB, &gpio_cfg);

    /* PB4 (MISO) is already a floating input — leave it; both we and the
     * ESP32 only ever read it, the FPGA drives it. */

    /* Stage the FPGA enables the MCU still owns (not on the ESP32 pads). */
    gpio_default_para_init(&gpio_cfg);
    gpio_cfg.gpio_mode = GPIO_MODE_OUTPUT;
    gpio_cfg.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
    gpio_cfg.gpio_drive_strength = GPIO_DRIVE_STRENGTH_STRONGER;
    gpio_cfg.gpio_pins = GPIO_PINS_11;          /* PB11 = active mode */
    gpio_init(GPIOB, &gpio_cfg);
    GPIOB->scr = PB11_MASK;                      /* PB11 HIGH */

    gpio_cfg.gpio_pins = GPIO_PINS_6;            /* PC6 = SPI enable */
    gpio_init(GPIOC, &gpio_cfg);
    GPIOC->scr = PC6_MASK;                       /* PC6 HIGH */
}

/* Re-acquire the SPI3 bus the MCU released in fpga_bus_release() — a faithful
 * mirror of the fpga_init() SPI3 pin+peripheral block (fpga.c ~4740-4966), so a
 * guest-bringup boot (config port left pristine, no acq flooding, CDC alive) can
 * hand the bus back and let `fpga reinit` drive the failing hardware-SPI prelude
 * on demand for an LA capture (H7). No-op if the bus was never released. */
void fpga_spi3_bus_reacquire(void)
{
    gpio_init_type gpio_cfg;
    gpio_default_para_init(&gpio_cfg);

    crm_periph_clock_enable(CRM_SPI3_PERIPH_CLOCK, TRUE);

    /* PB3 = SPI3_SCK: AF push-pull, 10MHz slew (matches stock, H6). */
    gpio_cfg.gpio_pins = GPIO_PINS_3;
    gpio_cfg.gpio_mode = GPIO_MODE_MUX;
    gpio_cfg.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
    gpio_cfg.gpio_drive_strength = GPIO_DRIVE_STRENGTH_STRONGER;
    gpio_init(GPIOB, &gpio_cfg);

    /* PB4 = SPI3_MISO: input PULL-UP — stock's defined idle level (Exp E), so an
     * undriven line reads a clean 0xFF instead of floating noise on the capture. */
    gpio_cfg.gpio_pins = GPIO_PINS_4;
    gpio_cfg.gpio_mode = GPIO_MODE_INPUT;
    gpio_cfg.gpio_pull = GPIO_PULL_UP;
    gpio_init(GPIOB, &gpio_cfg);
    gpio_cfg.gpio_pull = GPIO_PULL_NONE;   /* restore shared struct default */

    /* PB5 = SPI3_MOSI: AF push-pull. */
    gpio_cfg.gpio_pins = GPIO_PINS_5;
    gpio_cfg.gpio_mode = GPIO_MODE_MUX;
    gpio_cfg.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
    gpio_cfg.gpio_drive_strength = GPIO_DRIVE_STRENGTH_STRONGER;
    gpio_init(GPIOB, &gpio_cfg);

    /* PB6 = SPI3_CS: GPIO output push-pull, idle HIGH. */
    gpio_cfg.gpio_pins = GPIO_PINS_6;
    gpio_cfg.gpio_mode = GPIO_MODE_OUTPUT;
    gpio_cfg.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
    gpio_cfg.gpio_drive_strength = GPIO_DRIVE_STRENGTH_STRONGER;
    gpio_init(GPIOB, &gpio_cfg);
    SPI3_CS_DEASSERT();

    /* PC6 = FPGA SPI enable HIGH (bus_release already staged it, re-assert). */
    gpio_cfg.gpio_pins = GPIO_PINS_6;
    gpio_cfg.gpio_mode = GPIO_MODE_OUTPUT;
    gpio_cfg.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
    gpio_cfg.gpio_drive_strength = GPIO_DRIVE_STRENGTH_STRONGER;
    gpio_init(GPIOC, &gpio_cfg);
    GPIOC->scr = PC6_MASK;

    /* SPI3 CTRL1/CTRL2/SPE — identical to fpga_init (mode 3, master, /2, SW CS). */
    FPGA_SPI->ctrl1 = (1 << 0) | (1 << 1) | (1 << 2) | (1 << 8) | (1 << 9);
    FPGA_SPI->ctrl2 = 0x03;
    FPGA_SPI->ctrl1 |= (1 << 6);   /* SPE = 1 */

    fpga.bus_released = false;
    fpga.spi3_active  = true;
}

/* EXP-37 (2026-08-26) — LA edge-capture rig. Emits the SAME logical CONFIG_ENABLE
 * frame (CS-high dummy 0x00, CS-low 0x15 0x00) N times over AF hardware-SPI3 at
 * /256, then a gap, then N times over GPIO bit-bang at ~470kHz. Same pins, same
 * rate, same frame — drive type (AF vs GPIO push-pull) is the ONLY variable.
 * Arm sigrok (D0=SCK/D1=MISO/D2=MOSI/D3=CS) and diff the two bursts.
 *
 * NOTE: this fires ISOLATED 0x15 frames — no 05/12 prelude — so it does NOT
 * configure anything; it exists purely to photograph the SCK/MOSI/CS waveform of
 * a 0x15 frame under each drive. `reps` frames per group, ~2ms apart; 60ms gap
 * between the AF and GPIO bursts as a marker.
 *
 * Bit-bang half only exists under FPGA_CONFIG_B (BB_* pin masks, bb_cmd16), so
 * the rig is built only for those images — `make guest-bringup-bb`. */
#if FPGA_CONFIG_B
void fpga_edgecap_15(uint8_t reps)
{
    gpio_init_type gpio_cfg;
    gpio_default_para_init(&gpio_cfg);
    if (reps == 0) reps = 16;

    if (fpga.bus_released) fpga_spi3_bus_reacquire();

    /* --- Group 1: AF-driven 0x15 frames at /256 (~470kHz, decodable) --- */
    spi3_set_br(7);
    for (uint8_t i = 0; i < reps; i++) {
        (void)spi3_xfer(0x00);          /* CS-HIGH dummy (mirrors bb_cmd16) */
        SPI3_CS_ASSERT();
        (void)spi3_xfer(0x15);
        (void)spi3_xfer(0x00);
        SPI3_CS_DEASSERT();
        fpga_scope_delay_ms(2);
    }

    fpga_scope_delay_ms(60);            /* gap marker between the two bursts */

    /* --- Switch PB3(SCK)/PB5(MOSI)/PB6(CS) to GPIO push-pull, PB4 floating in,
     *     mode-3 idle (SCK/CS high, MOSI low) — exactly the bit-bang posture. */
    FPGA_SPI->ctrl1 &= ~(1u << 6);      /* SPE off: peripheral releases the pins */
    GPIOB->scr = BB_SCK | BB_CS;
    GPIOB->clr = BB_MOSI;
    gpio_cfg.gpio_pins = BB_SCK | BB_MOSI | BB_CS;
    gpio_cfg.gpio_mode = GPIO_MODE_OUTPUT;
    gpio_cfg.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
    gpio_cfg.gpio_drive_strength = GPIO_DRIVE_STRENGTH_STRONGER;
    gpio_init(GPIOB, &gpio_cfg);
    gpio_cfg.gpio_pins = BB_MISO;
    gpio_cfg.gpio_mode = GPIO_MODE_INPUT;
    gpio_cfg.gpio_pull = GPIO_PULL_NONE;
    gpio_init(GPIOB, &gpio_cfg);

    /* --- Group 2: GPIO bit-bang 0x15 frames (rate = FPGA_BB_HALF_DELAY) --- */
    for (uint8_t i = 0; i < reps; i++) {
        bb_cmd16(0x15, 0x00);           /* CS-HIGH dummy + CS↓ 15 00 CS↑ */
        fpga_scope_delay_ms(2);
    }

    /* Restore AF bus so later shell commands work. */
    fpga_spi3_bus_reacquire();
}
#endif /* FPGA_CONFIG_B */

void fpga_scope_reinit(void)
{
#if FPGA_WARM_HANDOFF_TEST
    /* Warm-handoff: never re-posture the FPGA (relays, PC11, USART scope
     * sequence) and never clear data_ready — the stock-armed state IS the
     * experiment. */
    return;
#endif
    const scope_state_t *ss;

    if (!fpga.initialized) return;

    ss = scope_state_get();

    /* Reset data_ready so display shows demo waveform until real data arrives */
    data_ready = false;

    /* Exit meter posture explicitly before sending scope-side commands. */
    GPIOC->clr = (1U << 11);  /* PC11 LOW — meter MUX off */
    GPIOB->scr = PB11_MASK;   /* PB11 HIGH — FPGA active */

    fpga_set_scope_frontend_ranges(ss);
    fpga_scope_delay_ms(10);
    fpga_send_scope_sequence(ss);
}

void fpga_request_scope_reinit(void)
{
    scope_reinit_pending = true;
}

bool fpga_service_requests(void)
{
    extern volatile device_mode_t current_mode;

    if (!scope_reinit_pending || !fpga.initialized) return false;
    if (current_mode != MODE_OSCILLOSCOPE) return false;

    scope_reinit_pending = false;
    fpga_scope_reinit();
    return true;
}

void fpga_enter_scope_mode(void)
{
#if FPGA_WARM_HANDOFF_TEST
    /* Warm-handoff: main() calls this PRE-SCHEDULER, where the timed-send
     * fallback would transmit ~20 polled USART2 frames (incl. FPGA_CMD_RESET)
     * straight onto the wire — the exact perturbation this build exists to
     * avoid. The FPGA is already in scope mode; do nothing. */
    return;
#endif
    if (!fpga.initialized) return;

    fpga_stock_diag_seed_base2();
    fpga_scope_reinit();

    /* NOTE: Do NOT fire acquisition triggers here. The scope USART commands
     * take a few hundred milliseconds, and the display task already waits
     * before kicking the first acquisition. */
}

/* The GEN jack is the MCU's own DAC2 (dac_output.c) and needs nothing from the
 * FPGA or the scope's relays. Only the meter input is switched off. */
void fpga_enter_siggen_mode(void)
{
#if FPGA_WARM_HANDOFF_TEST
    return;                     /* leave the running scope as it is */
#endif
    if (!fpga.initialized) return;
    GPIOC->clr = (1U << 11);    /* PC11 LOW: meter MUX off */
}

/*
 * THE SoC RESTARTS ON EVERY TRANSITION, AND IT IS DEAF WHILE IT BOOTS.
 *
 * Measured on unit #2 with the AA 55 header live (2026-09-13, EXP-205):
 * fpga_meter_reset_transport() drops PC11, and the meter SoC comes back in its
 * power-on Auto state -- the frame after a transition is the boot-time "Auto"
 * text again, whatever function had been selected before. Then the selector
 * sent 20 ms later is swallowed: `AA 55 05 0B` left the wire (tx_control
 * history) and no echo ever came back, while not one data frame arrived
 * during the whole sequence (transition history data=558..558). The same word
 * typed by hand a second later was echoed at once and switched the function.
 *
 * So the transition waits for the SoC to speak before it commands it, and it
 * does not take the selector on trust: it re-sends until the echo confirms it.
 * The wait feeds unobeyed keepalive traffic, since a silent wire is the other
 * documented way to get no frames (EXP-26). Numbers are exported for
 * `meter hdr`, so the wake time and the retry count are measurements, not
 * assumptions.
 */
#define FPGA_METER_SOC_WAKE_TIMEOUT_MS   3000u  /* measured wake 1380 ms; one
                                                   * boot->meter entry missed 1500 */
#define FPGA_METER_SOC_WAKE_SETTLE_MS     200u
#define FPGA_METER_SOC_WAKE_POLL_MS        10u
#define FPGA_METER_SELECTOR_ECHO_WAIT_MS  300u
#define FPGA_METER_SELECTOR_TRIES           5u

static void fpga_meter_wait_for_soc(uint16_t frame_before)
{
    uint32_t waited = 0;
    uint32_t since_keepalive = 0;

    fpga.meter_soc_wake_ms = 0xFFFFu;  /* timeout until proven otherwise */
    while (waited < FPGA_METER_SOC_WAKE_TIMEOUT_MS) {
        if (fpga.frame_count != frame_before) {
            fpga.meter_soc_wake_ms = (uint16_t)waited;
            break;
        }
        if (waited + FPGA_METER_SOC_WAKE_POLL_MS >= FPGA_METER_SOC_WAKE_TIMEOUT_MS) {
            fpga.meter_soc_wake_timeouts++;
        }
        if (since_keepalive >= 250u) {
            (void)fpga_send_cmd_unobeyed(0x05, FPGA_CMD_METER_START);
            since_keepalive = 0;
        }
        fpga_scope_delay_ms(FPGA_METER_SOC_WAKE_POLL_MS);
        waited += FPGA_METER_SOC_WAKE_POLL_MS;
        since_keepalive += FPGA_METER_SOC_WAKE_POLL_MS;
    }
    fpga_scope_delay_ms(FPGA_METER_SOC_WAKE_SETTLE_MS);
}

/* Send the selector OBEYED and wait for its echo; retry a bounded number of
 * times. Leaves the outcome in fpga.meter_selector_attempts / _confirmed. */
static void fpga_send_selector_confirmed(uint16_t word, uint32_t settle_ms)
{
    fpga.meter_selector_attempts = 0;
    fpga.meter_selector_confirmed = 0;
    for (uint8_t attempt = 0; attempt < FPGA_METER_SELECTOR_TRIES; attempt++) {
        uint16_t echo_before = fpga.rx_echo_valid_count;
        uint32_t waited = 0;

        fpga.meter_selector_attempts++;
        fpga_wire_send_word(word, 0);
        while (waited < FPGA_METER_SELECTOR_ECHO_WAIT_MS) {
            if (fpga.rx_echo_valid_count != echo_before) {
                fpga.meter_selector_confirmed = 1;
                break;
            }
            fpga_scope_delay_ms(FPGA_METER_SOC_WAKE_POLL_MS);
            waited += FPGA_METER_SOC_WAKE_POLL_MS;
        }
        if (fpga.meter_selector_confirmed) break;
    }
    if (!fpga.meter_selector_confirmed) {
        fpga.meter_selector_unconfirmed_total++;
    }
    fpga_scope_delay_ms(settle_ms);
}

/* Helper: send the stock PC7-gated command tail (shared by meter modes). */
static void fpga_timed_send_probe_detect(uint32_t delay_ms)
{
    fpga_timed_send_cmd(0x05, fpga_probe_cmd_byte(), delay_ms);
}

static void fpga_send_meter_mode_sequence(uint8_t submode)
{
    fpga_meter_transition_plan_t plan =
        fpga_meter_transition_plan_for_submode(submode);
    uint16_t probe_word = (uint16_t)(0x0500U | fpga_probe_cmd_byte());

    if (!fpga_meter_submode_is_valid(submode)) {
        fpga.meter_mode_sequence_count++;
        fpga.meter_mode_sequence_submode = submode;
        fpga.meter_mode_config_word = 0;
        fpga.meter_mode_selector_word = FPGA_METER_INVALID_SELECTOR_WORD;
        fpga.meter_mode_apply_word = 0;
        fpga.meter_mode_probe_word = 0;
        fpga.meter_mode_start_word = 0;
        return;
    }

    fpga.meter_mode_sequence_count++;
    fpga.meter_mode_sequence_submode = submode;
    fpga.meter_mode_config_word = 0;
    fpga.meter_mode_selector_word = plan.selector_word;
    fpga.meter_mode_apply_word = plan.apply_word;  /* always 0 now, see plan */
    fpga.meter_mode_probe_word = plan.has_probe_detect ? probe_word : 0;
    fpga.meter_mode_start_word = plan.start_word;
    /*
     * USART2 selector/start sequence.
     * Stock evidence proves raw meter command words in the 0x05xx family and
     * 10-tick command pacing. The guarded basic materializers are 0x0508
     * (0x080033CA), 0x0509 (0x08003BA4), and 0x0514 (0x08005B7A); selector and
     * apply words are separate digital state-machine evidence. This does not
     * prove that every local submode owns a unique physical selector. The
     * optional apply word mirrors recovered family-switch words (ACV, DCA,
     * continuity, diode). The fixed settle/discard constants are conservative
     * local policy and are reported in debug output instead of being hidden as
     * stock fact.
     */
    if (plan.has_command_bank_prefix) {
        fpga_timed_send_cmd(0x00, plan.command_bank_first, plan.settle_ms);
        fpga_timed_send_cmd(0x00, plan.command_bank_second, plan.settle_ms);
    }
    if (plan.has_config_word) {
        fpga.meter_mode_config_word = plan.config_word;
        fpga_timed_send_cmd((uint8_t)(plan.config_word >> 8),
                            (uint8_t)(plan.config_word & 0x00FFU),
                            plan.settle_ms);
    }
    /*
     * THE ONE OBEYED WORD of a transition. Everything around it (bank prefix,
     * 0x0508, the probe tail, 0x0509) keeps the 00 00 header it always had:
     * the probe tail's low branch is 0x0A, which is the SoC's Capacitance
     * selector, and 0x0509 puts the SoC's display into a state that is not a
     * measurement. Obeyed, either would undo the selector a few ms later.
     */
    fpga_send_selector_confirmed(plan.selector_word, plan.settle_ms);
    if (plan.has_probe_detect) {
        fpga_timed_send_probe_detect(10);
    }
    fpga_timed_send_cmd((uint8_t)(plan.start_word >> 8),
                        (uint8_t)(plan.start_word & 0x00FFU),
                        plan.settle_ms);
}

static void fpga_apply_meter_transition(uint8_t submode, bool wake_preamble)
{
    fpga_meter_transition_plan_t plan =
        fpga_meter_transition_plan_for_submode(submode);
    fpga_meter_mux_gpio_state_t planned_mux;
    uint16_t planned_gpio;
    uint16_t actual_gpio;
    uint16_t tx_before;
    uint16_t frame_before;

    meter_transition_busy = true;

    meter_data_invalidate(submode);
    if (!fpga_meter_submode_is_valid(submode)) {
        meter_transition_busy = false;
        return;
    }

    /*
     * Single production DMM transition path.
     *
     * Stock evidence proves pause/drain/resume transport shape, selector/apply
     * 0x05xx words, probe/start tail, and saved-state mux writer bodies. Exact
     * settle/discard counts and the runtime analog range writer remain open,
     * so both normal mode switches and reinit use the same conservative local
     * ordering here instead of carrying two handwritten sequences that can
     * diverge around the missing evidence boundary.
     */
    fpga_meter_reset_transport();
    if (wake_preamble) {
        fpga_send_meter_wake_preamble();
    }
    (void)fpga_meter_mux_gpio_state_for_submode(submode, &planned_mux);
    planned_gpio = fpga_meter_mux_gpio_mask_from_state(&planned_mux);
    tx_before = fpga.tx_count;
    frame_before = fpga.frame_count;
    fpga_set_meter_frontend_for_submode(submode);
    actual_gpio = fpga_meter_mux_gpio_mask_live();
    fpga_scope_delay_ms(plan.settle_ms);
    fpga_meter_wait_for_soc(frame_before);
    fpga_send_meter_mode_sequence(submode);
    fpga_record_meter_transition_snapshot(submode, &plan, planned_gpio,
                                          actual_gpio, tx_before, frame_before);
    fpga_arm_meter_first_rx_latch(submode, &plan, planned_gpio, actual_gpio);
    fpga_meter_discard_next_frames(plan.discard_frames);
    meter_transition_busy = false;
}

void fpga_set_meter_mode(uint8_t submode)
{
#if FPGA_WARM_HANDOFF_TEST && !FPGA_METER_SUBMODES
    /* Warm-handoff: meter mode would re-posture PC11/relays and queue USART
     * frames — leave the FPGA in the scope mode stock armed. Not applicable to
     * a cold-configured build; see FPGA_METER_SUBMODES. */
    (void)submode;
    return;
#endif
    if (!fpga.initialized) return;

    fpga_apply_meter_transition(submode, false);
}

void fpga_meter_reinit(uint8_t submode)
{
#if FPGA_WARM_HANDOFF_TEST && !FPGA_METER_SUBMODES
    (void)submode;
    return;
#endif
    if (!fpga.initialized) return;
    fpga_apply_meter_transition(submode, true);
}

void fpga_scope_wake(void)
{
#if FPGA_WARM_HANDOFF_TEST
    return;
#endif
    if (!fpga.initialized) return;

    fpga_send_meter_wake_preamble();
    fpga_scope_delay_ms(10);
    fpga_scope_reinit();
}

void fpga_send_raw_frame(const uint8_t *frame)
{
    fpga_record_tx_frame(frame);
    usart2_send_frame(frame);
}

uint32_t fpga_cfg_status_word(void)
{
    return ((uint32_t)fpga.cfg_status_reg[0] << 24) |
           ((uint32_t)fpga.cfg_status_reg[1] << 16) |
           ((uint32_t)fpga.cfg_status_reg[2] << 8)  |
            (uint32_t)fpga.cfg_status_reg[3];
}

bool fpga_opphase_trusted(void)
{
    return acq_opphase_trusted(fpga.probe_close_read, fpga.probe_id_bit_close,
                               fpga_cfg_status_word());
}
