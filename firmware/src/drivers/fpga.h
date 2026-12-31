/*
 * OpenScope 2C53T - FPGA Communication Driver
 *
 * Dual-channel interface to the Gowin GW1N-UV2 FPGA:
 *   - USART2 (9600 baud): Command/control channel (PA2=TX, PA3=RX)
 *   - SPI3   (60MHz):     Bulk ADC data channel (PB3/4/5, PB6=CS)
 *
 * Control pins:
 *   - PC6:  FPGA SPI enable (must be HIGH for SPI3 to work)
 *   - PB11: FPGA active mode (must be HIGH during acquisition)
 *
 * Based on RE analysis of stock firmware:
 *   - reverse_engineering/analysis_v120/FPGA_TASK_ANALYSIS.md
 *   - reverse_engineering/analysis_v120/FPGA_BOOT_SEQUENCE.md
 */

#ifndef FPGA_H
#define FPGA_H

#include <stdint.h>
#include <stdbool.h>
#include "fpga_meter_plan.h"
#include "FreeRTOS.h"
#include "queue.h"

/* ═══════════════════════════════════════════════════════════════════
 * ADC Buffer Sizes
 * ═══════════════════════════════════════════════════════════════════ */

#define FPGA_ADC_BUF_SIZE     1024   /* Normal mode: 512 sample pairs */
#define FPGA_ROLL_BUF_SIZE    300    /* Roll mode: circular buffer */

/* ═══════════════════════════════════════════════════════════════════
 * USART Protocol Constants
 * ═══════════════════════════════════════════════════════════════════ */

#define FPGA_USART_BAUD       9600
#define FPGA_TX_FRAME_SIZE    10
#define FPGA_TX_FRAME_HISTORY 16
#define FPGA_RX_FRAME_SIZE    12
#define FPGA_RX_FRAME_HISTORY 8
#define FPGA_RX_RAW_HISTORY   32
#define FPGA_METER_TRANSITION_HISTORY 4
#define FPGA_POST_H2_TRIGGER_HISTORY 5
#define FPGA_POST_H2_RX_HISTORY 8

/* RX frame headers */
#define FPGA_RX_DATA_HDR_0    0x5A   /* Data frame: 0x5A 0xA5 */
#define FPGA_RX_DATA_HDR_1    0xA5
#define FPGA_RX_ECHO_HDR_0    0xAA   /* Echo frame: 0xAA 0x55 */
#define FPGA_RX_ECHO_HDR_1    0x55
#define FPGA_RX_ECHO_FRAME_SIZE 10

/* ═══════════════════════════════════════════════════════════════════
 * FPGA Command Codes (USART TX)
 * ═══════════════════════════════════════════════════════════════════ */

/* Bytes 1/2/6/7/8 are stock post-H2 SPI3 trigger bytes, not USART commands. */

/* Runtime commands */
#define FPGA_CMD_RESET        0x00
#define FPGA_CMD_SCOPE_CH     0x01   /* Scope channel config */
#define FPGA_CMD_METER_START  0x09   /* Legacy name. Obeyed, 0x0509 puts the SoC's
                                      * display into a non-measurement state ("EF");
                                      * sent unobeyed it is keepalive traffic. */
#define FPGA_CMD_METER_NOPROBE 0x0A  /* Legacy name for the "PC7-low tail". 0x050A is
                                      * the SoC's CAPACITANCE selector (issue #15);
                                      * never send it obeyed outside a transition. */

/* Scope configuration commands (case 0 of mode init dispatcher FUN_0800b908).
 * Sent as a sequence when entering oscilloscope mode: 0x0B-0x11.
 * Each dispatches through the FPGA command table to a config writer that
 * encodes channel coupling/BW, voltage range, trigger, and timebase. */
#define FPGA_CMD_SCOPE_CFG_0B 0x0B   /* Scope config: CH1 coupling/range */
#define FPGA_CMD_SCOPE_CFG_0C 0x0C   /* Scope config: CH2 coupling/range */
#define FPGA_CMD_SCOPE_CFG_0D 0x0D   /* Scope config: trigger threshold */
#define FPGA_CMD_SCOPE_CFG_0E 0x0E   /* Scope config: trigger mode/edge */
#define FPGA_CMD_SCOPE_CFG_0F 0x0F   /* Scope config: timebase prescaler */
#define FPGA_CMD_SCOPE_CFG_10 0x10   /* Scope config: timebase period */
#define FPGA_CMD_SCOPE_CFG_11 0x11   /* Scope config: timebase mode */

/* Legacy "meter variant" names. Measured (issue #15): these are function
 * selectors of the meter SoC, not variant setup. The canonical per-submode
 * table is stock_meter_word_low_for_submode[] in fpga_meter_plan.c. */
#define FPGA_CMD_METER_VAR_12 0x12   /* Temperature */
#define FPGA_CMD_METER_VAR_13 0x13   /* LIVE (NCV screen; frame is the text "L1uE") */
#define FPGA_CMD_METER_VAR_14 0x14   /* Auto -- the SoC's own autorange-everything */

/* Scope channel command family 0x1A..0x1E. Stock scope xrefs use these as
 * channel gain/offset/coupling commands. The DMM boot dispatcher also queues
 * the same byte values through 0x20002D6C, but that is a byte-dispatch surface,
 * not the raw 0x20002D74 DVOM wire queue. That proves command sequencing only;
 * it is not a recovered DMM range-selector, low-DCV calibration source, or
 * runtime ms[0x02]/ms[0x03] mux writer. */
#define FPGA_CMD_CH1_GAIN     0x1A   /* CH1 gain / stock command-bank byte */
#define FPGA_CMD_CH1_OFFSET   0x1B   /* CH1 offset / stock command-bank byte */
#define FPGA_CMD_CH2_GAIN     0x1C   /* CH2 gain / stock command-bank byte */
#define FPGA_CMD_CH2_OFFSET   0x1D   /* CH2 offset / stock command-bank byte */
#define FPGA_CMD_COUPLING     0x1E   /* Coupling/BW / stock command-bank byte */

/* Frequency counter (system_mode 4) */
#define FPGA_CMD_FREQ_CFG     0x1F   /* Freq counter config */
#define FPGA_CMD_FREQ_20      0x20   /* Freq counter param */
#define FPGA_CMD_FREQ_21      0x21   /* Freq counter param */

/* Continuity/Diode (system_mode 8) */
#define FPGA_CMD_CONT_DIODE   0x2C   /* Continuity/diode mode */

/* ═══════════════════════════════════════════════════════════════════
 * SPI3 Acquisition Modes (trigger_byte - 1)
 * ═══════════════════════════════════════════════════════════════════ */

typedef enum {
    FPGA_ACQ_FAST_TB     = 0,  /* Fast timebase config only */
    FPGA_ACQ_ROLL        = 1,  /* Roll mode (circular buffer, 300 samples) */
    FPGA_ACQ_NORMAL      = 2,  /* Normal scope (1024 bytes, interleaved) */
    FPGA_ACQ_DUAL        = 3,  /* Dual channel (2048 bytes, split) */
    FPGA_ACQ_EXTENDED    = 4,  /* Extended command only */
    FPGA_ACQ_METER_ADC   = 5,  /* Meter ADC read */
    FPGA_ACQ_SIGGEN      = 6,  /* Signal gen feedback */
    FPGA_ACQ_STATUS      = 7,  /* Status/pre-acquisition command exchange */
    FPGA_ACQ_CALIBRATE   = 8,  /* Calibration readback */
} fpga_acq_mode_t;

/*
 * Diagnostic-only DMM waveform sampler trigger.
 *
 * Stock V1.2.0 uses public trigger byte 6 for SPI3 case 5
 * (`trigger_byte - 1 == FPGA_ACQ_METER_ADC`) during the post-H2 queue block at
 * 0x08026DCE..0x08026E2A. Keep the debug sampler on a private byte so it cannot
 * steal stock trigger semantics.
 */
#define FPGA_ACQ_DIAG_METER_ADC_TRIGGER 0xF0u

/* ═══════════════════════════════════════════════════════════════════
 * Stock-State Bench Shadow
 * ═══════════════════════════════════════════════════════════════════ */

typedef struct {
    uint8_t visible_state;  /* Stock DAT_20001060 / 0xF68 */
    uint8_t phase;          /* Stock DAT_20001061 / 0xF69 */
    uint8_t substate;       /* Stock DAT_20001062 / 0xF6A */
    uint8_t flags;          /* Stock DAT_20001063 / 0xF6B */
    uint8_t e1a;            /* Staged-detail latch */
    uint8_t e1b;            /* Panel count / non-empty gate */
    uint8_t e1c;            /* Panel handoff byte */
    uint8_t e1d;            /* Panel selection index */
    uint8_t latch_355;      /* Preset-consume latch */
    uint8_t detail_bits[8]; /* Bench shadow for stock +0xE12..+0xE19 bitmap */
} fpga_stock_shadow_t;

/* ═══════════════════════════════════════════════════════════════════
 * FPGA State
 * ═══════════════════════════════════════════════════════════════════ */

/* ADC calibration constants (from stock firmware VFP registers) */
#define FPGA_ADC_OFFSET       (-28.0f)   /* s16: Hardware DC offset */
#define FPGA_ADC_MAX          255.0f     /* s24: Maximum clamp */
#define FPGA_ADC_MIN          0.0f       /* s26: Minimum clamp */

typedef struct {
    /* ADC sample buffers (written by acquisition task, read by display) */
    volatile uint8_t ch1_buf[FPGA_ADC_BUF_SIZE];
    volatile uint8_t ch2_buf[FPGA_ADC_BUF_SIZE];

    /* Roll mode circular buffers */
    volatile uint8_t roll_ch1[FPGA_ROLL_BUF_SIZE];
    volatile uint8_t roll_ch2[FPGA_ROLL_BUF_SIZE];
    volatile uint16_t roll_write_idx;
    volatile uint16_t roll_count;

    /* USART RX frame (latest complete frame from FPGA) */
    volatile uint8_t rx_frame[FPGA_RX_FRAME_SIZE];
    volatile bool    rx_frame_valid;

    /* USART TX frame buffer */
    volatile uint8_t tx_frame[FPGA_TX_FRAME_SIZE];
    volatile uint8_t tx_index;

    /* RX state machine */
    volatile uint8_t rx_buf[FPGA_RX_FRAME_SIZE];
    volatile uint8_t rx_index;

    /* Status */
    volatile bool    initialized;      /* Boot sequence complete */
    volatile bool    spi3_active;      /* SPI3 acquisition running */
    volatile bool    bus_released;     /* SPI3 bus handed to external SSPI
                                        * master (ESP32) via fpga_bus_release();
                                        * acq task stays off the bus while set */
    volatile uint16_t frame_count;     /* Data frame counter (0x5A 0xA5) */
    volatile uint8_t  channel_mask;  /* Last applied PC1/PC2 code: 1=CH1 2=CH2 3=BOTH */
    volatile uint16_t echo_count;     /* Echo frame counter (0xAA 0x55) */
    volatile uint16_t tx_count;       /* TX commands sent */
    volatile uint16_t rx_byte_count;  /* Raw RX bytes received */
    volatile uint16_t rx_sync_data_start_count; /* Saw 0x5A as RX frame byte 0 */
    volatile uint16_t rx_sync_echo_start_count; /* Saw 0xAA as RX frame byte 0 */
    volatile uint16_t rx_sync_data_header_count; /* Completed 0x5A 0xA5 header */
    volatile uint16_t rx_sync_echo_header_count; /* Completed 0xAA 0x55 header */
    volatile uint16_t rx_sync_bad_second_count; /* Header byte 1 rejected */
    volatile uint16_t rx_sync_stray_count;      /* Byte ignored while unsynced */
    volatile uint16_t rx_data_tx_busy_drop_count; /* Data frames dropped before TX byte pump completed */
    volatile uint16_t rx_echo_valid_count;      /* Echo frames passing stock byte[3]/byte[7] checks */
    volatile uint16_t rx_echo_bad_count;        /* Echo frames failing stock byte[3]/byte[7] checks */
    volatile uint8_t  rx_raw_history[FPGA_RX_RAW_HISTORY];
    volatile uint16_t rx_raw_history_tx_count[FPGA_RX_RAW_HISTORY];
    volatile uint8_t  rx_raw_history_tx_index[FPGA_RX_RAW_HISTORY];
    volatile uint8_t  rx_raw_history_rx_index[FPGA_RX_RAW_HISTORY];
    volatile uint8_t  rx_raw_history_head;
    volatile uint8_t  rx_raw_history_count;
    volatile uint16_t last_rx_frame_count; /* Data-frame count when latest frame arrived */
    volatile uint16_t last_rx_tx_count;    /* TX count visible at latest data-frame arrival */
    volatile uint16_t last_rx_echo_count;  /* Echo count visible at latest data-frame arrival */
    volatile uint16_t last_rx_mode_sequence_count; /* DMM selector sequence visible at RX arrival */
    volatile uint8_t  last_rx_mode_sequence_submode; /* DMM sequence submode visible at RX arrival */
    volatile uint8_t  last_rx_discard_remaining; /* Transition discard budget at RX arrival */
    volatile uint8_t  last_rx_transition_busy;   /* Meter transition gate state at RX arrival */
    volatile uint8_t  rx_frame_history[FPGA_RX_FRAME_HISTORY][FPGA_RX_FRAME_SIZE];
    volatile uint16_t rx_history_frame_count[FPGA_RX_FRAME_HISTORY];
    volatile uint16_t rx_history_tx_count[FPGA_RX_FRAME_HISTORY];
    volatile uint16_t rx_history_echo_count[FPGA_RX_FRAME_HISTORY];
    volatile uint16_t rx_history_sequence_count[FPGA_RX_FRAME_HISTORY];
    volatile uint8_t  rx_history_sequence_submode[FPGA_RX_FRAME_HISTORY];
    volatile uint8_t  rx_history_discard_remaining[FPGA_RX_FRAME_HISTORY];
    volatile uint8_t  rx_history_transition_busy[FPGA_RX_FRAME_HISTORY];
    volatile uint8_t  rx_frame_history_head;
    volatile uint8_t  rx_frame_history_count;
    volatile uint8_t  last_rx_echo_frame[FPGA_RX_ECHO_FRAME_SIZE];
    volatile uint8_t  tx_cmd_hi_history[16]; /* Last sent USART command high bytes */
    volatile uint8_t  tx_cmd_lo_history[16]; /* Last sent USART command low bytes */
    volatile uint8_t  tx_cmd_history_head;   /* Next history slot */
    volatile uint8_t  tx_cmd_history_count;  /* Valid history entries */
    volatile uint8_t  last_tx_frame[FPGA_TX_FRAME_SIZE]; /* Last full 10-byte USART frame sent */
    /* Low byte of the last frame sent with OBEY set — i.e. the last frame the
     * meter could actually have acted on. The echo validator MUST compare
     * against this and not last_tx_frame[3]: the 4 Hz unobeyed keepalive
     * overwrites last_tx_frame inside the ~250 ms window between a command and
     * its echo, which made good echoes fail validation (EXP-27). */
    volatile uint8_t  last_obeyed_tx_lo;
    volatile bool     last_obeyed_tx_valid;
    /* Last meter transition (EXP-205): ms from PC11 back up to the SoC's first
     * data frame (0xFFFF = timed out), selector sends until its echo, whether
     * it was confirmed, and how many transitions ended unconfirmed. */
    volatile uint16_t meter_soc_wake_ms;
    volatile uint8_t  meter_selector_attempts;
    volatile uint8_t  meter_selector_confirmed;
    volatile uint16_t meter_selector_unconfirmed_total;
    volatile uint16_t meter_soc_wake_timeouts;
    volatile uint8_t  tx_frame_history[FPGA_TX_FRAME_HISTORY][FPGA_TX_FRAME_SIZE];
    volatile uint16_t tx_frame_history_tx_count[FPGA_TX_FRAME_HISTORY];
    volatile uint8_t  tx_frame_history_head;
    volatile uint8_t  tx_frame_history_count;
    volatile uint8_t  tx_control_frame_history[FPGA_TX_FRAME_HISTORY][FPGA_TX_FRAME_SIZE];
    volatile uint16_t tx_control_frame_history_tx_count[FPGA_TX_FRAME_HISTORY];
    volatile uint8_t  tx_control_frame_history_head;
    volatile uint8_t  tx_control_frame_history_count;

    /* DMM mode-sequence diagnostics. Polling quickly overwrites tx_recent
     * with 0x0509, so keep the last explicit mode switch separately. */
    volatile uint16_t meter_mode_sequence_count;
    volatile uint8_t  meter_mode_sequence_submode;
    volatile uint16_t meter_mode_config_word;
    volatile uint16_t meter_mode_selector_word;
    volatile uint16_t meter_mode_apply_word;
    volatile uint16_t meter_mode_probe_word;
    volatile uint16_t meter_mode_start_word;
    volatile uint8_t  meter_transition_history_submode[FPGA_METER_TRANSITION_HISTORY];
    volatile uint16_t meter_transition_history_config[FPGA_METER_TRANSITION_HISTORY];
    volatile uint16_t meter_transition_history_selector[FPGA_METER_TRANSITION_HISTORY];
    volatile uint16_t meter_transition_history_apply[FPGA_METER_TRANSITION_HISTORY];
    volatile uint8_t  meter_transition_history_bank[FPGA_METER_TRANSITION_HISTORY];
    volatile uint8_t  meter_transition_history_bank_first[FPGA_METER_TRANSITION_HISTORY];
    volatile uint8_t  meter_transition_history_bank_second[FPGA_METER_TRANSITION_HISTORY];
    volatile uint16_t meter_transition_history_probe[FPGA_METER_TRANSITION_HISTORY];
    volatile uint16_t meter_transition_history_start[FPGA_METER_TRANSITION_HISTORY];
    volatile uint16_t meter_transition_history_sequence_count[FPGA_METER_TRANSITION_HISTORY];
    volatile uint16_t meter_transition_history_tx_before[FPGA_METER_TRANSITION_HISTORY];
    volatile uint16_t meter_transition_history_tx_after[FPGA_METER_TRANSITION_HISTORY];
    volatile uint16_t meter_transition_history_frame_before[FPGA_METER_TRANSITION_HISTORY];
    volatile uint16_t meter_transition_history_frame_after[FPGA_METER_TRANSITION_HISTORY];
    volatile uint16_t meter_transition_history_planned_gpio[FPGA_METER_TRANSITION_HISTORY];
    volatile uint16_t meter_transition_history_actual_gpio[FPGA_METER_TRANSITION_HISTORY];
    volatile uint8_t  meter_transition_history_head;
    volatile uint8_t  meter_transition_history_count;

    /* First producer frame after the latest DMM transition.
     *
     * This is a frozen diagnostic record for the low-DCV producer fault: it
     * captures the first stock-visible 12-byte DMM frame after the frontend and
     * USART sequence were applied. It must not feed decoder math, range
     * selection, or calibration decisions.
     */
    volatile uint8_t  meter_first_rx_after_transition_armed;
    volatile uint8_t  meter_first_rx_after_transition_valid;
    volatile uint8_t  meter_first_rx_after_transition_submode;
    volatile uint16_t meter_first_rx_after_transition_seq;
    volatile uint16_t meter_first_rx_after_transition_config;
    volatile uint16_t meter_first_rx_after_transition_selector;
    volatile uint16_t meter_first_rx_after_transition_apply;
    volatile uint16_t meter_first_rx_after_transition_probe;
    volatile uint16_t meter_first_rx_after_transition_start;
    volatile uint16_t meter_first_rx_after_transition_planned_gpio;
    volatile uint16_t meter_first_rx_after_transition_actual_gpio;
    volatile uint16_t meter_first_rx_after_transition_data;
    volatile uint16_t meter_first_rx_after_transition_tx;
    volatile uint16_t meter_first_rx_after_transition_echo;
    volatile uint8_t  meter_first_rx_after_transition_busy;
    volatile uint8_t  meter_first_rx_after_transition_discard;
    volatile uint8_t  meter_first_rx_after_transition_frame[FPGA_RX_FRAME_SIZE];
    volatile uint32_t meter_first_rx_after_transition_h2_bytes;
    volatile uint8_t  meter_first_rx_after_transition_h2_done;
    volatile uint8_t  meter_first_rx_after_transition_h2_post_run_count;
    volatile uint8_t  meter_first_rx_after_transition_h2_post_mask;

    /* Acquisition mode (set by mode switch, read by acq task) */
    volatile uint8_t acq_mode;         /* fpga_acq_mode_t */

    /* SPI3 acquisition diagnostics */
    volatile uint16_t spi3_ok_count;       /* Successful acquisitions */
    volatile uint16_t spi3_timeout_count;  /* Consecutive timeouts (resets on success) */
    volatile uint16_t spi3_total_timeouts; /* Lifetime timeout count */
    volatile uint16_t spi3_hw_timeouts;    /* Lifetime spi3_xfer poll expiries — each one
                                              means a returned byte was fabricated 0xFF,
                                              not bus data (audit 2026-08-20, P0.3) */
    volatile uint8_t  spi3_first_byte;     /* First byte from last probe */
    volatile bool     spi3_probing;        /* Currently attempting acquisition */

    /* Raw sample diagnostics (first 4 bytes of each channel, updated each read) */
    volatile uint8_t  diag_ch1_raw[4];     /* First 4 raw CH1 bytes (before cal) */
    volatile uint8_t  diag_ch2_raw[4];     /* First 4 raw CH2 bytes (before cal) */
    volatile uint8_t  diag_data_varies;    /* 1 if data varies within read, 0 if constant */

    /* REMOVED 2026-08-13: bb_idle / bb_cs / bb_byte / bb_marker.
     *
     * They held the results of an early manual-MISO bit-bang probe that was
     * deleted from fpga_init long ago ("Bit-bang test REMOVED — it was
     * disrupting the GMUX pin connection", fpga.c Step 10). Nothing has
     * written them since, but `status` kept printing them with their original
     * legend — including "cs=00" annotated as "0 = FPGA responds!". A reader
     * saw a confident zero for a probe that has not existed for months.
     * Structurally-unpopulated fields do not get to render as measurements;
     * with no writer left, the honest form is no field at all.
     * (Unrelated to fpga_bitbang_config_sequence(), which is live.) */

    /* Init handshake diagnostic (captured during fpga_init) */
    volatile uint8_t  init_hs[12];         /* Handshake response bytes (11 used + probe).
                                            * [0..10] written ONLY by
                                            * fpga_spi3_config_sequence(); [11] by
                                            * fpga_init Step 10 — see diag_probe_valid. */
    volatile uint8_t  diag_probe_valid;    /* 1 = init_hs[11] was actually measured.
                                            * fpga_init Step 10 is skipped by the
                                            * warm-handoff / bus-released early
                                            * returns, and 0x00 is a legal MISO byte,
                                            * so the shell needs a separate witness to
                                            * tell "read a zero" from "never read". */
    volatile uint32_t diag_remap5;         /* IOMUX remap5 (spi3_gmux) */
    volatile uint32_t diag_remap7;         /* IOMUX remap7 (swjtag_gmux) */
    volatile uint32_t diag_spi_ctrl1;      /* SPI3 CTRL1 after init */
    volatile uint32_t diag_spi_sts;        /* SPI3 STS after init */

    /* H2 SPI3 bitstream upload diagnostics. h2_bytes_sent/upload_done prove only
     * that local firmware streamed the stock 115638-byte table; the FPGA has no
     * recovered ACK/apply signal, so this is not proof the table was accepted,
     * applied, or a DMM calibration source. */
    volatile uint32_t h2_bytes_sent;       /* Bytes uploaded (should be 115638) */
    volatile uint8_t  h2_upload_done;      /* 1 = TX completed without error */
    volatile uint8_t  h2_close_status;     /* MISO byte after 0x3A close (stock: 0xF8) */
    volatile uint8_t  scope_status[4];     /* MISO from post-upload 0x03 read
                                            * (stock boot: 00 01 42 2E — issue-#18 capture)
                                            * ⚠ all-zeros on healthy armed boots too —
                                            * NOT an arm indicator (2026-08-14). */
    volatile uint8_t  acq_hdr_ch1[3];      /* 3 MISO header bytes of the last 0x04 read.
                                            * June-capture re-read (2026-08-14): stock's
                                            * b2==0x01 is a buffer-valid flag — set on
                                            * 143/174 CH1 windows, NEVER on CH2. */
    volatile uint8_t  acq_hdr_ch2[3];      /* Same for the last 0x05 read */
    volatile uint32_t pc0_last_tick;       /* tick of the last PC0 edge (EXP-50 latency) */
    volatile uint32_t pc0_last_cyc;        /* DWT cycle count at the last PC0 edge (EXP-52) */
    volatile uint32_t arm_read_cyc;        /* DWT cycle count at the start of the last 0x04 read */
    volatile int32_t  acq_last_rot;        /* rotation L applied to the last committed record, -1 = none */
    volatile uint32_t acq_last_lat_us;     /* arming read -> PC0 edge, microseconds, last cycle */
    volatile uint32_t acq_last_latency_ms; /* edge -> commit of the held record, last cycle */
    volatile uint32_t acq_poll_reads;      /* EXP-54: reads that found the rolling buffer (no strobe), total */
    volatile uint32_t acq_polls_last;      /* EXP-54: such reads before the last handover */
    volatile uint32_t acq_edge_kept;       /* edge filter: strobed records of the chosen edge */
    volatile uint32_t acq_edge_dropped;    /* edge filter: strobed records of the other edge, held (not shown) */
    volatile uint32_t acq_edge_unknown;    /* edge filter: not classifiable -> committed unfiltered */
    volatile uint32_t acq_edge_starved;    /* edge filter: other edge, shown as free-run (AUTO, nothing for a budget); not in dropped */
    volatile uint32_t acq_single_discards; /* SINGLE: first read after an arm, held from before it (2026-12-16) */
    volatile uint32_t acq_forced;          /* AUTO: whole records without a trigger (own design acq_force.h, stock's acq_seek.h) */
    volatile uint32_t acq_held_dropped;    /* handovers on the first read after a hold (STOP, SINGLE, mask): stale, not shown */
    volatile uint32_t pc0_edges;           /* PC0 (data-ready) falling edges via EXINT0.
                                            * One per fresh ready event — the instrument
                                            * for engine cycle rate per trigger regime,
                                            * and the pacing source for the acq task. */
    volatile uint8_t  cfg_status_reg[4];   /* Gowin STATUS_REGISTER (opcode 0x41),
                                            * big-endian as clocked. The authoritative
                                            * config status. Bits (openFPGALoader
                                            * gowin.cpp): 0=CRC_ERROR 1=BAD_COMMAND
                                            * 2=ID_VERIFY_FAILED 13=DONE_FINAL 15=READY
                                            * 16=POR. All-0xFF = FPGA not driving MISO
                                            * (never entered config-receive). Separates
                                            * wire-problem from config-entry problem.
                                            * See sibling_loader_config_diff.md. */
    volatile uint8_t  edit_mode_status[4]; /* STATUS (0x41) read at /256 IMMEDIATELY
                                            * after 0x15 CONFIG_ENABLE (probe_edit knob).
                                            * SYSTEM_EDIT_MODE is bit 7 of the ASSEMBLED
                                            * word = bit 7 of [3], not of [0]. NOTE: as of
                                            * Exp I (2026-07-28) this value is known to be
                                            * a phase-slice of a free-running MISO pattern,
                                            * NOT a register read. Kept for continuity. */

    /* ── Exp J: ANCHORED opcode-discrimination probe (2026-07-28) ──────────
     * The first measurement in this project with a known correct answer.
     * Exp I showed every prior status read was a phase-slice of the free-running
     * 0xC8100001 pattern the FPGA emits from its running NV design; with no
     * ground truth, a stable wrong number was indistinguishable from a right one.
     *
     * Each probe clocks 8 bytes (not 4) so a repeating 4-byte pattern is visible
     * as data rather than inferred. All reads at /256 — the only valid SSPI read
     * clock (fpga.c:1564). Populated only when opts.probe_idcode = 1. */
    volatile uint8_t  probe_idcode[8];     /* 0x11 READ_IDCODE, before the prelude */
    volatile uint8_t  probe_noop[8];       /* 0x00 no-op — the control */
    volatile uint8_t  probe_status[8];     /* 0x41 STATUS */
    volatile uint8_t  probe_user[8];       /* 0x13 USERCODE */
    volatile uint8_t  probe_idcode_post[8];/* 0x11 again, AFTER 0x15 CONFIG_ENABLE */
    volatile int8_t   probe_id_bit;        /* bit offset 0..32 where 0x0120681B was
                                            * found in probe_idcode, else -1. Searched
                                            * across ALL bit offsets deliberately: every
                                            * artifact this project has hit (garbage at
                                            * /2, floating MISO, SWD byte-rotation) shows
                                            * up as a phase shift, so an exact-match test
                                            * would report absent when it is merely
                                            * misaligned. */
    volatile int8_t   probe_id_bit_post;   /* same search over probe_idcode_post */
    volatile uint8_t  probe_all_same;      /* 1 = 0x11 and 0x00 returned identical bytes
                                            * => the FPGA is not decoding opcodes */
    volatile uint8_t  probe_repeats;       /* 1 = first 4 bytes == last 4 bytes of the
                                            * 0x11 read => free-running fixed pattern */

    /* ── Post-0x3A anchor (Exp L follow-up, 2026-07-28) ────────────────────
     * IDCODE read at /256 immediately BEFORE cfg_status_reg, in the same window,
     * so the post-upload status is only believed on a validated read path.
     * Unlike the other probe_* fields this runs on EVERY build, because an
     * unanchored cfg_status_reg is exactly the kind of reading this project has
     * repeatedly mistaken for a measurement.
     *
     * It is also a direct configured/not-configured test. Exp L: once stock has
     * configured the FPGA successfully, the SSPI config port CLOSES and 0x11
     * returns zeros — the port belongs to the user design from then on. So:
     *   probe_id_bit_close >= 0  => config port still OPEN after our full
     *                               115,638-byte upload and 0x3A close, i.e. we
     *                               are definitively NOT configured.
     *   probe_id_bit_close == -1 => the port stopped answering. Consistent with
     *                               configuration having completed — but NOT
     *                               proof of it, since a dead bus reads the same.
     *                               Corroborate with DONE and a live trace.
     * CORRECTED 2026-12-16 (review of #109): Exp L was STOCK's config. Ours can
     * set DONE_FINAL (STATUS 0x0003F460) and still leave the port answering:
     * unit #1 on every cold boot, my unit after a CDC flash reset. So an
     * answering IDCODE here means "not configured" only when DONE_FINAL is
     * clear too; see acq_opphase_trusted(). */
    volatile uint8_t  probe_idcode_close[8];
    volatile int8_t   probe_id_bit_close;

    /* ── Step-resolved config-status trace (2026-07-28) ────────────────────
     * The whole sequence measured one checkpoint at a time, each anchored on the
     * IDCODE so a reading is only kept if the read path proved itself first.
     * Captures sit at CS-frame BOUNDARIES only — never inside a frame, and never
     * between the 0x3B open and its data, which would break the upload frame.
     *
     *   0  pristine, before the 05 prelude
     *   1  after 05 00   (ERASE_SRAM)
     *   2  after 12 00   (INIT_ADDR)
     *   3  after 15 00   (CONFIG_ENABLE)
     *   4  after the full 115,638-byte upload, before 3A
     *   5  after 3A 00   (CONFIG_DISABLE / close)
     *
     * cfg_trace[i] is anchor-corrected. 0xFFFFFFFF means the anchor FAILED at
     * that checkpoint and the value is not to be believed — the same refusal the
     * SWD script makes, rather than storing a plausible-looking number.
     *
     * If all six are identical the part ignores every config command while still
     * answering reads, which localises the failure without further guessing. */
#define FPGA_CFG_TRACE_N 6
    volatile uint32_t cfg_trace[FPGA_CFG_TRACE_N];
    volatile int8_t   cfg_trace_anchor[FPGA_CFG_TRACE_N];

    /* ── RECONFIG_N candidate pin sweep (2026-07-28) ───────────────────────
     * Exp N showed no config command moves the STATUS register, which matches a
     * running GW1N refusing configuration until RECONFIG_N is pulsed. This
     * searches for that pin: for each candidate, pulse LOW->HIGH, send
     * CONFIG_ENABLE, and read the anchored STATUS. Anything other than the
     * baseline is a hit.
     *
     * Button-gated and run from the UI task, NOT from fpga_init: a bad pulse
     * during init would fail the boot, and three failed boots latch the
     * bootloader into SAFE MODE (seen twice on this unit already). Run from the
     * UI it is recoverable with a power-cycle, and repeatable without a reflash. */
    volatile uint8_t  sweep_state;      /* 0=idle 1=running 2=done */
    volatile uint8_t  sweep_tested;     /* candidates completed */
    volatile uint8_t  sweep_total;      /* candidates in the table */
    volatile uint8_t  sweep_hits;       /* count whose STATUS left the baseline */
    volatile uint8_t  sweep_anchor_fail;/* candidates whose IDCODE anchor failed —
                                         * NOT hits: an unvalidated read is discarded,
                                         * though a pin that CLOSES the config port
                                         * would also land here and is worth a look */
    volatile uint8_t  sweep_first_hit;  /* index into the candidate table, 0xFF = none */
    volatile uint32_t sweep_baseline;   /* anchored STATUS before the sweep */
    volatile uint32_t sweep_hit_status; /* anchored STATUS at the first hit */
    volatile uint8_t  sweep_hit_phase;  /* 0 = none, 1 = during the post-pulse
                                         * sampling window (the pulse ALONE did
                                         * something — a reconfiguration), 2 =
                                         * during the post-CONFIG_ENABLE window
                                         * (the pulse made 0x15 land). Exp O could
                                         * not distinguish these: it took a single
                                         * snapshot at a fixed +1ms and would have
                                         * missed a transient entirely. */

    /* Stock post-H2 SPI3 queue diagnostics. These counters prove only local
     * enqueue/execution of the stock trigger bytes; they are not FPGA ACK or
     * DMM calibration acceptance evidence. */
    volatile uint32_t h2_rx_00_count;
    volatile uint32_t h2_rx_ff_count;
    volatile uint32_t h2_rx_other_count;
    volatile uint8_t  h2_close_rx_len;
    volatile uint8_t  h2_close_rx[6];
    volatile uint8_t  post_h2_spi3_boot_enqueued;
    volatile uint8_t  post_h2_spi3_boot_run_count;
    volatile uint8_t  post_h2_spi3_boot_dropped;
    volatile uint8_t  post_h2_spi3_boot_mask;
    volatile uint8_t  post_h2_spi3_trigger[FPGA_POST_H2_TRIGGER_HISTORY];
    volatile uint8_t  post_h2_spi3_rx_len[FPGA_POST_H2_TRIGGER_HISTORY];
    volatile uint8_t  post_h2_spi3_rx[FPGA_POST_H2_TRIGGER_HISTORY][FPGA_POST_H2_RX_HISTORY];

    /* Experimental stock runtime shadow for scope-mode bench work.
     * These are NOT the original firmware RAM locations. They are a small
     * explicit mirror we can inspect and stage from the shell while testing
     * stock-like right-panel and packed-state flows. */
    volatile fpga_stock_shadow_t stock_shadow;

    /* The IDCODE-after-upload read (probe_id_bit_close) actually ran this
     * boot. probe_id_bit_close is preset to -1 before any read, so -1 alone
     * cannot tell "port closed" from "never checked" (the faithful bit-bang
     * variant skips the read). acq_opphase_trusted() needs both. Kept at the
     * end so no existing field moves. */
    volatile bool     probe_close_read;

} fpga_state_t;

/* Global FPGA state (defined in fpga.c) */
extern fpga_state_t fpga;

/* Tunable knobs for the SPI3 config handshake (prelude + bitstream upload +
 * close + scope-config). Exposed so the debug shell can sweep them live via
 * `fpga reinit` without reflashing — chasing why our upload activates the
 * FPGA slave but never reaches stock's configured state (0x3A close F8,
 * 0x03 status 00 01 42 2E). See SPI3_STOCK_BOOT_CAPTURE_ANALYSIS.md. */
typedef struct {
    uint32_t upload_br;       /* SPI3 baud divider for the 0x3B bulk phase (0=/2) */
    uint32_t prelude_gap_ms;  /* gap after each 05/12/15 prelude frame (stock ~100) */
    uint32_t post_close_ms;   /* delay after 0x3A close before scope-config (stock ~600) */
    uint8_t  arm_pb11;        /* 1 = drive PB11 HIGH before the handshake */
    /* Optional FPGA reset pulse BEFORE the handshake — the step rosenrot00's
     * working 2C23T loader does (RESET LOW 10ms → HIGH 1ms) that our 2C53T
     * sequence lacks. The 2C53T reset line is unknown (PC8 is our POWER btn),
     * so this is sweepable: reset_port 1..5 = A..E, 0 = no pulse. */
    uint8_t  reset_port;      /* 0=none, 1=A,2=B,3=C,4=D,5=E */
    uint8_t  reset_pin;       /* 0..15 */
    uint16_t reset_low_ms;    /* LOW duration (rosenrot uses 10) */
    /* Prelude framing sweep — how the 05/12/15 CONFIG_ENABLE prelude is split
     * across chip-select frames relative to the 0x3B upload. Our baseline
     * (mode 0) is wire-faithful to the stock capture; modes 1/2 are deviations
     * to test whether the FPGA needs a different framing to enter SSPI receive
     * mode. See SPI3_STOCK_BOOT_CAPTURE_ANALYSIS.md / issue #18. */
    uint8_t  prelude_frame_mode; /* 0=split (stock: 05|12|15|3B), 1=combined
                                  *   (05 12 15 in one CS frame, then 3B),
                                  *   2=merge (05|12|15+3B share one CS frame) */
    uint32_t pre_upload_gap_ms;  /* delay between the prelude and the 0x3B open
                                  *   (stock ~8us → 0; lets the FPGA digest
                                  *   CONFIG_ENABLE before data starts) */
    uint32_t cmd_br;             /* SPI3 baud divider for the COMMAND phase —
                                  *   prelude (05/12/15), 0x3A close, 0x03 status
                                  *   reads (0=/2 default). The SSPI read path is
                                  *   clock-limited: IDCODE reads as garbage at /2
                                  *   but clean at /256, so the close/status bytes
                                  *   we sample at /2 may be unreliable and the
                                  *   CONFIG_ENABLE prelude may not land. Sweep
                                  *   this to send + read the handshake slowly. */
    /* Strap-hold sweep (2026-06-13 whole-binary GPIO audit). Port-D pins that
     * stock drives on scope-mode entry but our firmware never touches — held
     * (NOT pulsed) through the ENTIRE handshake, matching stock. PD2 is the
     * prime suspect (asserted beside fpga_queue sends in the decompile; the old
     * RECONFIG pulse-test doesn't clear a HELD level). PD12/PD13 are driven in
     * the meter_state channel loop. See unmapped_mcu_fpga_pin_candidates.md §4a. */
    uint8_t  strap_pd2;       /* PD2:       0=untouched, 1=hold HIGH, 2=hold LOW */
    uint8_t  strap_pd1213;    /* PD12+PD13: 0=untouched, 1=hold HIGH, 2=hold LOW */
    /* Trailing clocks after the last bitstream byte, before 0x3A close. Gowin
     * runs the CRC-check / DONE / wakeup on CCLK cycles AFTER the final config
     * byte; our sequence sent ZERO. rosenrot00's working 2C23T SPI loader clocks
     * ~200 dummy 0x00 here (fpga.c:342-344). Sweepable: 0 (stock-faithful per the
     * capture) / 64 / 200 / 512. See sibling_loader_config_diff.md. */
    uint16_t trailing_clocks;
    /* DIAGNOSTIC knobs (default 0 = sequence byte-unchanged). */
    uint8_t  probe_edit;      /* 1 = after 0x15 CONFIG_ENABLE, read STATUS(0x41) at
                               *     /256 into fpga.edit_mode_status[] — does bit7
                               *     SYSTEM_EDIT_MODE engage? (the precise wall test) */
    uint8_t  reload_3c;       /* 1 = send Gowin RELOAD (0x3C) at /256 before the
                               *     prelude — software reconfig trigger; does it
                               *     clear GWVLD/FLASH_LOCK and let CONFIG_ENABLE land? */
    uint8_t  cfg_trace;       /* 1 = capture the anchored step-resolved status trace
                               *     at all six CS-frame boundaries (see cfg_trace[]).
                               *     Adds read frames between the prelude steps, so
                               *     keep it off for stock-faithful runs. Requires
                               *     prelude_frame_mode 0 (split) for steps 1-3. */
    uint8_t  probe_idcode;    /* 1 = Exp J anchored opcode-discrimination probe: read
                               *     0x11/0x00/0x41/0x13 at /256 (8 bytes each) BEFORE
                               *     the prelude, and 0x11 again after CONFIG_ENABLE.
                               *     Known answer: IDCODE = 0x0120681B. Adds CS frames
                               *     ahead of the config attempt, so keep it off for
                               *     stock-faithful runs. */
    uint8_t  prelude_reads;   /* Build A (2026-08-13): 1 = insert the maksidze/Stlkv
                               *     V0.4 "richer prelude" reads 0x11 IDCODE / 0x13
                               *     USERCODE / 0x41 STATUS at /256 in their own CS
                               *     frames BETWEEN 0x05 ERASE_SRAM and 0x12 INIT_ADDR
                               *     — i.e. immediately before CONFIG_ENABLE, the
                               *     position Stlkv's working cold-start loader uses.
                               *     Stores into probe_idcode/_user/_status and sets
                               *     probe_id_bit (the anchor). Requires
                               *     prelude_frame_mode 0 (split). See issue #18. */
    uint8_t  omit_05;         /* 1 = skip the 0x05 ERASE_SRAM frame entirely, so the
                               *     prelude is 0x12 INIT_ADDR → 0x15 CONFIG_ENABLE.
                               *
                               *     Breaks the confound in our own A/B (issue #18,
                               *     2026-08-13): the bit-bang loader that CONFIGURES
                               *     also omits 0x05, while the hardware-SPI loader
                               *     that FAILS sends it — so "bit-bang vs AF" and
                               *     "no-0x05 vs 0x05" have never been separated.
                               *     maksidze's /64 stock capture already proved slow
                               *     hardware SPI can configure a GW1N, so clock rate
                               *     is excluded and the prelude is the live suspect.
                               *     If this configures on the hardware-SPI path, the
                               *     answer is the prelude, not the bit-bang — and we
                               *     get a config path ~100x faster than bit-banging
                               *     115,638 bytes. Applies to all prelude_frame_modes. */
    uint8_t  single_br;       /* 1 = NEVER call spi3_set_br() during the config
                               *     transaction (prelude → upload → close), so SPE
                               *     is toggled ZERO times between fpga_init and the
                               *     0x3A close — exactly like stock, which sets BR
                               *     once at init and never touches it again. The
                               *     sequence runs at whatever divider the caller
                               *     already programmed (fpga_init leaves /2). Our
                               *     normal path toggles SPE via spi3_set_br() BEFORE
                               *     the prelude (fpga.c:4280) — a pre-0x15 glitch
                               *     stock never produces (EXP-34). Post-0x15
                               *     measurement reads (probe_edit, 0x41 STATUS) still
                               *     switch to /256; they are downstream of the wall
                               *     and cannot retro-cause it. */
} fpga_cfg_seq_opts_t;

/* Run the full SPI3 config handshake. Returns the 0x3A close status byte
 * (stock: 0xF8). Fills fpga.init_hs[], fpga.h2_close_status, fpga.scope_status[]. */
uint8_t fpga_spi3_config_sequence(const fpga_cfg_seq_opts_t *opt);

/* GPIO bit-bang SSPI config (2C23T-V0.4 transplant, FPGA_CONFIG_B). Owns
 * PB3/4/5/6 as GPIO for the handshake, then restores PB3/4/5 to SPI3 AF.
 * Returns cfg_status_reg[3]; populates fpga.cfg_status_reg[] (post-upload STATUS)
 * and fpga.probe_id_bit_close. Only defined under FPGA_CONFIG_B. */
uint8_t fpga_bitbang_config_sequence(void);

/* The post-upload STATUS (0x41) word, cfg_status_reg[] assembled MSB first. */
uint32_t fpga_cfg_status_word(void);

/* Whether the acquisition gate's opcode-phase term is in force this boot:
 * acq_opphase_trusted() (dsp/acq_gate.h) on the post-upload IDCODE and
 * STATUS reads. The acquisition task and the shell's status both ask here. */
bool fpga_opphase_trusted(void);

/* The FPGA is running another design than the one this build uploaded: it was
 * not powered off in between (acq_foreign_step()). No record is published
 * while true. Always false on a build with stock's bitstream. */
bool fpga_wrong_design(void);

/* ═══════════════════════════════════════════════════════════════════
 * API
 * ═══════════════════════════════════════════════════════════════════ */

/*
 * Initialize FPGA communication hardware:
 *   - USART2 at 9600 baud (PA2=TX, PA3=RX)
 *   - SPI3 Mode 3 (PB3=SCK, PB4=MISO, PB5=MOSI, PB6=CS)
 *   - Control pins (PC6=SPI enable, PB11=active mode)
 *   - AFIO remap to free PB3/4/5 from JTAG
 *   - Send boot command sequence to FPGA
 *   - Perform SPI3 handshake
 *
 * Must be called after clock init and before FreeRTOS scheduler start.
 * Requires CRM_GPIOA/B/C and CRM_IOMUX clocks already enabled.
 */
void fpga_init(void);

/*
 * Create FreeRTOS tasks for FPGA communication:
 *   - USART TX task (dvom_TX): formats and sends command frames
 *   - USART RX task (dvom_RX): processes received data frames
 *   - Acquisition task (fpga): SPI3 ADC data reads
 *
 * Returns the acquisition task queue handle for triggering reads.
 * Must be called after fpga_init() and before vTaskStartScheduler().
 */
QueueHandle_t fpga_create_tasks(void);

/*
 * Send a command to the FPGA via USART2 TX queue.
 * cmd_high: command high byte (usually 0x00 for single-byte commands)
 * cmd_low:  command low byte (the actual command code)
 *
 * Non-blocking: returns pdTRUE on success, pdFALSE if queue full.
 */
BaseType_t fpga_send_cmd(uint8_t cmd_high, uint8_t cmd_low);

/*
 * True when the dvom_TX drain task exists this boot.
 *
 * fpga_send_cmd() only ENQUEUES; the bytes reach PA2 when fpga_usart_tx_task
 * pops them. Several bench builds (FPGA_USART_SILENT_SCOPE, warm-handoff,
 * bus-released) deliberately create no such task, so the queue fills and
 * nothing is ever transmitted while every caller sees pdTRUE. Any diagnostic
 * that reports a send must consult this first — exp(02) on 2026-08-16 was
 * recorded VOID because it did not.
 */
bool fpga_usart_tx_task_exists(void);

/* Meter TX frame header (EXP-25, issue #15). Default true = AA 55, the header
 * the meter SoC requires (measured on two units). False = 00 00, the header
 * every measurement before 2026-09-12 was taken with; kept as the bench's
 * negative control (`meter hdr off`). */
/* usart_tx_queue item: bits 0-7 cmd_lo, 8-15 cmd_hi, bit 16 = OBEY.
 * OBEY set   means "a command to the meter SoC": AA 55 while the header is on.
 * OBEY clear means "send this frame with the 00 00 header the meter ignores".
 * That is not a hack — EXP-25 measured that the meter emits data frames in
 * response to USART TRAFFIC, not to commands it accepts (header off, zero
 * echoes, data still 6/s; transmit stopped, data 0/s). So the 4 Hz keepalive
 * only has to make noise, and it must NOT be obeyed, or every poll re-triggers
 * a measurement and autorange — audible as continuous relay clicking. */
#define FPGA_TX_OBEY_BIT  (1U << 16)

void fpga_meter_tx_header_set(bool aa55);
bool fpga_meter_tx_header_get(void);

/* Queue a frame UNOBEYED: 00 00 header regardless of the header setting. For
 * traffic that has always gone out 00 00 and must stay bit-identical now that
 * obeyed frames are real (legacy scope/siggen/config words, diagnostics that
 * replay stock's byte stream without meaning to switch the meter). */
BaseType_t fpga_send_cmd_unobeyed(uint8_t cmd_high, uint8_t cmd_low);

/* Keepalive send: solicits a data frame without being obeyed. */
BaseType_t fpga_send_cmd_keepalive(uint8_t cmd_high, uint8_t cmd_low);

/*
 * Send one 2-byte command frame with the POLLED byte-level path, bypassing
 * the TX queue and the drain task entirely. Blocking (10 bytes at 9600 baud
 * plus TDC wait, ~11 ms) and safe to call with no scheduler.
 *
 * Note this still requires USART2 to be ENABLED (CTRL1 UEN/TE) — on a silent
 * build see fpga_usart_scope_enable(true).
 */
void fpga_send_cmd_direct(uint8_t cmd_high, uint8_t cmd_low);

/*
 * Trigger an SPI3 acquisition cycle.
 * mode: acquisition mode byte (1-9, maps to fpga_acq_mode_t + 1)
 *
 * Call this from the input/housekeeping context to initiate a read.
 * For double-buffered operation, call twice back-to-back.
 */
BaseType_t fpga_trigger_acquisition(uint8_t mode);

/*
 * Trigger a scope acquisition using the current scope-mode policy.
 * For bulk/dual captures this may queue more than one low-level SPI3 mode.
 */
BaseType_t fpga_trigger_scope_read(void);

/*
 * Check if valid ADC data is available.
 * Returns true after at least one successful SPI3 acquisition.
 */
bool fpga_data_ready(void);

/*
 * Get pointers to the ADC sample buffers.
 * Returns NULL if FPGA not initialized.
 */
const volatile uint8_t *fpga_get_ch1_buf(void);
const volatile uint8_t *fpga_get_ch2_buf(void);

/* Frame generation for tear-checked reads of the ch1/ch2 buffers (audit
 * 2026-08-20, P0.2). Even = stable, odd = commit in progress. A consumer
 * that needs exact numbers (measurements, freq estimation) reads gen,
 * consumes, re-reads: unchanged-and-even means no commit landed mid-read.
 * The commit window is two 1 KB memcpys (~10 µs), so one retry almost
 * always suffices; bound the loop anyway. Stuck at 0 = staging alloc
 * failed and writes are in-place (pre-fix behavior). */
uint32_t fpga_acq_frame_generation(void);

extern volatile bool     fpga_meter_adc_sampler_enabled;
extern volatile bool     fpga_meter_adc_use_preacq;
extern volatile int16_t  fpga_meter_adc_selector_override;
extern volatile int16_t  fpga_meter_adc_preacq_override;
extern volatile int16_t  fpga_meter_probe_tail_override;
extern volatile uint32_t fpga_meter_adc_enqueue_attempts;
extern volatile uint32_t fpga_meter_adc_enqueue_success;
extern volatile uint32_t fpga_meter_adc_enqueue_drops;
extern volatile uint32_t fpga_meter_adc_samples;
extern volatile uint32_t fpga_meter_adc_ff_samples;
extern volatile uint32_t fpga_meter_adc_zero_samples;
extern volatile uint32_t fpga_meter_adc_transition_skips;
extern volatile uint32_t fpga_meter_adc_not_voltage_skips;
extern volatile uint32_t fpga_meter_adc_reset_generation;
extern volatile uint32_t fpga_meter_adc_last_reset_generation;
extern volatile uint8_t  fpga_meter_adc_last_preacq;
extern volatile uint8_t  fpga_meter_adc_last_preacq_rx;
extern volatile uint8_t  fpga_meter_adc_last_selector;
extern volatile uint8_t  fpga_meter_adc_last_sample;
extern volatile uint8_t  fpga_meter_adc_first_sample_after_reset;
extern volatile uint8_t  fpga_meter_adc_min_sample;
extern volatile uint8_t  fpga_meter_adc_max_sample;
extern volatile uint8_t  meter_frame_discard_count;
extern volatile uint32_t meter_transition_frame_skip_count;

void fpga_meter_adc_diag_reset(void);
bool fpga_meter_transition_busy(void);

/*
 * Set FPGA active mode (PB11).
 * Must be HIGH during oscilloscope/meter operation.
 */
void fpga_set_active(bool active);

/*
 * Release the SPI3 bus to an external SSPI master (ESP32) soldered to the
 * back-side SPI3 test pads. Tri-states PB3/PB5/PB6, keeps PC6/PB11 staged,
 * leaves PC9 power hold untouched. EXPERIMENTAL — see experimental/
 * esp32-bringup branch (tools/esp32_sspi_bringup/). Re-flash to undo.
 */
void fpga_bus_release(void);

/*
 * Re-acquire the SPI3 bus after fpga_bus_release() (H7, 2026-08-26).
 * Restores PB3(SCK)/PB5(MOSI) to SPI3 AF, PB4(MISO) to input pull-up (stock's
 * defined idle level), PB6(CS) to GPIO output HIGH, re-programs CTRL1/CTRL2/SPE,
 * stages PC6 HIGH, and clears fpga.bus_released. Lets a guest-bringup boot (which
 * leaves the FPGA config port pristine + CDC alive) hand the bus back to the MCU
 * so `fpga reinit` can drive the failing hardware-SPI prelude on demand.
 */
void fpga_spi3_bus_reacquire(void);

/* EXP-37: LA edge-capture. Emits `reps` (0 => 16) identical 0x15 CONFIG_ENABLE
 * frames over AF hardware-SPI3 (/256), a 60ms gap, then `reps` over GPIO bit-bang
 * — same pins/rate/frame, drive type the only variable. Isolated frames; does NOT
 * configure. Arm sigrok (D0=SCK/D1=MISO/D2=MOSI/D3=CS) before calling.
 * FPGA_CONFIG_B builds only — the bit-bang half is compiled out elsewhere. */
#if FPGA_CONFIG_B
void fpga_edgecap_15(uint8_t reps);
#endif

/*
 * Cooperative acquisition pause (Step 0b, bench plan 2026-08-14).
 *
 * Parks the continuous warm-handoff/coldtrace acquisition task BETWEEN CS
 * frames so a debug-shell probe can own the SPI3 bus. This is deliberately
 * NOT vTaskSuspend (which the config sequences use — they reset the engine
 * afterwards anyway): a suspend can land mid-1026-byte window, and a
 * half-clocked frame is the same desync class as the 30 ms cadence finding
 * (fpga.c FPGA_PROBE_CADENCE_MS note), which needed a true FPGA power cycle
 * to clear.
 *
 * fpga_acq_pause() returns true once the task acknowledges it is parked
 * (immediately true in builds without the continuous task); false on a ~1 s
 * timeout, in which case the bus is NOT safe to touch. Balance every pause
 * with fpga_acq_resume().
 */
bool fpga_acq_pause(void);
void fpga_acq_resume(void);

/* RECONFIG_N candidate pin sweep. Pulses each candidate LOW->HIGH, sends
 * CONFIG_ENABLE, and reads the anchored STATUS, looking for any pin that makes
 * the part respond. Restores every pin's original config as it goes.
 * Blocking, ~400ms. Call from a task, never from an ISR or from fpga_init.
 * Results land in fpga.sweep_*. Built only under FPGA_PIN_SWEEP_BUILD. */
void fpga_reconfig_pin_sweep(void);
const char *fpga_sweep_pin_name(uint8_t idx);

/*
 * Enter oscilloscope mode: send FPGA scope configuration commands
 * (0x00, 0x01, 0x0B-0x11) and fire initial SPI3 acquisition triggers.
 *
 * Call at boot (device starts in scope mode) and when switching
 * from meter/siggen back to oscilloscope.
 */
void fpga_enter_scope_mode(void);

/*
 * Re-apply the current oscilloscope configuration to the FPGA and
 * analog frontend. Safe to call from the USB debug shell while the
 * device is already in scope mode.
 */
void fpga_scope_reinit(void);

/* Bench gain-cal hook: apply scope frontend range <n> (0..VDIV_COUNT-1) with
 * DC coupling forced, for per-range gain characterisation from the shell. */
void fpga_scope_set_range_diag(uint8_t range_idx);
void fpga_scope_set_range_diag_ch(uint8_t ch, uint8_t range_idx);

/*
 * Queue a scope reinit to be serviced asynchronously from the display loop.
 * This is safe to invoke from the USB debug shell.
 */
void fpga_request_scope_reinit(void);

/*
 * Service deferred FPGA requests. Returns true if work was performed.
 * Call periodically from a non-USB task.
 */
bool fpga_service_requests(void);

/*
 * Enter signal generator mode: send FPGA siggen configuration commands
 * (0x02-0x06, 0x08) and switch analog MUX to route DAC output to BNC.
 *
 * Call when switching to signal generator mode.
 */
void fpga_enter_siggen_mode(void);

/*
 * Configure FPGA for a specific meter submode.
 * Sends the stock DMM raw UART word selected from the recovered
 * 0x080BB3FC meter-mode table, then re-arms measurement polling.
 *
 * Call when the meter submode changes (LEFT/RIGHT buttons).
 */
void fpga_set_meter_mode(uint8_t submode);

/*
 * Return the stock DMM raw-command selector that fpga_set_meter_mode() applies.
 * This is read-only debug metadata for USB harnesses and tests; it does not
 * touch GPIO or send FPGA commands.
 */
fpga_meter_selector_t fpga_meter_expected_selectors(uint8_t submode);

/*
 * Re-apply the known-good meter frontend baseline and meter command
 * sequence for the requested submode. Intended for live bench recovery
 * from the USB debug shell after scope experiments.
 */
void fpga_meter_reinit(uint8_t submode);

/*
 * Diagnostic-only DMM mux-arm override.
 *
 * Applies a recovered stock FUN_080018A4/FUN_08001A58 GPIO projection for
 * explicit ms[0x02]/ms[0x03] candidates and reports planned/actual GPIO masks.
 * This is for controlled live tracing of the unresolved low-DCV producer-frame
 * fault. It is not a production range selector and must not feed decoder math.
 */
bool fpga_debug_apply_meter_mux_arms(uint8_t portc_porte_mux,
                                     uint8_t porta_portb_mux,
                                     uint16_t *planned_gpio,
                                     uint16_t *actual_gpio);

/*
 * Diagnostic-only DMM boot-order replay.
 *
 * Applies the current submode frontend, then sends the stock boot/wake command
 * order 0x0508, 0x0509, 0x0507/0x050A, selector. This is a controlled
 * producer-path probe for the unresolved low-DCV frame fault, not a production
 * mode transition or a decoder correction.
 */
bool fpga_debug_send_meter_boot_order(uint8_t submode, uint32_t delay_ms,
                                      uint16_t *planned_gpio,
                                      uint16_t *actual_gpio);

/*
 * Diagnostic-only PC11 meter-MUX timing probe.
 *
 * Holds PC11 low while applying the planned submode mux projection, waits,
 * raises PC11, waits again, then sends the unchanged stock-like submode command
 * sequence. This probes analog gate timing around the producer-frame fault; it
 * must not become a decoder/multiplier or production range heuristic.
 */
bool fpga_debug_send_meter_pc11_timing(uint8_t submode,
                                       uint32_t low_ms,
                                       uint32_t high_ms,
                                       uint16_t *planned_gpio,
                                       uint16_t *actual_gpio);

/*
 * Send the stock-like meter wake preamble, then re-apply the current
 * scope configuration. Intended for testing whether the FPGA needs a
 * meter-side wakeup before it will accept scope commands.
 */
void fpga_scope_wake(void);

/*
 * Recompute the current scope acquisition mode block (0x20/0x21) from
 * live UI state and send it to the FPGA. Mirrors stock internal cmd 2.
 */
void fpga_scope_refresh_acq_mode(void);

/*
 * Recompute the current scope timebase block (0x26/0x27/0x28), update the
 * local acquisition policy, and queue the next SPI read. Mirrors stock
 * internal cmd 3 as closely as our current architecture allows.
 */
void fpga_scope_heartbeat(void);

/*
 * Send a raw 10-byte USART2 frame to the FPGA (bypasses queue).
 * Used by the USB debug shell for interactive protocol exploration.
 * frame must point to exactly 10 bytes.
 */
void fpga_send_raw_frame(const uint8_t *frame);

/*
 * Reset the stock-state bench shadow to a conservative base-scope posture.
 */
void fpga_stock_diag_reset(void);

/*
 * Override the entire stock-state bench shadow.
 */
void fpga_stock_diag_set(uint8_t visible_state,
                         uint8_t phase,
                         uint8_t substate,
                         uint8_t flags,
                         uint8_t e1a,
                         uint8_t e1b,
                         uint8_t e1c,
                         uint8_t e1d,
                         uint8_t latch_355);

/*
 * Seed common stock-like scope postures for bench experiments.
 */
void fpga_stock_diag_seed_base2(void);
void fpga_stock_diag_seed_state5(uint8_t e1b, uint8_t e1d);
void fpga_stock_diag_seed_state6(uint8_t e1b, uint8_t e1d);
void fpga_stock_diag_seed_preset(uint8_t visible_state,
                                 uint8_t phase,
                                 uint8_t substate,
                                 uint8_t flags,
                                 uint8_t latch_355);

/*
 * Drive the recovered right-panel / packed-preset families against the current
 * stock shadow. These are best-effort bench stand-ins for the stock event
 * owners, not claims of exact wire-level equivalence.
 */
void fpga_stock_diag_prev(void);
void fpga_stock_diag_next(void);
void fpga_stock_diag_select(void);
void fpga_stock_diag_toggle(void);
void fpga_stock_diag_commit(void);
void fpga_stock_diag_consume(void);
void fpga_stock_diag_bridge_fixed(void);
void fpga_stock_diag_bridge_dynamic(uint8_t bank_mode);

/*
 * Bench helpers for candidate final 16-bit wire words recovered from the
 * stock TX-word queue path.
 *
 * bank_mode:
 *   0 = CH1 candidate bank
 *   1 = CH2 candidate bank
 *   2 = CH1 + CH2 candidate banks
 */
/* fpga_wire_send_word() is OBEYED: with the AA 55 header on, a 0x05xx word
 * sent here switches the meter SoC's function (`fpga wire words`). The batch
 * replays -- fpga_wire_entry(), fpga_wire_scope_sequence() and the stock-diag
 * bridges -- send their words UNOBEYED: they probe the FPGA config-entry path
 * with stock's byte stream, and their bank words are eight live meter
 * selectors plus 0x0501 (Auto) and 0x0503 (unmeasured). Shell only. */
void fpga_wire_send_word(uint16_t word, uint32_t delay_ms);
void fpga_wire_entry(uint8_t bank_mode);
void fpga_wire_scope_sequence(uint8_t bank_mode);

/*
 * Re-enter the current clean-room scope bring-up path while preserving the
 * staged stock shadow. This is a conservative stand-in for the stock shared
 * bank-emitter re-entry used during scope-mode experiments.
 */
void fpga_stock_diag_reenter(void);

/* ── Acquisition re-arm (stock's handshake) ──────────────────────────────
 * Runtime toggle, so the A/B/A can run inside one boot with no reflash.
 * `fpga rearm on|off` in the debug shell; `fpga rate <idx>` sets the reg-0x01
 * value that the re-arm rewrites (0x08 = 5.00 MS/s, the config-time default).
 * See the block comment above acq_rearm_enable in fpga.c for why this exists
 * and what it is expected to fix. */
/* USART2 late bring-up — see the block comment in fpga.c. `fpga usart on`
 * enables it the way fpga_init would and reports CTRL1/BAUDR back so the
 * precondition is verified, not assumed. */
void     fpga_usart_scope_enable(bool on);
uint32_t fpga_usart_ctrl1(void);
uint32_t fpga_usart_baudr(void);

/* Per-mode GPIO posture — see the block comment in fpga.c. The channel mask
 * (1=CH1, 2=CH2, 3=BOTH) is a 2-bit code on PC1/PC2, NOT just SPI3 op 0x02;
 * leaving those pins floating routes CH1 into both converters. */
void    fpga_set_channel_mask(uint8_t mask);
/* Set PC1/PC2 from scope_state's channel enables: call after changing them. */
void    fpga_apply_channel_routing(void);
/* The routing as the pins read now, in words (not what was last written). */
const char *fpga_channel_routing_read(void);
void    fpga_set_meter_mux(bool enable);
extern volatile bool fpga_meter_needs_activation;

void    fpga_acq_rearm_set(bool on);
bool    fpga_acq_rearm_get(void);
/* Settle time after the re-arm write before the next read (EXP-40); 0 = none. */
void     fpga_acq_rearm_wait_set(uint16_t ms);
uint16_t fpga_acq_rearm_wait_get(void);
/* AUTO-mode edge-wait budget before the free-run fallback read (EXP-42); 0 = compiled default. */
void     fpga_acq_auto_wait_set(uint16_t ms);
uint16_t fpga_acq_auto_wait_get(void);

/* What the trigger is doing, for the top bar (F05). TRIGD: a triggered
 * record was committed within the last two FPGA cycles. WAIT: NORMAL with
 * none. AUTO: AUTO showing free-run records. ARMED / DONE: SINGLE before
 * and after its one record. STOP is the UI's (scope_state.running). */
typedef enum {
    FPGA_TRIG_ST_AUTO = 0,
    FPGA_TRIG_ST_TRIGD,
    FPGA_TRIG_ST_WAIT,
    FPGA_TRIG_ST_ARMED,
    FPGA_TRIG_ST_DONE,
} fpga_trig_state_t;
fpga_trig_state_t fpga_acq_trigger_state(void);
/* SINGLE: take one more record (OK on the scope, F32). Before 2026-12-16
 * only re-selecting the mode re-armed it. */
void fpga_acq_single_rearm(void);
/* Trigger source, reg 0x06: 0 = CH1, 1 = CH2. Parks the acquisition task
 * like fpga_apply_trigger_level(); false if it would not park (nothing
 * written). The getter is what is in force on the wire. */
bool    fpga_apply_trigger_source(uint8_t src);
/* Vertical position (#146): 0 V at record 128 + p on ch (0 CH1, 1 CH2),
 * p in ADC counts, SCOPE_VPOS_MIN..MAX (scope_zero.h). Moves the trigger
 * level's code with it when ch is the source. False = refused, unchanged. */
bool    fpga_apply_vpos(uint8_t ch, int p);
int     fpga_vpos_get(uint8_t ch);
uint8_t fpga_acq_trig_source_get(void);
/* Edge-select register 0x09 of our own bitstream (M66) as last written;
 * -1 on builds whose bitstream has none. */
int16_t fpga_acq_hw_edge_get(void);
/* Peak detect, our own bitstream only (M67, reg 0x0A bit 0): each pair of
 * samples is the min and max of every ADC sample in its interval. The setter
 * returns false on a build whose bitstream cannot do it. _active() is what the
 * FPGA was last told, not the request. */
bool    fpga_acq_peak_set(bool on);
/* The acquire mode: plain, peak detect, or averaging (M69, reg 0x0A bit 2: a
 * sample is the mean of 64 to 4096 ADC samples). Averaging runs in every view. */
typedef enum { FPGA_ACQ_PLAIN = 0, FPGA_ACQ_PEAK, FPGA_ACQ_AVERAGE, FPGA_ACQ_MODES } fpga_acquire_t;
bool            fpga_acq_mode_set(fpga_acquire_t m);   /* false: not with this bitstream */
fpga_acquire_t fpga_acq_mode_requested(void);
bool            fpga_acq_mode_possible(fpga_acquire_t m);   /* at the timebase in force */
fpga_acquire_t fpga_acq_mode_active(void);             /* what the FPGA was last told */
/* The fractions (dsp/avg_sample.h) that go with p, a pointer into the CH1 or
 * CH2 record, or NULL when the record in the buffers was not averaged. */
const volatile int8_t *fpga_acq_frac(const volatile uint8_t *p);
bool    fpga_acq_peak_active(void);
/* The request (it takes effect in the time view only: FFT and X-Y need evenly
 * spaced samples), whether this build can do it at all, and the format of the
 * record now in the CH1/CH2 buffers. Readouts must ask about the RECORD: a
 * paused screen keeps a peak record after the setting has changed. */
bool    fpga_acq_peak_requested(void);
bool    fpga_acq_peak_supported(void);
bool    fpga_acq_record_peak(void);
/* Index of the hardware trigger in a time-ordered record, or -1:
 * trig_edge_anchor(), except in peak detect, where it is 512 by construction
 * and a min/max record has no single crossing to search for. */
int     fpga_acq_trig_anchor(const volatile uint8_t *rec, bool rising);
/* The same for a trigger that may lie outside the record: false = none found,
 * else *idx, negative when the record starts after the trigger (M68). */
bool    fpga_acq_trig_index(const volatile uint8_t *rec, bool rising, int32_t *idx);
/* Trigger position, our own bitstream only (M68, reg 0x0B): whether this build
 * can record a trigger that is off the screen, and the samples from the trigger
 * to the end of the record the FPGA was last told (-1 = never). The position
 * itself is scope_state's (scope_trig_x()); the acquisition task applies it. */
bool    fpga_acq_pos_supported(void);
int32_t fpga_acq_pos_samples_after(void);

/* Stock's acquisition GATE: in AUTO, refuse to read without a data-ready
 * edge instead of free-running across the engine's write pointer (EXP-29
 * located the seam there). Default OFF, and meant to be used WITH the
 * re-arm above — see the block comment in fpga.c. */
void     fpga_acq_gate_set(bool on);
bool     fpga_acq_gate_get(void);
uint32_t fpga_acq_gate_skips(void);
/* Apply a timebase code (SPI reg 0x01) to the hardware and record it as the
 * value in force. This is the ONLY correct way to change the sample rate:
 * writing scope_state.timebase_idx alone relabels the axis without touching
 * the FPGA, which is exactly the divergence found on 2026-08-19.
 *
 * Returns false if the acquisition task would not park, in which case NOTHING
 * was written and the previous rate is still in force. */
bool    fpga_apply_timebase(uint8_t code);

/* Trigger sibling (EXP-41): write the digital trigger level, reg 0x08, from
 * the UI's -100..100 and record the code in force. Same park contract. */
bool    fpga_apply_trigger_level(int level);
uint8_t fpga_trigger_code_from_level(int level);
uint8_t fpga_acq_trig_code_get(void);
/* The same in 1/16 ADC codes (trig_level.h); stores it in scope_state too, but
 * only if it was written. Stock's FPGA design gets the nearest whole code. */
bool    fpga_apply_trigger_q4(int32_t q4);
int32_t fpga_acq_trig_q4_get(void);
bool    fpga_acq_fine_level(void);      /* levels between two codes mean something now */
bool    fpga_acq_auto_wait_is_override(void);
void     fpga_acq_pair_gap_set(uint16_t ms);
void     fpga_acq_post_edge_set(uint16_t ms);
uint16_t fpga_acq_post_edge_get(void);
bool     fpga_acq_post_edge_is_override(void);
/* EXP-50: delay from the PC0 edge to the read of the HELD record (committed),
 * derived fill + 30 ms; the arming read follows at fpga_acq_post_edge_get(). */
void     fpga_acq_poll_gap_set(uint16_t ms);   /* EXP-54: poll cadence, ms (0 -> 30) */
uint16_t fpga_acq_poll_gap_get(void);
/* EXP-72 handover log (heap, 128 entries; see fpga.c). */
#define FPGA_HOLDLOG_N 128u
typedef struct { uint16_t dt_ms; uint8_t polls; uint8_t edges; } fpga_holdlog_ent_t;
/* Ask the meter poll task to switch the meter chip to `submode` (returns at
 * once; the newest request wins). fpga_set_meter_mode() is the blocking form. */
void     fpga_request_meter_mode(uint8_t submode);
bool     fpga_holdlog_start(void);
void     fpga_holdlog_stop(void);
bool     fpga_holdlog_active(void);
uint16_t fpga_holdlog_count(void);
bool     fpga_holdlog_get(uint16_t i, fpga_holdlog_ent_t *out);
void     fpga_acq_auto_live_set(bool on);
bool     fpga_acq_auto_live_get(void);
void     fpga_acq_seek_set(bool on);        /* acq_seek.h */
bool     fpga_acq_seek_get(void);
void     fpga_acq_edge_filter_set(bool on);    /* MCU-side trigger edge filter (EXP-55 follow-up) */
bool     fpga_acq_edge_filter_get(void);
/* true when the latest committed record was un-rotated at its seam, so the
 * hardware trigger sits at index 512 (dev plan 2.3). */
bool     fpga_acq_record_time_ordered(void);
/* true when this build creates the meter-waveform sampler task ("mtr_wave").
 * The coldtrace family does not, so its meter screen must not wait for
 * samples that never come (2026-09-30). */
bool     fpga_meter_wave_available(void);
/* EXP-52: un-rotate the record so index 0 is the trigger crossing. The FPGA's
 * capture memory is read from address 0; the write pointer starts at the
 * arming read and reaches L at the crossing, so the readout is rotated by L
 * = latency x fs. `offset` is a calibration term in samples added to L. */
void     fpga_acq_unrotate_set(bool on);
bool     fpga_acq_unrotate_get(void);
void     fpga_acq_unrotate_offset_set(int16_t samples);
int16_t  fpga_acq_unrotate_offset_get(void);
void     fpga_acq_read_br_set(uint8_t br);
uint8_t  fpga_acq_read_br_get(void);
uint16_t fpga_acq_pair_gap_get(void);

/* Vertical sibling of fpga_apply_timebase (EXP-19): drive channel ch's
 * (1 or 2) frontend relay bank to range idx. The caller owns updating
 * scope_state's vdiv_idx, same split as the timebase pair. Returns false on
 * a bad argument; relays are then untouched. */
bool    fpga_apply_vdiv(uint8_t ch, uint8_t idx);

/* What the boot-time timebase reconcile did: 0 = never ran (the arm path in
 * this build does not call it — that was a real bug on 2026-08-19), 1 = pushed
 * the display's persisted code to the FPGA, 2 = pulled the display down to the
 * 0x08 the arm block writes. */
uint8_t fpga_timebase_reconcile_action(void);

/* Make the display's timebase and SPI reg 0x01 agree. Called from the FPGA arm
 * paths and — authoritatively — from main() right after settings_store_init(),
 * which restores timebase_idx and would otherwise silently undo the arm-path
 * call. Pre-scheduler only: takes no lock. */
void    fpga_reconcile_timebase_after_arm(void);
void    fpga_reconcile_frontend_after_arm(void);
/* Drive one channel's AC/DC coupling relay (PD12 CH1 / PD13 CH2, HIGH = DC)
 * and verify it by readback. false = not applied (GND, or the pin is not a
 * GPIO output in this build) -- the caller must not relabel. */
bool    fpga_apply_coupling(uint8_t ch, uint8_t coupling);   /* a coupling_t */
void    fpga_reconcile_trigger_after_arm(void);
uint8_t fpga_trigger_reconcile_code(void);

void    fpga_acq_rate_idx_set(uint8_t v);
uint8_t fpga_acq_rate_idx_get(void);

#endif /* FPGA_H */
