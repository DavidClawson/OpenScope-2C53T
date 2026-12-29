/*
 * Remote protocol over the shared CDC stream — host tests (issue #10).
 *
 * Covers what binding esp_comm to USB adds on top of the framing tests in
 * test_esp_comm.c: the §3.2 router (binary frames vs shell text on one
 * stream), the rejection paths that must answer instead of going silent,
 * the inter-byte gap timeout, the explicit STATUS v1 layout, and button
 * injection that only ACKs what was really queued.
 *
 * scripts/test_remote_proto.py builds this against mutated copies of
 * esp_comm.c and requires it to FAIL for each guard removed.
 *
 * Build:  make test-remote-proto
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_comm.h"

static int failures = 0, checks = 0;
#define CHECK(cond, msg) do { checks++; if (!(cond)) { failures++; \
    printf("  FAIL: %s  (%s:%d)\n", msg, __FILE__, __LINE__); } } while (0)

/* ─── captured device output ─── */
static uint8_t tx[8192];
static size_t tx_len;
static int block_calls;
static void block_writer(const uint8_t *d, uint16_t n)
{
    block_calls++;
    if (tx_len + n <= sizeof(tx)) { memcpy(tx + tx_len, d, n); tx_len += n; }
}
static uint8_t tx_bytes[8192];
static size_t tx_bytes_len;
static void byte_writer(uint8_t b) { if (tx_bytes_len < sizeof(tx_bytes)) tx_bytes[tx_bytes_len++] = b; }

/* ─── captured shell passthrough ─── */
static char shell[4096];
static size_t shell_len;
static int shell_calls;
static void shell_sink(const uint8_t *d, uint16_t n, void *ctx)
{
    (void)ctx;
    shell_calls++;
    if (shell_len + n < sizeof(shell)) { memcpy(shell + shell_len, d, n); shell_len += n; }
    shell[shell_len] = 0;
}

/* ─── injected device state ─── */
static esp_status_snapshot_t fake_status;
static void status_provider(esp_status_snapshot_t *out) { *out = fake_status; }
static uint8_t injected[16];
static int injected_n;
static bool inject_ok;
static bool button_injector(uint8_t id)
{
    if (!inject_ok) return false;
    injected[injected_n++] = id;
    return true;
}

static esp_meter_snapshot_t fake_meter;
static bool meter_ready;
static bool meter_wrong_mode;
static esp_meter_result_t meter_provider(esp_meter_snapshot_t *out)
{
    if (meter_wrong_mode) return ESP_METER_WRONG_MODE;
    if (!meter_ready) return ESP_METER_NOT_READY;
    *out = fake_meter;
    return ESP_METER_OK;
}

/* Waveform provider: a coherent record per channel, or a refusal. `wave_lie`
 * is a provider that answers OK while handing over a synthetic record — the
 * encoder must refuse it, not label it. */
static esp_wave_snapshot_t fake_wave;
static esp_wave_result_t wave_result;
static bool wave_lie;
static uint8_t wave_mask_seen;
static int wave_calls;
static uint8_t wave_ch1[ESP_WAVE_MAX_SAMPLES + 8];
static uint8_t wave_ch2[ESP_WAVE_MAX_SAMPLES + 8];
static esp_wave_result_t wave_provider(uint8_t mask, esp_wave_snapshot_t *out)
{
    wave_calls++;
    wave_mask_seen = mask;
    /* Filled even when refusing: a refusal must be honoured on its own,
     * not only because an empty snapshot happens to look like no record. */
    *out = fake_wave;
    if (wave_result != ESP_WAVE_OK) return wave_result;
    if (wave_lie) out->synthetic = true;
    return ESP_WAVE_OK;
}

static void wave_defaults(void)
{
    for (int i = 0; i < (int)sizeof(wave_ch1); i++) {
        wave_ch1[i] = (uint8_t)(i * 7 + 3);
        wave_ch2[i] = (uint8_t)(0xAA ^ i);              /* contains 0xAA bytes on purpose */
    }
    /* Both patterns cover every byte value 4 times over 1024 samples, so
     * their XOR is 0 and a checksum that skipped them would still pass. */
    wave_ch1[1] ^= 0x01;
    wave_ch2[1] ^= 0x01;
    memset(&fake_wave, 0, sizeof(fake_wave));
    fake_wave.frame_id = 0x01020304;
    fake_wave.timebase_idx = 0x10;
    fake_wave.timebase_tier = ESP_TIER_MEASURED;
    fake_wave.sample_rate_hz = 12490;
    fake_wave.time_ordered = true;
    fake_wave.counts_per_div = 32;
    fake_wave.head_skip = 128;
    fake_wave.ch[0].samples = wave_ch1;
    fake_wave.ch[0].count = ESP_WAVE_MAX_SAMPLES;
    fake_wave.ch[0].vdiv_idx = 6;
    fake_wave.ch[0].vdiv_tier = ESP_TIER_MEASURED;
    fake_wave.ch[0].uv_per_div = 1264486;
    fake_wave.ch[1].samples = wave_ch2;
    fake_wave.ch[1].count = ESP_WAVE_MAX_SAMPLES;
    fake_wave.ch[1].vdiv_idx = 8;
    fake_wave.ch[1].vdiv_tier = ESP_TIER_PROVISIONAL;
    fake_wave.ch[1].uv_per_div = 6586022;
    wave_result = ESP_WAVE_OK;
    wave_lie = false;
    wave_mask_seen = 0;
    wave_calls = 0;
}

/* ─── M6 control surface fakes ─── */
/* The f32 key esp_comm.c adds to its table in host tests only
 * (ESP_COMM_TEST_KEYS): this firmware has no writable f32 key yet. */
#define TEST_KEY_F32 0xF0u

static int state_calls;
static uint8_t state_dropped_seen;
static bool state_put_unknown;          /* provider tries a key the table lacks */
static void state_provider(esp_state_writer_t *w)
{
    state_calls++;
    esp_state_put_int(w, ESP_KEY_MODE, 2);
    esp_state_put_int(w, ESP_KEY_TRIG_LEVEL, -37);
    esp_state_put_int(w, ESP_KEY_SAMPLE_RATE, 12490);
    esp_state_put_int(w, ESP_KEY_COUNTS_PER_DIV, 32);
    esp_state_put_int(w, (uint8_t)(ESP_KEY_CH_BASE(1) + ESP_KEY_CH_VDIV), 7);
    esp_state_put_int(w, ESP_KEY_TRIG_STATE, 2);
    esp_state_put_f32(w, ESP_KEY_READOUT, 1.0f);    /* an f32 put on a u8 key goes out as u8 */
    esp_state_put_f32(w, TEST_KEY_F32, 1234.5f);
    if (state_put_unknown) {
        esp_state_put_int(w, 0xEE, 5);
        /* RESERVED keys are not in this firmware's table: a provider that
         * tried one would see it dropped, never sent in some other shape. */
        esp_state_put_int(w, (uint8_t)(ESP_KEY_CH_BASE(0) + ESP_KEY_CH_POSITION), -39);
        esp_state_put_f32(w, ESP_KEY_TRIG_VOLTS, -1.25f);
        esp_state_put_f32(w, ESP_KEY_SG_FREQ, 1234.5f);
    }
    state_dropped_seen = w->dropped;
}

static int mode_calls;
static uint8_t mode_seen;
static esp_apply_result_t mode_result;
static esp_apply_result_t mode_setter(uint8_t m) { mode_calls++; mode_seen = m; return mode_result; }

static int param_calls;
static uint8_t param_key_seen;
static esp_value_t param_seen;
static esp_apply_result_t param_result;
static esp_apply_result_t param_setter(uint8_t k, const esp_value_t *v)
{
    param_calls++; param_key_seen = k; param_seen = *v; return param_result;
}

static int action_calls;
static uint8_t action_seen, action_arg_seen;
static esp_apply_result_t action_result;
static esp_apply_result_t action_handler(uint8_t a, uint8_t arg)
{
    action_calls++; action_seen = a; action_arg_seen = arg; return action_result;
}

static void m6_defaults(void)
{
    state_calls = 0; state_dropped_seen = 0; state_put_unknown = false;
    mode_calls = 0; mode_seen = 0xFF; mode_result = ESP_APPLY_OK;
    param_calls = 0; param_key_seen = 0; memset(&param_seen, 0, sizeof(param_seen));
    param_result = ESP_APPLY_OK;
    action_calls = 0; action_seen = 0; action_arg_seen = 0; action_result = ESP_APPLY_OK;
}

static void m6_bind(void)
{
    esp_comm_set_state_provider(state_provider);
    esp_comm_set_mode_setter(mode_setter);
    esp_comm_set_param_setter(param_setter);
    esp_comm_set_action_handler(action_handler);
}

static void reset(void)
{
    esp_comm_init();
    esp_comm_set_writer(0);
    esp_comm_set_block_writer(block_writer);
    esp_comm_set_status_provider(0);
    esp_comm_set_button_injector(0);
    esp_comm_set_meter_provider(0);
    esp_comm_set_waveform_provider(0);
    esp_comm_set_state_provider(0);
    esp_comm_set_mode_setter(0);
    esp_comm_set_param_setter(0);
    esp_comm_set_action_handler(0);
    m6_defaults();
    wave_defaults();
    meter_ready = false;
    meter_wrong_mode = false;
    tx_len = 0; block_calls = 0; tx_bytes_len = 0;
    shell_len = 0; shell[0] = 0; shell_calls = 0;
    injected_n = 0; inject_ok = true;
}

static size_t frame(uint8_t *out, uint8_t cmd, const uint8_t *p, uint16_t n)
{
    out[0] = 0xAA; out[1] = cmd; out[2] = (uint8_t)(n >> 8); out[3] = (uint8_t)n;
    uint8_t c = cmd ^ out[2] ^ out[3];
    for (uint16_t i = 0; i < n; i++) { out[4 + i] = p[i]; c ^= p[i]; }
    out[4 + n] = c;
    return (size_t)n + 5;
}

/* Parse one response frame from tx at *off. Returns cmd or -1. */
static int take(size_t *off, uint8_t *payload, uint16_t *plen)
{
    if (*off + 5 > tx_len || tx[*off] != 0xAA) return -1;
    uint8_t cmd = tx[*off + 1];
    uint16_t n = (uint16_t)((tx[*off + 2] << 8) | tx[*off + 3]);
    if (*off + 5 + n > tx_len) return -1;
    uint8_t c = cmd ^ tx[*off + 2] ^ tx[*off + 3];
    for (uint16_t i = 0; i < n; i++) { c ^= tx[*off + 4 + i]; if (payload) payload[i] = tx[*off + 4 + i]; }
    if (c != tx[*off + 4 + n]) return -1;
    if (plen) *plen = n;
    *off += 5 + n;
    return cmd;
}

static void route(const void *d, size_t n, uint32_t t)
{
    esp_comm_route((const uint8_t *)d, (uint16_t)n, t, shell_sink, 0);
}

/* ─────────────────────────────────────────────────────────────── */

static void test_text_passes_through_untouched(void)
{
    reset();
    route("version\r\n", 9, 0);
    CHECK(strcmp(shell, "version\r\n") == 0, "plain shell text reaches the shell verbatim");
    CHECK(tx_len == 0, "plain text produces no protocol output");
}

static void test_frame_between_text_keeps_order(void)
{
    uint8_t buf[64]; size_t n = 0, off = 0; uint8_t p[64]; uint16_t pl;
    reset();
    memcpy(buf, "ab", 2); n = 2;
    n += frame(buf + n, ESP_CMD_PING, 0, 0);
    memcpy(buf + n, "cd\r", 3); n += 3;
    route(buf, n, 0);
    CHECK(strcmp(shell, "abcd\r") == 0, "text around a frame reaches the shell, frame bytes do not");
    CHECK(shell_calls == 2, "text before and after the frame are separate, ordered runs");
    CHECK(take(&off, p, &pl) == ESP_RSP_DATA, "PING inside a text stream is answered");
}

static void test_frame_split_across_usb_packets(void)
{
    uint8_t buf[16]; size_t n = frame(buf, ESP_CMD_STATUS, 0, 0), off = 0;
    reset();
    /* 1 byte per packet, ESP_RX_GAP_MS/2 apart: the frame spans ~2.5 gaps in
     * total, so this only passes if the timeout is really INTER-byte. */
    for (size_t i = 0; i < n; i++) route(buf + i, 1, (uint32_t)(i * (ESP_RX_GAP_MS / 2)));
    CHECK(take(&off, 0, 0) == ESP_RSP_STATUS, "a slow frame (gaps < timeout, total > timeout) is reassembled");
    CHECK(shell_len == 0, "no frame byte leaked to the shell");
}

static void test_status_v1_layout(void)
{
    uint8_t buf[16], p[64]; uint16_t pl = 0; size_t off = 0;
    reset();
    fake_status.current_mode = 1;          /* MODE_MULTIMETER */
    fake_status.battery_pct = 73;
    fake_status.flags = ESP_STATUS_FLAG_CHARGING | ESP_STATUS_FLAG_CAPTURE_READY;
    fake_status.battery_mv = 3987;
    fake_status.uptime_ms = 0x01020304;
    fake_status.usb_tx_stalls = 0xA0B0C0D0;
    fake_status.usb_heals = 0x1234;
    fake_status.fw_version = "OpenScope Oct  1 2026 03:00:00";
    esp_comm_set_status_provider(status_provider);
    route(buf, frame(buf, ESP_CMD_STATUS, 0, 0), 0);
    CHECK(take(&off, p, &pl) == ESP_RSP_STATUS, "STATUS answered");
    CHECK(pl == ESP_STATUS_FIXED_LEN + strlen(fake_status.fw_version), "STATUS length = fixed + version");
    CHECK(p[0] == ESP_PROTO_VERSION, "byte 0 = protocol version");
    CHECK(p[1] == 1 && p[2] == 73 && p[3] == 0x03, "mode, battery %, flags");
    CHECK(p[4] == (3987 & 0xFF) && p[5] == (3987 >> 8), "battery_mv little-endian");
    CHECK(p[6] == 0x04 && p[7] == 0x03 && p[8] == 0x02 && p[9] == 0x01, "uptime little-endian");
    CHECK(p[10] == 0xD0 && p[13] == 0xA0, "usb_tx_stalls little-endian");
    CHECK(p[14] == 0x34 && p[15] == 0x12, "usb_heals little-endian");
    CHECK(p[16] == strlen(fake_status.fw_version) &&
          memcmp(p + 17, fake_status.fw_version, p[16]) == 0, "version string, length-prefixed");
}

static void test_status_reflects_live_state(void)
{
    uint8_t buf[16], p[64]; size_t off = 0;
    reset();
    esp_comm_set_status_provider(status_provider);
    fake_status.fw_version = "v"; fake_status.current_mode = 0;
    route(buf, frame(buf, ESP_CMD_STATUS, 0, 0), 0);
    take(&off, p, 0);
    CHECK(p[1] == 0, "mode 0 reported");
    fake_status.current_mode = 2;
    route(buf, frame(buf, ESP_CMD_STATUS, 0, 0), 0);
    take(&off, p, 0);
    CHECK(p[1] == 2, "mode change is visible on the next STATUS (not hardcoded)");
}

static void test_ping_reports_bound_version(void)
{
    uint8_t buf[16], p[64]; uint16_t pl = 0; size_t off = 0;
    reset();
    fake_status.fw_version = "OpenScope 0.4.0+rp";
    esp_comm_set_status_provider(status_provider);
    route(buf, frame(buf, ESP_CMD_PING, 0, 0), 0);
    CHECK(take(&off, p, &pl) == ESP_RSP_DATA, "PING -> DATA");
    CHECK(pl == strlen("OpenScope 0.4.0+rp") && memcmp(p, "OpenScope 0.4.0+rp", pl) == 0,
          "PING carries the firmware's own version string");
}

static void test_bad_checksum_is_answered(void)
{
    uint8_t buf[16], p[8]; size_t n = frame(buf, ESP_CMD_PING, 0, 0), off = 0;
    reset();
    buf[n - 1] ^= 0x5A;
    route(buf, n, 0);
    CHECK(take(&off, p, 0) == ESP_RSP_NAK && p[0] == ESP_ERR_BAD_CHECKSUM,
          "corrupted frame gets NAK(BAD_CHECKSUM), not silence");
    CHECK(shell_len == 0, "corrupted frame does not leak into the shell");
}

static void test_oversize_frame_is_swallowed(void)
{
    uint8_t buf[600], p[8]; size_t off = 0, n;
    reset();
    buf[0] = 0xAA; buf[1] = ESP_CMD_PING; buf[2] = 0x01; buf[3] = 0x2C;   /* 300 > 256 */
    for (int i = 0; i < 300; i++) buf[4 + i] = (uint8_t)('A' + i % 26);   /* looks like text */
    buf[304] = 0x00;                                                      /* its checksum */
    n = 305;
    memcpy(buf + n, "help\r", 5); n += 5;
    route(buf, n, 0);
    CHECK(take(&off, p, 0) == ESP_RSP_NAK && p[0] == ESP_ERR_BAD_LENGTH,
          "oversize length gets NAK(BAD_LENGTH)");
    CHECK(strcmp(shell, "help\r") == 0,
          "the oversize frame's payload is swallowed; only the text after it reaches the shell");
}

static void test_truncated_frame_times_out_and_shell_recovers(void)
{
    uint8_t buf[16];
    reset();
    size_t n = frame(buf, ESP_CMD_BUTTON, (const uint8_t *)"\x09", 1);
    route(buf, n - 2, 1000);                     /* host dies mid-frame */
    route("l", 1, 1000 + ESP_RX_GAP_MS - 1);     /* still inside the gap: it is the payload */
    CHECK(shell_len == 0 && esp_comm_rx_in_frame(), "a byte inside the gap window is still a frame byte");
    reset();
    route(buf, n - 2, 1000);
    CHECK(esp_comm_rx_poll(1000 + ESP_RX_GAP_MS) == true, "poll abandons the stale frame after the gap");
    CHECK(tx_len == 0, "abandoning is silent: no unsolicited reply to be mistaken for the next answer");
    route("version\r", 8, 1000 + ESP_RX_GAP_MS + 5);
    CHECK(strcmp(shell, "version\r") == 0, "after the timeout the shell hears the operator again");
    esp_rx_stats_t st; esp_comm_get_rx_stats(&st);
    CHECK(st.gap_timeouts == 1, "gap timeout counted");
}

static void test_route_expires_stale_frame_itself(void)
{
    uint8_t buf[16];
    reset();
    size_t n = frame(buf, ESP_CMD_PING, 0, 0);
    route(buf, n - 1, 0);                        /* no poll call in between */
    route("x\r", 2, 10 * ESP_RX_GAP_MS);
    CHECK(strcmp(shell, "x\r") == 0, "route() itself expires a stale frame before routing new bytes");
}

static void test_stubs_do_not_claim_success(void)
{
    static const uint8_t cmds[] = {
        ESP_CMD_MODULE_START, ESP_CMD_MODULE_DATA, ESP_CMD_MODULE_END,
        ESP_CMD_MODULE_LIST, ESP_CMD_MODULE_DELETE, ESP_CMD_FW_UPDATE_START,
        ESP_CMD_FW_UPDATE_DATA, ESP_CMD_FW_UPDATE_COMMIT, ESP_CMD_FRAMEBUFFER,
        ESP_CMD_SIGNAL_CONFIG };
    uint8_t buf[32], p[8], arg[5] = {0, 0, 0, 1, 0};
    for (size_t i = 0; i < sizeof(cmds); i++) {
        size_t off = 0;
        reset();
        route(buf, frame(buf, cmds[i], arg, sizeof(arg)), 0);
        char msg[80];
        snprintf(msg, sizeof(msg), "unimplemented cmd 0x%02X answers NAK(UNSUPPORTED), not ACK", cmds[i]);
        CHECK(take(&off, p, 0) == ESP_RSP_NAK && p[0] == ESP_ERR_UNSUPPORTED, msg);
    }
}

static void test_unknown_command(void)
{
    uint8_t buf[16], p[8]; size_t off = 0;
    reset();
    route(buf, frame(buf, 0x7E, 0, 0), 0);
    CHECK(take(&off, p, 0) == ESP_RSP_NAK && p[0] == ESP_ERR_UNKNOWN_CMD, "unknown cmd -> NAK(UNKNOWN_CMD)");
}

static void test_button_injection(void)
{
    uint8_t buf[16], p[8]; size_t off;

    reset(); off = 0;
    route(buf, frame(buf, ESP_CMD_BUTTON, (const uint8_t *)"\x09", 1), 0);
    CHECK(take(&off, p, 0) == ESP_RSP_NAK && p[0] == ESP_ERR_UNSUPPORTED,
          "BUTTON with no injector bound: UNSUPPORTED, not a false ACK");

    reset(); off = 0; esp_comm_set_button_injector(button_injector);
    route(buf, frame(buf, ESP_CMD_BUTTON, (const uint8_t *)"\x09", 1), 0);
    CHECK(take(&off, p, 0) == ESP_RSP_ACK && injected_n == 1 && injected[0] == 9,
          "BUTTON MENU(9) queued exactly once, then ACK");

    reset(); off = 0; esp_comm_set_button_injector(button_injector); inject_ok = false;
    route(buf, frame(buf, ESP_CMD_BUTTON, (const uint8_t *)"\x09", 1), 0);
    CHECK(take(&off, p, 0) == ESP_RSP_NAK && p[0] == ESP_ERR_NOT_READY,
          "queue full: NAK(NOT_READY)");

    reset(); off = 0; esp_comm_set_button_injector(button_injector);
    route(buf, frame(buf, ESP_CMD_BUTTON, (const uint8_t *)"\x00", 1), 0);
    CHECK(take(&off, p, 0) == ESP_RSP_NAK && p[0] == ESP_ERR_BAD_ARG && injected_n == 0,
          "button id 0 rejected, nothing injected");

    reset(); off = 0; esp_comm_set_button_injector(button_injector);
    route(buf, frame(buf, ESP_CMD_BUTTON, (const uint8_t *)"\x10", 1), 0);
    CHECK(take(&off, p, 0) == ESP_RSP_ACK && injected_n == 1 && injected[0] == 16,
          "BUTTON MENU_HOLD(16) queued exactly once, then ACK (#146)");

    reset(); off = 0; esp_comm_set_button_injector(button_injector);
    route(buf, frame(buf, ESP_CMD_BUTTON, (const uint8_t *)"\x11", 1), 0);
    CHECK(take(&off, p, 0) == ESP_RSP_NAK && p[0] == ESP_ERR_BAD_ARG && injected_n == 0,
          "button id 17 rejected, nothing injected");

    reset(); off = 0; esp_comm_set_button_injector(button_injector);
    route(buf, frame(buf, ESP_CMD_BUTTON, (const uint8_t *)"\x09\x09", 2), 0);
    CHECK(take(&off, p, 0) == ESP_RSP_NAK && p[0] == ESP_ERR_BAD_LENGTH && injected_n == 0,
          "BUTTON with 2-byte payload rejected");
}

static void test_block_and_byte_writers_agree(void)
{
    uint8_t buf[16];
    reset();
    fake_status.fw_version = "abc";
    esp_comm_set_status_provider(status_provider);
    route(buf, frame(buf, ESP_CMD_STATUS, 0, 0), 0);
    CHECK(block_calls == 3, "one response = header, payload, checksum writes (no per-byte USB sends)");
    size_t a = tx_len; uint8_t copy[128]; memcpy(copy, tx, a);
    esp_comm_set_block_writer(0);
    esp_comm_set_writer(byte_writer);
    route(buf, frame(buf, ESP_CMD_STATUS, 0, 0), 0);
    CHECK(tx_bytes_len == a && memcmp(tx_bytes, copy, a) == 0, "byte writer emits identical bytes");
}

static void test_get_meter(void)
{
    uint8_t buf[16], p[64]; uint16_t pl = 0; size_t off;

    reset(); off = 0;
    route(buf, frame(buf, ESP_CMD_GET_METER, 0, 0), 0);
    CHECK(take(&off, p, 0) == ESP_RSP_NAK && p[0] == ESP_ERR_UNSUPPORTED,
          "GET_METER with no meter bound: UNSUPPORTED");

    reset(); off = 0; esp_comm_set_meter_provider(meter_provider);
    route(buf, frame(buf, ESP_CMD_GET_METER, 0, 0), 0);
    CHECK(take(&off, p, 0) == ESP_RSP_NAK && p[0] == ESP_ERR_NOT_READY,
          "no reading yet: NOT_READY, not a zero reading");

    reset(); off = 0; esp_comm_set_meter_provider(meter_provider); meter_ready = true;
    fake_meter.update_count = 0x01020304;
    fake_meter.value = -1.6141f;
    fake_meter.raw_bcd = 16141;
    fake_meter.decimal_pos = 3;
    fake_meter.result_class = 1;
    fake_meter.flags = ESP_METER_FLAG_NEGATIVE | ESP_METER_FLAG_AUTO;
    fake_meter.submode = 0;
    fake_meter.unit_variant = 0;
    strcpy(fake_meter.unit, "V");
    strcpy(fake_meter.display, "-1.6141");
    route(buf, frame(buf, ESP_CMD_GET_METER, 0, 0), 0);
    CHECK(take(&off, p, &pl) == ESP_RSP_METER_FRAME, "GET_METER -> METER_FRAME");
    float v; memcpy(&v, p + 4, 4);
    CHECK(p[0] == 0x04 && p[3] == 0x01, "update_count little-endian");
    CHECK(v == -1.6141f, "value is IEEE-754 LE float");
    CHECK((int16_t)(p[8] | (p[9] << 8)) == 16141, "raw BCD travels next to the scaled value");
    CHECK(p[10] == 3 && p[11] == 1 && p[12] == 0x05 && p[13] == 0 && p[14] == 0, "decimal, class, flags, submode, variant");
    CHECK(p[15] == 1 && p[16] == 'V', "unit length-prefixed");
    CHECK(p[17] == 7 && memcmp(p + 18, "-1.6141", 7) == 0, "display text length-prefixed");
    CHECK(pl == ESP_METER_FIXED_LEN + 1 + 1 + 7, "METER_FRAME length");

    reset(); off = 0; esp_comm_set_meter_provider(meter_provider);
    meter_ready = true; meter_wrong_mode = true;
    route(buf, frame(buf, ESP_CMD_GET_METER, 0, 0), 0);
    CHECK(take(&off, p, 0) == ESP_RSP_NAK && p[0] == ESP_ERR_UNSUPPORTED_IN_MODE,
          "outside meter mode: UNSUPPORTED_IN_MODE, never the frozen last reading");

    reset(); off = 0; esp_comm_set_meter_provider(meter_provider); meter_ready = true;
    route(buf, frame(buf, ESP_CMD_GET_METER, (const uint8_t *)"\x01", 1), 0);
    CHECK(take(&off, p, 0) == ESP_RSP_NAK && p[0] == ESP_ERR_BAD_LENGTH, "GET_METER takes no payload");
}

static void test_long_version_is_capped(void)
{
    uint8_t buf[16], p[128]; uint16_t pl = 0; size_t off = 0;
    static const char v60[] = "OpenScope 2C53T Oct  1 2026 04:59:12 +remote-protocol-build-x";
    reset();
    fake_status.fw_version = v60;                      /* 60 chars > ESP_FW_VERSION_MAX */
    esp_comm_set_status_provider(status_provider);
    route(buf, frame(buf, ESP_CMD_STATUS, 0, 0), 0);
    CHECK(take(&off, p, &pl) == ESP_RSP_STATUS, "STATUS with an over-long version still answers");
    CHECK(p[16] == ESP_FW_VERSION_MAX && pl == ESP_STATUS_FIXED_LEN + ESP_FW_VERSION_MAX,
          "version capped at ESP_FW_VERSION_MAX (and the stack buffer is sized to it)");
    route(buf, frame(buf, ESP_CMD_PING, 0, 0), 0);
    CHECK(take(&off, p, &pl) == ESP_RSP_DATA && pl == ESP_FW_VERSION_MAX, "PING capped the same way");

    reset(); off = 0;
    fake_status.fw_version = "OpenScope Oct  1 2026 04:59:12";   /* the firmware's real format */
    esp_comm_set_status_provider(status_provider);
    route(buf, frame(buf, ESP_CMD_PING, 0, 0), 0);
    CHECK(take(&off, p, &pl) == ESP_RSP_DATA && pl == 30 && memcmp(p + 25, "59:12", 5) == 0,
          "the production version string travels whole, seconds included");
}

static void test_oversize_then_silence_does_not_deafen_shell(void)
{
    uint8_t hdr[6] = { 0xAA, ESP_CMD_PING, 0xFF, 0xFF, 'x', 'y' };  /* announces 65535, sends 2 */
    reset();
    route(hdr, sizeof(hdr), 1000);
    CHECK(esp_comm_rx_in_frame(), "the lying frame is being discarded");
    CHECK(esp_comm_rx_poll(1000 + ESP_RX_GAP_MS) == true, "silence abandons it");
    CHECK(!esp_comm_rx_in_frame(), "…including the discard count");
    route("version\r", 8, 1000 + ESP_RX_GAP_MS + 1);
    CHECK(strcmp(shell, "version\r") == 0, "the operator is heard right after the gap, not 64 KB later");
}

static void test_touch_refreshes_open_frame_only(void)
{
    uint8_t buf[16], p[8]; size_t off = 0;
    size_t n = frame(buf, ESP_CMD_PING, 0, 0);
    reset();
    route(buf, n - 1, 0);                               /* frame open at chunk end */
    esp_comm_rx_touch(ESP_RX_GAP_MS + 10);              /* chunk took a while to process */
    CHECK(esp_comm_rx_poll(ESP_RX_GAP_MS + 20) == false, "a touched frame is not expired by work time");
    route(buf + n - 1, 1, ESP_RX_GAP_MS + 30);
    CHECK(take(&off, p, 0) == ESP_RSP_DATA, "…and completes when its last byte arrives");
    esp_comm_rx_touch(10 * ESP_RX_GAP_MS);
    CHECK(!esp_comm_rx_in_frame(), "touch never opens a frame");
}

/* ─── GET_WAVEFORM / WAVEFORM_FRAME ─── */

static uint8_t wp[ESP_WAVE_HDR_LEN + ESP_WAVE_MAX_SAMPLES + 64];

static uint32_t u32le(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t u16le(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

static void get_waveform(uint8_t mask)
{
    uint8_t buf[16];
    route(buf, frame(buf, ESP_CMD_GET_WAVEFORM, &mask, 1), 0);
}

/* Exactly one NAK with `code` and nothing else: no frame went out before it. */
static bool only_nak(uint8_t code)
{
    size_t off = 0; uint16_t pl = 0;
    return take(&off, wp, &pl) == ESP_RSP_NAK && pl == 1 && wp[0] == code && off == tx_len;
}

static void test_waveform_layout(void)
{
    size_t off = 0; uint16_t pl = 0;
    reset(); esp_comm_set_waveform_provider(wave_provider);
    get_waveform(ESP_WAVE_MASK_CH1);
    CHECK(take(&off, wp, &pl) == ESP_RSP_WAVEFORM_FRAME, "GET_WAVEFORM(CH1) -> WAVEFORM_FRAME");
    CHECK(off == tx_len, "CH1 only: exactly one frame");
    CHECK(wave_mask_seen == ESP_WAVE_MASK_CH1, "provider asked for the requested mask only");
    CHECK(pl == ESP_WAVE_HDR_LEN + ESP_WAVE_MAX_SAMPLES, "length = header + 1024 samples (> the 256 B receive cap: legal outbound)");
    CHECK(u32le(wp + 0) == 0x01020304, "frame_id little-endian");
    CHECK(wp[4] == 0, "channel 0 = CH1");
    CHECK(wp[5] == (ESP_WAVE_FLAG_TB_MEASURED | ESP_WAVE_FLAG_VDIV_MEASURED | ESP_WAVE_FLAG_TIME_ORDERED),
          "flags: rate + volts measured, time-ordered, not calibrated, not synthetic");
    CHECK(wp[6] == 0x10 && wp[7] == 6, "timebase code in force, vdiv index");
    CHECK(u16le(wp + 8) == ESP_WAVE_MAX_SAMPLES, "sample_count");
    CHECK(u16le(wp + 10) == ESP_WAVE_HDR_LEN, "header_len where §3.5 had 'reserved'");
    CHECK(u32le(wp + 12) == 12490, "sample_rate_hz");
    CHECK(u32le(wp + 16) == 1264486, "uv_per_div");
    CHECK(u16le(wp + 20) == 32 && u16le(wp + 22) == 128, "counts_per_div, head_skip");
    CHECK(memcmp(wp + ESP_WAVE_HDR_LEN, wave_ch1, ESP_WAVE_MAX_SAMPLES) == 0, "samples are the provider's record, byte for byte");
    CHECK(block_calls == 4, "one frame = sync/len, header, samples, checksum (the record is not re-copied)");
    CHECK(esp_comm_checksum(wave_ch1, ESP_WAVE_MAX_SAMPLES) != 0,
          "test data: the samples' XOR is non-zero, so the frame checksum really covers them");
}

static void test_waveform_both_channels_one_capture(void)
{
    size_t off = 0; uint16_t pl = 0; uint32_t id1;
    reset(); esp_comm_set_waveform_provider(wave_provider);
    get_waveform(ESP_WAVE_MASK_ALL);
    CHECK(wave_calls == 1, "one snapshot serves both channels (one capture, not two)");
    CHECK(take(&off, wp, &pl) == ESP_RSP_WAVEFORM_FRAME && wp[4] == 0, "first frame is CH1");
    id1 = u32le(wp);
    CHECK(take(&off, wp, &pl) == ESP_RSP_WAVEFORM_FRAME && wp[4] == 1, "second frame is CH2");
    CHECK(u32le(wp) == id1, "CH1 and CH2 carry the same frame_id");
    CHECK(wp[7] == 8 && u32le(wp + 16) == 6586022, "CH2 carries its own range and volts/div");
    CHECK(wp[5] == (ESP_WAVE_FLAG_TB_MEASURED | ESP_WAVE_FLAG_VDIV_PROVISIONAL | ESP_WAVE_FLAG_TIME_ORDERED),
          "a PROVISIONAL range is flagged provisional, not measured");
    CHECK(memcmp(wp + ESP_WAVE_HDR_LEN, wave_ch2, ESP_WAVE_MAX_SAMPLES) == 0, "CH2 samples (0xAA inside a payload is fine)");
    CHECK(off == tx_len, "nothing after the two frames");

    reset(); esp_comm_set_waveform_provider(wave_provider);
    get_waveform(ESP_WAVE_MASK_CH2);
    off = 0;
    CHECK(take(&off, wp, &pl) == ESP_RSP_WAVEFORM_FRAME && wp[4] == 1 && off == tx_len, "CH2 alone: one CH2 frame");
}

static void test_waveform_refusals(void)
{
    reset();
    get_waveform(ESP_WAVE_MASK_CH1);
    CHECK(only_nak(ESP_ERR_UNSUPPORTED), "no provider bound: UNSUPPORTED");

    reset(); esp_comm_set_waveform_provider(wave_provider); wave_result = ESP_WAVE_NO_DATA;
    get_waveform(ESP_WAVE_MASK_CH1);
    CHECK(only_nak(ESP_ERR_NO_CAPTURE_DATA), "fpga_data_ready() false: NO_CAPTURE_DATA, never a demo/zero frame");

    reset(); esp_comm_set_waveform_provider(wave_provider); wave_result = ESP_WAVE_WRONG_MODE;
    get_waveform(ESP_WAVE_MASK_CH1);
    CHECK(only_nak(ESP_ERR_UNSUPPORTED_IN_MODE), "outside scope mode: UNSUPPORTED_IN_MODE, never the frozen record");

    reset(); esp_comm_set_waveform_provider(wave_provider); wave_result = ESP_WAVE_BUSY;
    get_waveform(ESP_WAVE_MASK_CH1);
    CHECK(only_nak(ESP_ERR_NOT_READY), "no tear-free copy: NOT_READY");

    reset(); esp_comm_set_waveform_provider(wave_provider); fake_wave.frame_id = 0;
    get_waveform(ESP_WAVE_MASK_CH1);
    CHECK(only_nak(ESP_ERR_NO_CAPTURE_DATA), "frame_id 0 (no committed record) is refused");
}

static void test_waveform_lying_provider_is_refused(void)
{
    reset(); esp_comm_set_waveform_provider(wave_provider); wave_lie = true;
    get_waveform(ESP_WAVE_MASK_ALL);
    CHECK(only_nak(ESP_ERR_NO_CAPTURE_DATA),
          "provider says OK but the record is synthetic: refused whole, no frame with a flag the host might ignore");
}

static void test_waveform_args(void)
{
    uint8_t buf[16], two[2] = { 1, 1 };
    reset(); esp_comm_set_waveform_provider(wave_provider);
    get_waveform(0);
    CHECK(only_nak(ESP_ERR_BAD_ARG) && wave_calls == 0, "mask 0 asks for nothing: BAD_ARG");
    reset(); esp_comm_set_waveform_provider(wave_provider);
    get_waveform(0x04);
    CHECK(only_nak(ESP_ERR_BAD_ARG) && wave_calls == 0, "mask bit 2 (no such channel): BAD_ARG");
    reset(); esp_comm_set_waveform_provider(wave_provider);
    get_waveform(0x83);
    CHECK(only_nak(ESP_ERR_BAD_ARG) && wave_calls == 0, "stray high bit next to valid ones: BAD_ARG");
    reset(); esp_comm_set_waveform_provider(wave_provider);
    route(buf, frame(buf, ESP_CMD_GET_WAVEFORM, 0, 0), 0);
    CHECK(only_nak(ESP_ERR_BAD_LENGTH), "no mask byte: BAD_LENGTH");
    reset(); esp_comm_set_waveform_provider(wave_provider);
    route(buf, frame(buf, ESP_CMD_GET_WAVEFORM, two, 2), 0);
    CHECK(only_nak(ESP_ERR_BAD_LENGTH), "two payload bytes: BAD_LENGTH");
}

static void test_waveform_all_or_nothing(void)
{
    reset(); esp_comm_set_waveform_provider(wave_provider); fake_wave.ch[1].samples = 0;
    get_waveform(ESP_WAVE_MASK_ALL);
    CHECK(only_nak(ESP_ERR_NO_CAPTURE_DATA), "CH2 has no record: one NAK, and CH1 was NOT sent first");

    reset(); esp_comm_set_waveform_provider(wave_provider); fake_wave.ch[1].samples = 0;
    get_waveform(ESP_WAVE_MASK_CH1);
    CHECK(tx_len > 0 && tx[1] == ESP_RSP_WAVEFORM_FRAME, "an unrequested channel is not checked");

    reset(); esp_comm_set_waveform_provider(wave_provider); fake_wave.ch[0].count = 0;
    get_waveform(ESP_WAVE_MASK_CH1);
    CHECK(only_nak(ESP_ERR_NO_CAPTURE_DATA), "zero samples is not a record");

    reset(); esp_comm_set_waveform_provider(wave_provider); fake_wave.ch[0].count = ESP_WAVE_MAX_SAMPLES + 1;
    get_waveform(ESP_WAVE_MASK_CH1);
    CHECK(only_nak(ESP_ERR_NO_CAPTURE_DATA), "more samples than one FPGA record: refused (bound holds)");
}

static void test_waveform_flags_are_derived(void)
{
    size_t off; uint16_t pl;

    /* A tier that disowns its number: the number does not travel. */
    reset(); esp_comm_set_waveform_provider(wave_provider);
    fake_wave.timebase_tier = ESP_TIER_NONE;            /* e.g. incoherent code 0x08 */
    fake_wave.ch[0].vdiv_tier = ESP_TIER_NONE;          /* e.g. railed range 2 */
    get_waveform(ESP_WAVE_MASK_CH1); off = 0;
    CHECK(take(&off, wp, &pl) == ESP_RSP_WAVEFORM_FRAME, "frame sent");
    CHECK(u32le(wp + 12) == 0 && u32le(wp + 16) == 0, "tier NONE: rate and volts zeroed on the wire");
    CHECK((wp[5] & (ESP_WAVE_FLAG_TB_MEASURED | ESP_WAVE_FLAG_TB_PROVISIONAL |
                    ESP_WAVE_FLAG_VDIV_MEASURED | ESP_WAVE_FLAG_VDIV_PROVISIONAL)) == 0,
          "tier NONE: neither measured nor provisional");

    /* A tier that claims a number that is not there. */
    reset(); esp_comm_set_waveform_provider(wave_provider);
    fake_wave.sample_rate_hz = 0; fake_wave.ch[0].uv_per_div = 0;
    get_waveform(ESP_WAVE_MASK_CH1); off = 0;
    take(&off, wp, &pl);
    CHECK((wp[5] & (ESP_WAVE_FLAG_TB_MEASURED | ESP_WAVE_FLAG_VDIV_MEASURED)) == 0,
          "MEASURED tier with a 0 value is not reported as measured");

    /* Provisional rate (code 0x0D). */
    reset(); esp_comm_set_waveform_provider(wave_provider);
    fake_wave.timebase_tier = ESP_TIER_PROVISIONAL; fake_wave.sample_rate_hz = 123663;
    get_waveform(ESP_WAVE_MASK_CH1); off = 0;
    take(&off, wp, &pl);
    CHECK((wp[5] & ESP_WAVE_FLAG_TB_PROVISIONAL) && !(wp[5] & ESP_WAVE_FLAG_TB_MEASURED) &&
          u32le(wp + 12) == 123663, "PROVISIONAL rate travels flagged provisional, not measured");

    /* Display and hardware disagree on the timebase: the rate is withheld. */
    reset(); esp_comm_set_waveform_provider(wave_provider);
    fake_wave.timebase_disagrees = true;
    get_waveform(ESP_WAVE_MASK_CH1); off = 0;
    take(&off, wp, &pl);
    CHECK(u32le(wp + 12) == 0, "display != hardware timebase: rate withheld");
    CHECK((wp[5] & ESP_WAVE_FLAG_TB_DISAGREES) && !(wp[5] & ESP_WAVE_FLAG_TB_MEASURED),
          "…and flagged, so a 0 rate on a measured code is explained");

    /* Not time-ordered. */
    reset(); esp_comm_set_waveform_provider(wave_provider);
    fake_wave.time_ordered = false;
    get_waveform(ESP_WAVE_MASK_CH1); off = 0;
    take(&off, wp, &pl);
    CHECK(!(wp[5] & ESP_WAVE_FLAG_TIME_ORDERED), "time_ordered follows the record");

    /* No snapshot can make the frame claim calibration or synthesis. */
    reset(); esp_comm_set_waveform_provider(wave_provider);
    get_waveform(ESP_WAVE_MASK_ALL); off = 0;
    take(&off, wp, &pl);
    CHECK(!(wp[5] & (ESP_WAVE_FLAG_CALIBRATED | ESP_WAVE_FLAG_SYNTHETIC)), "CH1: calibrated and synthetic clear");
    take(&off, wp, &pl);
    CHECK(!(wp[5] & (ESP_WAVE_FLAG_CALIBRATED | ESP_WAVE_FLAG_SYNTHETIC)), "CH2: calibrated and synthetic clear");
}

static void test_waveform_byte_writer_agrees(void)
{
    static uint8_t copy[2 * (ESP_WAVE_HDR_LEN + ESP_WAVE_MAX_SAMPLES + 5)];
    size_t a;
    reset(); esp_comm_set_waveform_provider(wave_provider);
    get_waveform(ESP_WAVE_MASK_ALL);
    a = tx_len; memcpy(copy, tx, a);
    esp_comm_set_block_writer(0);
    esp_comm_set_writer(byte_writer);
    get_waveform(ESP_WAVE_MASK_ALL);
    CHECK(tx_bytes_len == a && memcmp(tx_bytes, copy, a) == 0, "byte writer emits the identical two-part frames");
}

/* ─── M6: control surface (remote_protocol.md §10) ─── */

/* Find key k in a STATE payload; returns its value bytes or NULL. */
static const uint8_t *tlv_find(const uint8_t *p, uint16_t n, uint8_t k, uint8_t *len)
{
    uint16_t i = 1;                       /* [0] = state_version */
    while (i + 2u <= n) {
        uint8_t key = p[i], l = p[i + 1];
        if (i + 2u + l > n) return NULL;  /* malformed */
        if (key == k) { if (len) *len = l; return p + i + 2; }
        i = (uint16_t)(i + 2u + l);
    }
    return NULL;
}

/* Every entry well-formed and sized by its key's type: a host may rely on it. */
static bool tlv_well_formed(const uint8_t *p, uint16_t n)
{
    uint16_t i = 1;
    while (i < n) {
        uint8_t type; bool rw;
        if (i + 2u > n) return false;
        if (!esp_comm_key_info(p[i], &type, &rw)) return false;
        if (p[i + 1] != esp_comm_vtype_size(type)) return false;
        i = (uint16_t)(i + 2u + p[i + 1]);
    }
    return i == n;
}

static void test_get_state_tlv(void)
{
    uint8_t buf[16], p[512]; uint16_t pl = 0; size_t off = 0; uint8_t l = 0;
    const uint8_t *v;
    reset(); m6_bind();
    route(buf, frame(buf, ESP_CMD_GET_STATE, 0, 0), 0);
    CHECK(take(&off, p, &pl) == ESP_RSP_STATE, "GET_STATE answered with STATE");
    CHECK(pl >= 1 && p[0] == ESP_STATE_VERSION, "byte 0 = state version");
    CHECK(tlv_well_formed(p, pl), "every entry is [key][len = type size][value]");
    v = tlv_find(p, pl, ESP_KEY_MODE, &l);
    CHECK(v && l == 1 && v[0] == 2, "u8 key encoded in one byte");
    v = tlv_find(p, pl, ESP_KEY_TRIG_LEVEL, &l);
    CHECK(v && l == 2 && (int16_t)(v[0] | (v[1] << 8)) == -37, "i16 key: negative value, little-endian");
    v = tlv_find(p, pl, ESP_KEY_SAMPLE_RATE, &l);
    CHECK(v && l == 4 && (v[0] | (v[1] << 8) | (v[2] << 16) | ((uint32_t)v[3] << 24)) == 12490u,
          "u32 key: four bytes little-endian");
    v = tlv_find(p, pl, (uint8_t)(ESP_KEY_CH_BASE(1) + ESP_KEY_CH_VDIV), &l);
    CHECK(v && l == 1 && v[0] == 7, "CH2 keys sit at CH_BASE(1)");
    v = tlv_find(p, pl, ESP_KEY_TRIG_STATE, &l);
    CHECK(v && l == 1 && v[0] == 2, "trig.state: u8 at 0x51");
    v = tlv_find(p, pl, ESP_KEY_READOUT, &l);
    CHECK(v && l == 1 && v[0] == 1, "readout: u8 at 0x52, an f32 put converted to the key's type");
    v = tlv_find(p, pl, TEST_KEY_F32, &l);
    {
        float f = 0; uint32_t bits = 0;
        if (v && l == 4) { bits = v[0] | (v[1] << 8) | (v[2] << 16) | ((uint32_t)v[3] << 24); memcpy(&f, &bits, 4); }
        CHECK(v && l == 4 && f == 1234.5f, "f32 key: IEEE-754 little-endian");
    }
    CHECK(state_dropped_seen == 0, "nothing dropped for known keys with room");
    CHECK(off == tx_len, "exactly one frame");
}

static void test_state_unknown_key_never_on_wire(void)
{
    uint8_t buf[16], p[512]; uint16_t pl = 0; size_t off = 0;
    reset(); m6_bind();
    state_put_unknown = true;
    route(buf, frame(buf, ESP_CMD_GET_STATE, 0, 0), 0);
    CHECK(take(&off, p, &pl) == ESP_RSP_STATE, "STATE still answered");
    CHECK(tlv_find(p, pl, 0xEE, 0) == NULL, "a key outside the table is not put on the wire");
    CHECK(tlv_find(p, pl, (uint8_t)(ESP_KEY_CH_BASE(0) + ESP_KEY_CH_POSITION), 0) == NULL &&
          tlv_find(p, pl, ESP_KEY_TRIG_VOLTS, 0) == NULL && tlv_find(p, pl, ESP_KEY_SG_FREQ, 0) == NULL,
          "nor is a RESERVED key this firmware does not have");
    CHECK(tlv_well_formed(p, pl), "and the rest stays well-formed");
    CHECK(state_dropped_seen == 4, "every drop is counted");
}

static void test_state_writer_respects_capacity(void)
{
    struct { uint8_t buf[8]; uint8_t canary[8]; } mem;
    esp_state_writer_t w = { mem.buf, sizeof(mem.buf), 0, 0 };
    memset(&mem, 0x5A, sizeof(mem));
    esp_state_put_int(&w, ESP_KEY_SAMPLE_RATE, 1);      /* 6 B: fits */
    esp_state_put_int(&w, ESP_KEY_SAMPLE_RATE, 2);      /* 6 more: does not */
    esp_state_put_int(&w, ESP_KEY_MODE, 1);             /* 3 more: does not (6 + 3 > 8) */
    CHECK(w.len == 6, "only whole entries that fit are written");
    CHECK(w.dropped == 2, "entries that do not fit are counted, not truncated");
    {
        bool intact = true;
        for (int i = 0; i < 8; i++) if (mem.canary[i] != 0x5A) intact = false;
        CHECK(intact, "nothing written past the buffer");
    }
}

static void test_get_state_args(void)
{
    uint8_t buf[16], p[64]; uint16_t pl = 0; size_t off = 0; uint8_t one = 0;
    reset(); m6_bind();
    route(buf, frame(buf, ESP_CMD_GET_STATE, &one, 1), 0);
    CHECK(take(&off, p, &pl) == ESP_RSP_NAK && p[0] == ESP_ERR_BAD_LENGTH, "GET_STATE with a payload: BAD_LENGTH");
    reset();
    off = 0;
    route(buf, frame(buf, ESP_CMD_GET_STATE, 0, 0), 0);
    CHECK(take(&off, p, &pl) == ESP_RSP_NAK && p[0] == ESP_ERR_UNSUPPORTED, "no state provider: UNSUPPORTED");
}

static void test_set_mode(void)
{
    uint8_t buf[16], p[512]; uint16_t pl = 0; size_t off = 0; uint8_t m;
    reset(); m6_bind();
    m = 2;
    route(buf, frame(buf, ESP_CMD_SET_MODE, &m, 1), 0);
    CHECK(mode_calls == 1 && mode_seen == 2, "mode setter called with the mode");
    CHECK(take(&off, p, &pl) == ESP_RSP_STATE && state_calls == 1, "a switch that took is answered with STATE");

    reset(); m6_bind(); off = 0;
    m = 4;
    route(buf, frame(buf, ESP_CMD_SET_MODE, &m, 1), 0);
    CHECK(take(&off, p, &pl) == ESP_RSP_NAK && p[0] == ESP_ERR_BAD_ARG, "mode 4: BAD_ARG");
    CHECK(mode_calls == 0, "and the setter never ran");

    reset(); m6_bind(); off = 0;
    route(buf, frame(buf, ESP_CMD_SET_MODE, 0, 0), 0);
    CHECK(take(&off, p, &pl) == ESP_RSP_NAK && p[0] == ESP_ERR_BAD_LENGTH, "SET_MODE without a mode: BAD_LENGTH");

    reset(); m6_bind(); off = 0;
    mode_result = ESP_APPLY_BUSY;
    m = 1;
    route(buf, frame(buf, ESP_CMD_SET_MODE, &m, 1), 0);
    CHECK(take(&off, p, &pl) == ESP_RSP_NAK && p[0] == ESP_ERR_NOT_READY, "a switch that did not take: NAK NOT_READY");
    CHECK(state_calls == 0 && off == tx_len, "and no STATE follows the NAK");

    reset(); off = 0;
    m = 1;
    route(buf, frame(buf, ESP_CMD_SET_MODE, &m, 1), 0);
    CHECK(take(&off, p, &pl) == ESP_RSP_NAK && p[0] == ESP_ERR_UNSUPPORTED, "no mode setter: UNSUPPORTED");
}

static void test_set_param_decoding(void)
{
    uint8_t buf[32], p[512], q[8]; uint16_t pl = 0; size_t off = 0;

    reset(); m6_bind();
    q[0] = ESP_KEY_THEME; q[1] = 3;
    route(buf, frame(buf, ESP_CMD_SET_PARAM, q, 2), 0);
    CHECK(param_calls == 1 && param_key_seen == ESP_KEY_THEME && param_seen.i == 3, "u8 value decoded");
    CHECK(take(&off, p, &pl) == ESP_RSP_STATE, "a write that took is answered with STATE");

    reset(); m6_bind(); off = 0;
    q[0] = ESP_KEY_TRIG_LEVEL; q[1] = (uint8_t)(-37 & 0xFF); q[2] = (uint8_t)((-37 >> 8) & 0xFF);
    route(buf, frame(buf, ESP_CMD_SET_PARAM, q, 3), 0);
    CHECK(param_calls == 1 && param_seen.i == -37, "i16 value sign-extended");

    reset(); m6_bind(); off = 0;
    {
        float f = 1234.5f; uint32_t bits;
        memcpy(&bits, &f, 4);
        q[0] = TEST_KEY_F32; q[1] = (uint8_t)bits; q[2] = (uint8_t)(bits >> 8);
        q[3] = (uint8_t)(bits >> 16); q[4] = (uint8_t)(bits >> 24);
        route(buf, frame(buf, ESP_CMD_SET_PARAM, q, 5), 0);
        CHECK(param_calls == 1 && param_seen.f == 1234.5f, "f32 value decoded");
    }

    reset(); m6_bind(); off = 0;
    q[0] = ESP_KEY_READOUT; q[1] = 2;
    route(buf, frame(buf, ESP_CMD_SET_PARAM, q, 2), 0);
    CHECK(param_calls == 1 && param_key_seen == ESP_KEY_READOUT && param_seen.i == 2, "readout preset written");

    reset(); m6_bind(); off = 0;
    q[0] = (uint8_t)(ESP_KEY_CH_BASE(1) + ESP_KEY_CH_VDIV); q[1] = 9;
    route(buf, frame(buf, ESP_CMD_SET_PARAM, q, 2), 0);
    CHECK(param_calls == 1 && param_key_seen == ESP_KEY_CH_BASE(1) + ESP_KEY_CH_VDIV, "CH2 key passed through");

    reset(); m6_bind(); off = 0;
    q[0] = ESP_KEY_TRIG_X;                  /* i32: our FPGA design goes to -57184 */
    q[1] = 0xA0; q[2] = 0x20; q[3] = 0xFF; q[4] = 0xFF;
    route(buf, frame(buf, ESP_CMD_SET_PARAM, q, 5), 0);
    CHECK(param_calls == 1 && param_key_seen == ESP_KEY_TRIG_X && param_seen.i == -57184,
          "i32 below -32768 decoded little-endian");
}

static void test_set_param_rejections(void)
{
    uint8_t buf[32], p[64], q[8]; uint16_t pl = 0; size_t off = 0;

    reset(); m6_bind();
    q[0] = 0xEE; q[1] = 1;
    route(buf, frame(buf, ESP_CMD_SET_PARAM, q, 2), 0);
    CHECK(take(&off, p, &pl) == ESP_RSP_NAK && p[0] == ESP_ERR_UNKNOWN_KEY, "unknown key: UNKNOWN_KEY");

    off = 0; tx_len = 0;
    q[0] = ESP_KEY_MODE; q[1] = 1;
    route(buf, frame(buf, ESP_CMD_SET_PARAM, q, 2), 0);
    CHECK(take(&off, p, &pl) == ESP_RSP_NAK && p[0] == ESP_ERR_READ_ONLY, "mode via SET_PARAM: READ_ONLY");

    off = 0; tx_len = 0;
    q[0] = ESP_KEY_SAMPLE_RATE; q[1] = 1; q[2] = 0; q[3] = 0; q[4] = 0;
    route(buf, frame(buf, ESP_CMD_SET_PARAM, q, 5), 0);
    CHECK(take(&off, p, &pl) == ESP_RSP_NAK && p[0] == ESP_ERR_READ_ONLY, "a measured rate is not writable");

    off = 0; tx_len = 0;
    q[0] = (uint8_t)(ESP_KEY_CH_BASE(0) + ESP_KEY_CH_UV_PER_DIV); q[1] = 1; q[2] = 0; q[3] = 0; q[4] = 0;
    route(buf, frame(buf, ESP_CMD_SET_PARAM, q, 5), 0);
    CHECK(take(&off, p, &pl) == ESP_RSP_NAK && p[0] == ESP_ERR_READ_ONLY, "a measured gain is not writable");

    off = 0; tx_len = 0;
    q[0] = ESP_KEY_TRIG_STATE; q[1] = 0;
    route(buf, frame(buf, ESP_CMD_SET_PARAM, q, 2), 0);
    CHECK(take(&off, p, &pl) == ESP_RSP_NAK && p[0] == ESP_ERR_READ_ONLY, "the trigger state is reported, not set");

    /* RESERVED keys: another build has them, this one does not. A write is
     * UNKNOWN_KEY whatever the length, never decoded as some other key. */
    off = 0; tx_len = 0;
    q[0] = (uint8_t)(ESP_KEY_CH_BASE(1) + ESP_KEY_CH_POSITION); q[1] = 0; q[2] = 0;
    route(buf, frame(buf, ESP_CMD_SET_PARAM, q, 3), 0);
    CHECK(take(&off, p, &pl) == ESP_RSP_NAK && p[0] == ESP_ERR_UNKNOWN_KEY, "reserved chN.position: UNKNOWN_KEY");

    off = 0; tx_len = 0;
    q[0] = ESP_KEY_TRIG_VOLTS; q[1] = 0; q[2] = 0; q[3] = 0; q[4] = 0;
    route(buf, frame(buf, ESP_CMD_SET_PARAM, q, 5), 0);
    CHECK(take(&off, p, &pl) == ESP_RSP_NAK && p[0] == ESP_ERR_UNKNOWN_KEY, "reserved trig.volts: UNKNOWN_KEY");

    off = 0; tx_len = 0;
    q[0] = ESP_KEY_SG_OUTPUT; q[1] = 1;
    route(buf, frame(buf, ESP_CMD_SET_PARAM, q, 2), 0);
    CHECK(take(&off, p, &pl) == ESP_RSP_NAK && p[0] == ESP_ERR_UNKNOWN_KEY, "reserved sg.output: UNKNOWN_KEY");

    off = 0; tx_len = 0;
    q[0] = ESP_KEY_THEME; q[1] = 1; q[2] = 0;
    route(buf, frame(buf, ESP_CMD_SET_PARAM, q, 3), 0);
    CHECK(take(&off, p, &pl) == ESP_RSP_NAK && p[0] == ESP_ERR_BAD_LENGTH, "u8 key with two value bytes: BAD_LENGTH");

    off = 0; tx_len = 0;
    q[0] = ESP_KEY_TRIG_LEVEL; q[1] = 1;
    route(buf, frame(buf, ESP_CMD_SET_PARAM, q, 2), 0);
    CHECK(take(&off, p, &pl) == ESP_RSP_NAK && p[0] == ESP_ERR_BAD_LENGTH, "i16 key with one value byte: BAD_LENGTH");

    off = 0; tx_len = 0;
    q[0] = TEST_KEY_F32; q[1] = 1;
    route(buf, frame(buf, ESP_CMD_SET_PARAM, q, 2), 0);
    CHECK(take(&off, p, &pl) == ESP_RSP_NAK && p[0] == ESP_ERR_BAD_LENGTH, "f32 key with one value byte: BAD_LENGTH");

    off = 0; tx_len = 0;
    route(buf, frame(buf, ESP_CMD_SET_PARAM, 0, 0), 0);
    CHECK(take(&off, p, &pl) == ESP_RSP_NAK && p[0] == ESP_ERR_BAD_LENGTH, "empty SET_PARAM: BAD_LENGTH");

    {
        const uint32_t nan_bits = 0x7FC00000u, inf_bits = 0x7F800000u;
        off = 0; tx_len = 0;
        q[0] = TEST_KEY_F32; memcpy(q + 1, &nan_bits, 4);
        route(buf, frame(buf, ESP_CMD_SET_PARAM, q, 5), 0);
        CHECK(take(&off, p, &pl) == ESP_RSP_NAK && p[0] == ESP_ERR_BAD_ARG, "NaN: BAD_ARG");

        off = 0; tx_len = 0;
        q[0] = TEST_KEY_F32; memcpy(q + 1, &inf_bits, 4);
        route(buf, frame(buf, ESP_CMD_SET_PARAM, q, 5), 0);
        CHECK(take(&off, p, &pl) == ESP_RSP_NAK && p[0] == ESP_ERR_BAD_ARG, "inf: BAD_ARG");
    }

    CHECK(param_calls == 0, "no rejected write ever reached the setter");
    CHECK(state_calls == 0, "and no rejection was followed by a STATE");
}

static void test_set_param_failures_map_to_naks(void)
{
    static const struct { esp_apply_result_t r; uint8_t nak; } map[] = {
        { ESP_APPLY_BAD_ARG,     ESP_ERR_BAD_ARG },
        { ESP_APPLY_WRONG_MODE,  ESP_ERR_UNSUPPORTED_IN_MODE },
        { ESP_APPLY_HW_REFUSED,  ESP_ERR_HW_REFUSED },
        { ESP_APPLY_BUSY,        ESP_ERR_NOT_READY },
        { ESP_APPLY_UNSUPPORTED, ESP_ERR_UNSUPPORTED },
        { ESP_APPLY_UNKNOWN,     ESP_ERR_UNKNOWN_KEY },
        { ESP_APPLY_TIMED_OUT,   ESP_ERR_OUTCOME_UNKNOWN },
    };
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        uint8_t buf[32], p[64], q[2] = { ESP_KEY_THEME, 1 }; uint16_t pl = 0; size_t off = 0;
        char msg[96];
        reset(); m6_bind();
        param_result = map[i].r;
        route(buf, frame(buf, ESP_CMD_SET_PARAM, q, 2), 0);
        snprintf(msg, sizeof(msg), "apply result %d answered with NAK 0x%02X", (int)map[i].r, map[i].nak);
        CHECK(take(&off, p, &pl) == ESP_RSP_NAK && pl == 1 && p[0] == map[i].nak, msg);
        CHECK(state_calls == 0 && off == tx_len, "a failed write is never followed by STATE");
    }
}

static void test_action(void)
{
    uint8_t buf[16], p[64], q[2]; uint16_t pl = 0; size_t off = 0;
    reset(); m6_bind();
    q[0] = ESP_ACT_SETTINGS_SAVE; q[1] = 0;
    route(buf, frame(buf, ESP_CMD_ACTION, q, 2), 0);
    CHECK(action_calls == 1 && action_seen == ESP_ACT_SETTINGS_SAVE, "action handler called");
    CHECK(take(&off, p, &pl) == ESP_RSP_ACK, "an action that ran is ACKed");

    reset(); m6_bind(); off = 0;
    q[0] = 0x7E; q[1] = 0;
    route(buf, frame(buf, ESP_CMD_ACTION, q, 2), 0);
    CHECK(take(&off, p, &pl) == ESP_RSP_NAK && p[0] == ESP_ERR_UNKNOWN_KEY, "unknown action: UNKNOWN_KEY");
    CHECK(action_calls == 0, "and the handler never saw it");

    reset(); m6_bind(); off = 0;
    q[0] = ESP_ACT_METER_RESET;
    route(buf, frame(buf, ESP_CMD_ACTION, q, 1), 0);
    CHECK(take(&off, p, &pl) == ESP_RSP_NAK && p[0] == ESP_ERR_BAD_LENGTH, "action without arg byte: BAD_LENGTH");

    reset(); m6_bind(); off = 0;
    action_result = ESP_APPLY_WRONG_MODE;
    q[0] = ESP_ACT_METER_RESET; q[1] = 0;
    route(buf, frame(buf, ESP_CMD_ACTION, q, 2), 0);
    CHECK(take(&off, p, &pl) == ESP_RSP_NAK && p[0] == ESP_ERR_UNSUPPORTED_IN_MODE, "action refused: NAK, not ACK");
}

static void test_key_table_contract(void)
{
    uint8_t type = 0; bool rw = true;
    static const uint8_t ro[] = {
        ESP_KEY_MODE, ESP_KEY_TIMEBASE_HW, ESP_KEY_SAMPLE_RATE, ESP_KEY_RATE_TIER,
        ESP_KEY_COUNTS_PER_DIV, ESP_KEY_TRIG_CODE, ESP_KEY_FRAME_GEN, ESP_KEY_TRIG_STATE,
    };
    for (size_t i = 0; i < sizeof(ro); i++) {
        CHECK(esp_comm_key_info(ro[i], &type, &rw) && !rw, "measured / derived keys are read-only");
    }
    for (uint8_t c = 0; c < 2; c++) {
        const uint8_t b = ESP_KEY_CH_BASE(c);
        CHECK(esp_comm_key_info((uint8_t)(b + ESP_KEY_CH_VDIV), &type, &rw) && rw && type == ESP_VT_U8, "chN.vdiv u8 RW");
        CHECK(esp_comm_key_info((uint8_t)(b + ESP_KEY_CH_UV_PER_DIV), &type, &rw) && !rw && type == ESP_VT_U32, "chN.uv_per_div u32 RO");
        CHECK(esp_comm_key_info((uint8_t)(b + ESP_KEY_CH_VDIV_TIER), &type, &rw) && !rw, "chN.vdiv_tier RO");
        CHECK(!esp_comm_key_info((uint8_t)(b + ESP_KEY_CH_POSITION), 0, 0), "chN.position RESERVED: not in this table");
        CHECK(!esp_comm_key_info((uint8_t)(b + ESP_KEY_CH_ZERO), 0, 0), "chN.zero RESERVED: not in this table");
    }
    CHECK(!esp_comm_key_info(ESP_KEY_TRIG_VOLTS, 0, 0), "trig.volts RESERVED: not in this table");
    for (uint8_t k = ESP_KEY_SG_WAVE; k <= ESP_KEY_SG_FREQ_ACTUAL; k++)
        CHECK(!esp_comm_key_info(k, 0, 0), "generator keys 0x40..0x46 RESERVED: not in this table");
    CHECK(esp_comm_key_info(ESP_KEY_TRIG_LEVEL, &type, &rw) && rw && type == ESP_VT_I16, "trig.level i16 RW");
    CHECK(esp_comm_key_info(ESP_KEY_TRIG_STATE, &type, &rw) && !rw && type == ESP_VT_U8, "trig.state u8 RO");
    CHECK(esp_comm_key_info(ESP_KEY_READOUT, &type, &rw) && rw && type == ESP_VT_U8, "readout u8 RW");
    CHECK(!esp_comm_key_info(0x00, 0, 0) && !esp_comm_key_info(0xFF, 0, 0), "0x00 and 0xFF are not keys");
    CHECK(esp_comm_vtype_size(ESP_VT_U8) == 1 && esp_comm_vtype_size(ESP_VT_I16) == 2 &&
          esp_comm_vtype_size(ESP_VT_U16) == 2 && esp_comm_vtype_size(ESP_VT_U32) == 4 &&
          esp_comm_vtype_size(ESP_VT_F32) == 4 && esp_comm_vtype_size(ESP_VT_I32) == 4 && esp_comm_vtype_size(0) == 0, "type sizes");
}

int main(void)
{
    printf("test_remote_proto\n");
    test_text_passes_through_untouched();
    test_frame_between_text_keeps_order();
    test_frame_split_across_usb_packets();
    test_status_v1_layout();
    test_status_reflects_live_state();
    test_ping_reports_bound_version();
    test_bad_checksum_is_answered();
    test_oversize_frame_is_swallowed();
    test_truncated_frame_times_out_and_shell_recovers();
    test_route_expires_stale_frame_itself();
    test_stubs_do_not_claim_success();
    test_unknown_command();
    test_button_injection();
    test_block_and_byte_writers_agree();
    test_get_meter();
    test_long_version_is_capped();
    test_oversize_then_silence_does_not_deafen_shell();
    test_touch_refreshes_open_frame_only();
    test_waveform_layout();
    test_waveform_both_channels_one_capture();
    test_waveform_refusals();
    test_waveform_lying_provider_is_refused();
    test_waveform_args();
    test_waveform_all_or_nothing();
    test_waveform_flags_are_derived();
    test_waveform_byte_writer_agrees();
    test_get_state_tlv();
    test_state_unknown_key_never_on_wire();
    test_state_writer_respects_capacity();
    test_get_state_args();
    test_set_mode();
    test_set_param_decoding();
    test_set_param_rejections();
    test_set_param_failures_map_to_naks();
    test_action();
    test_key_table_contract();
    printf("%d/%d checks passed\n", checks - failures, checks);
    return failures ? 1 : 0;
}
