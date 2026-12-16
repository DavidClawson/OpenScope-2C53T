/*
 * scope_record.h — what every consumer of an acquisition record must know.
 *
 * One number lives here so that the trace, the FFT, the waterfall and the
 * split view cannot disagree about it.
 *
 * SCOPE_RECORD_HEAD_SKIP — the first record index a consumer analyses.
 *
 * It is 1: only sample 0 is skipped. EXP-94 (2026-12-16) measured strobed
 * records at 12.5, 25 and 50 kS/s and found block 0 as clean as the body
 * (prediction-error RMS 1.56 vs 1.52 counts); the only head defect was a
 * single bad sample at exactly index 0, in 2 of 120 records, cause unknown.
 *
 * Until 2026-12-16 this was 128, from EXP-22/42's "the first 32-64 samples
 * of every record are zeros or a dropout". EXP-53/54 replaced that model (the
 * record is a rotation of one continuous segment, un-rotated at its seam when
 * the FPGA strobed it) and EXP-58 removed a stale byte at sample 0; the head
 * was never re-measured until EXP-94.
 *
 * What this does NOT cover: a free-run (unstrobed) record still contains the
 * FPGA's write-pointer seam, and EXP-94 found it anywhere from index 67 to
 * 1010. Skipping the head never protected a free-run record from it.
 *
 * The trace's soft trigger starts its search here; the spectrum views start
 * their window here; GET_WAVEFORM reports it to hosts as `head_skip`.
 */
#ifndef SCOPE_RECORD_H
#define SCOPE_RECORD_H

#define SCOPE_RECORD_HEAD_SKIP  1u

#endif /* SCOPE_RECORD_H */
