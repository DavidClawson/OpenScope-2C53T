/*
 * OpenScope 2C53T - is an acquisition frame live data or an idle bus?
 *
 * An undriven SPI3 MISO is pulled up (PB4 input pull-up, stock's idle level,
 * kept after the bit-bang config since 2026-11-27), so a dead bus reads 0xFF
 * in every byte, and after the -28 ADC offset its samples are a flat 227. A
 * railed ADC (an input above the top of the range) produces the same flat
 * 227 in the samples, so the samples alone cannot tell the two apart. Until
 * 2026-11-26 the acquisition loop accepted a frame only if it carried the
 * data-ready marker or CH1 varied, so a clipped input was taken for a dead
 * bus: nothing was committed and the screen kept the last unclipped trace
 * (EXP-82, my unit: range 4, 1.5 V DC from GEN).
 *
 * The byte MISO carries while the opcode goes out is driven by a configured
 * FPGA (0x00, or 0x80 with the data-ready marker) and is 0xFF on a dead bus,
 * like every other byte. So a frame is live when any of:
 *   - either read carried the data-ready marker (0x80),
 *   - either channel's samples vary (a dead bus cannot make them vary),
 *   - neither read's opcode-phase byte is 0xFF, and the opcode phase is
 *     trusted (below).
 * A dead bus fails all three. A frame with a poll expiry inside it is
 * rejected separately by the caller (its bytes are partly fabricated 0xFF).
 *
 * Why the third term needs trust: a driven opcode-phase byte does not by
 * itself mean a configured capture engine. A part whose configuration
 * failed keeps its SSPI config port open and drives MISO the whole time:
 * EXP-31's wire capture (2026-08-26) shows 0x04/0x05 on an open port
 * returning 00 01 C8 10 ..., a 0x00 opcode-phase byte followed by the STATUS
 * register streaming. Trusted alone, the term would commit an unconfigured
 * part's frames and latch off the demo trace (review of #109).
 *
 * The opcode phase is trusted when this boot's config sequence read the
 * IDCODE after the upload and either:
 *   - it did NOT answer: the config port is closed. Seen after a CDC flash
 *     or pinhole reset, where our STATUS read returns 00000000 (my unit,
 *     2026-11-27; unit #1, 2026-12-15). A dead bus is silent too, but it
 *     reads 0xFF in the opcode phase and fails the term anyway; or
 *   - it answered AND the STATUS read in the same window has DONE_FINAL
 *     (bit 13) set: our upload configured the part, but the port keeps
 *     answering. Unit #1 saw this on every genuinely cold boot (STATUS
 *     0x0003F460, review of #109, 2026-12-15) and my unit after a CDC flash
 *     reset (2026-12-16), so it is not tied to the boot type. The answering
 *     IDCODE is what makes that STATUS read believable: an all-FF word (a
 *     bus that reads 1s) has bit 13 set and is refused.
 * A failed config (Exp M, EXP-31: STATUS 0x00039020, DONE_FINAL clear) keeps
 * the port answering and stays untrusted. Until 2026-12-16 only the first
 * case counted, so the term was off on cold boots, the case it was meant
 * for. Builds that run no config sequence, or a variant that skips the
 * IDCODE read, never trust it and keep the pre-EXP-82 gate.
 */

#ifndef ACQ_GATE_H
#define ACQ_GATE_H

#include <stdbool.h>
#include <stdint.h>

#define ACQ_STATUS_DONE_FINAL (1u << 13)

/* anchor_read: the IDCODE-after-upload read ran this boot.
 * id_bit: where it found 0x0120681B, or -1 if it did not answer.
 * status: the STATUS (0x41) word read in the same window, MSB first. */
static inline bool acq_opphase_trusted(bool anchor_read, int id_bit,
                                       uint32_t status)
{
    if (!anchor_read)
        return false;
    if (id_bit < 0)
        return true;
    return status != 0xFFFFFFFFu && (status & ACQ_STATUS_DONE_FINAL) != 0;
}

static inline bool acq_samples_vary(const volatile uint8_t *b, int n)
{
    for (int i = 1; i < n; i++)
        if (b[i] != b[0])
            return true;
    return false;
}

static inline bool acq_frame_live(uint8_t s1, uint8_t s2,
                                  const volatile uint8_t *ch1,
                                  const volatile uint8_t *ch2, int n,
                                  bool opphase_trusted)
{
    if (s1 == 0x80 || s2 == 0x80)
        return true;
    if (acq_samples_vary(ch1, n) || acq_samples_vary(ch2, n))
        return true;
    return opphase_trusted && s1 != 0xFF && s2 != 0xFF;
}

/* Is the FPGA running the design this build uploaded? (our own bitstream only)
 *
 * A configured part ignores an upload until it loses power, so an image with
 * our own design flashed over a stock one keeps stock's running. Its records
 * look plausible and are wrong here: rotated, wrong edges, no moved trigger
 * (bench, 2026-12-18: an afternoon's measurements of the wrong design). Ours
 * answers every read with C3 and the opcode in bytes 1 and 2; stock does not.
 * Bit 7 of byte 2 marks a record made on request (acq_force.h).
 *
 * Feed each 04/05 pair's bytes; returns the new count of mismatches in a row.
 * An idle bus (FF) says nothing about the design and leaves it alone. */
#define ACQ_FOREIGN_LIMIT 3u
static inline uint8_t acq_foreign_step(uint8_t count, const volatile uint8_t *h04,
                                       const volatile uint8_t *h05)
{
    if (h04[1] == 0xC3 && (h04[2] & 0x7F) == 0x04 && h05[1] == 0xC3 && (h05[2] & 0x7F) == 0x05)
        return 0;
    if (h04[1] == 0xFF && h04[2] == 0xFF && h05[1] == 0xFF && h05[2] == 0xFF)
        return count;
    return count < ACQ_FOREIGN_LIMIT ? (uint8_t)(count + 1u) : count;
}

#endif /* ACQ_GATE_H */
