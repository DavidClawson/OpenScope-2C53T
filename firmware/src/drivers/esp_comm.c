/*
 * ESP32 Communication Protocol — GD32F307 side
 *
 * Receives commands from ESP32 over UART, dispatches to handlers,
 * sends responses. Handles module transfers and firmware staging.
 */

#include "esp_comm.h"
#include <string.h>

#ifndef ESP_COMM_TRANSFER_STUBS
#define ESP_COMM_TRANSFER_STUBS 0
#endif

/* ─── Receiver state machine ─── */

typedef enum {
    RX_WAIT_SYNC = 0,
    RX_WAIT_CMD,
    RX_WAIT_LEN_HI,
    RX_WAIT_LEN_LO,
    RX_WAIT_PAYLOAD,
    RX_WAIT_CHECKSUM,
} rx_state_t;

static rx_state_t rx_state = RX_WAIT_SYNC;
static esp_packet_t rx_packet;
static uint16_t rx_payload_idx = 0;
static uint8_t rx_checksum_acc = 0;

/* Oversize frame: swallow the bytes it announced (plus checksum) instead of
 * letting them fall through to whatever shares the stream. Bounded by the
 * inter-byte gap timeout, so a lying length cannot deafen the shell. */
static uint32_t rx_discard = 0;
static uint32_t rx_last_ms = 0;
static esp_rx_stats_t rx_stats;

typedef enum {
    RX_NONE = 0,        /* byte consumed, nothing complete */
    RX_PACKET,          /* complete frame, checksum good */
    RX_BAD_CHECKSUM,    /* complete frame, checksum bad */
    RX_BAD_LENGTH,      /* header announced > ESP_MAX_PAYLOAD */
} rx_result_t;

#if ESP_COMM_TRANSFER_STUBS
/* ─── Transfer state ─── */

typedef struct {
    bool     active;
    bool     is_firmware;       /* true=firmware, false=module */
    uint8_t  slot;              /* module slot (0-3) */
    uint32_t total_size;
    uint32_t received;
    uint32_t flash_offset;      /* current write position in SPI flash */
} transfer_state_t;

static transfer_state_t transfer = {0};

/* Module slot metadata */
static module_slot_info_t modules[ESP_MODULE_SLOT_COUNT];
#endif /* ESP_COMM_TRANSFER_STUBS */

/* UART write function (set by caller) */
static esp_write_fn uart_write = 0;
static esp_write_block_fn block_write = 0;
static esp_status_fn status_provider = 0;
static esp_button_fn button_injector = 0;
static esp_meter_fn meter_provider = 0;
static esp_wave_fn wave_provider = 0;
static esp_state_fn state_provider = 0;
static esp_mode_fn mode_setter = 0;
static esp_param_fn param_setter = 0;
static esp_action_fn action_handler = 0;

/* Reported only when no status provider is bound (host tests, bare ESP32
 * bring-up). The firmware binds the real build string. */
static const char fw_version[] = "0.0.0-unbound";

/* ─── Checksum ─── */

uint8_t esp_comm_checksum(const uint8_t *data, uint16_t len)
{
    uint8_t chk = 0;
    uint16_t i;
    if (!data) return 0;
    for (i = 0; i < len; i++)
        chk ^= data[i];
    return chk;
}

/* ─── Init ─── */

void esp_comm_init(void)
{
    rx_state = RX_WAIT_SYNC;
    rx_discard = 0;
    memset(&rx_stats, 0, sizeof(rx_stats));
    memset(&rx_packet, 0, sizeof(rx_packet));
#if ESP_COMM_TRANSFER_STUBS
    memset(&transfer, 0, sizeof(transfer));
    memset(modules, 0, sizeof(modules));
#endif
}

void esp_comm_set_writer(esp_write_fn fn)
{
    uart_write = fn;
}

void esp_comm_set_block_writer(esp_write_block_fn fn)
{
    block_write = fn;
}

void esp_comm_set_status_provider(esp_status_fn fn)
{
    status_provider = fn;
}

void esp_comm_set_button_injector(esp_button_fn fn)
{
    button_injector = fn;
}

void esp_comm_set_meter_provider(esp_meter_fn fn)
{
    meter_provider = fn;
}

void esp_comm_set_waveform_provider(esp_wave_fn fn)
{
    wave_provider = fn;
}

void esp_comm_set_state_provider(esp_state_fn fn)
{
    state_provider = fn;
}

void esp_comm_set_mode_setter(esp_mode_fn fn)
{
    mode_setter = fn;
}

void esp_comm_set_param_setter(esp_param_fn fn)
{
    param_setter = fn;
}

void esp_comm_set_action_handler(esp_action_fn fn)
{
    action_handler = fn;
}

void esp_comm_get_rx_stats(esp_rx_stats_t *out)
{
    *out = rx_stats;
}

/* ─── Packet receiver (byte-at-a-time state machine) ─── */

static rx_result_t rx_step(uint8_t byte)
{
    if (rx_discard > 0) {
        rx_discard--;
        return RX_NONE;
    }

    switch (rx_state) {
    case RX_WAIT_SYNC:
        if (byte == ESP_SYNC_BYTE) {
            rx_state = RX_WAIT_CMD;
            rx_checksum_acc = 0;
        }
        return RX_NONE;

    case RX_WAIT_CMD:
        rx_packet.cmd = byte;
        rx_checksum_acc ^= byte;
        rx_state = RX_WAIT_LEN_HI;
        return RX_NONE;

    case RX_WAIT_LEN_HI:
        rx_packet.payload_len = (uint16_t)(byte << 8);
        rx_checksum_acc ^= byte;
        rx_state = RX_WAIT_LEN_LO;
        return RX_NONE;

    case RX_WAIT_LEN_LO:
        rx_packet.payload_len |= byte;
        rx_checksum_acc ^= byte;
        rx_payload_idx = 0;

        if (rx_packet.payload_len > ESP_MAX_PAYLOAD) {
            /* Receive-only cap (§2.2/§3.5): responses may be larger. Eat
             * the rest of this frame so it cannot leak into the shell. */
            rx_discard = (uint32_t)rx_packet.payload_len + ESP_CHECKSUM_SIZE;
            rx_state = RX_WAIT_SYNC;
            rx_stats.bad_length++;
            return RX_BAD_LENGTH;
        }
        rx_state = (rx_packet.payload_len == 0) ? RX_WAIT_CHECKSUM
                                                : RX_WAIT_PAYLOAD;
        return RX_NONE;

    case RX_WAIT_PAYLOAD:
        rx_packet.payload[rx_payload_idx++] = byte;
        rx_checksum_acc ^= byte;
        if (rx_payload_idx >= rx_packet.payload_len)
            rx_state = RX_WAIT_CHECKSUM;
        return RX_NONE;

    case RX_WAIT_CHECKSUM:
        rx_state = RX_WAIT_SYNC;
        rx_packet.valid = (byte == rx_checksum_acc);
        if (rx_packet.valid) {
            rx_stats.frames_ok++;
            return RX_PACKET;
        }
        rx_stats.bad_checksum++;
        return RX_BAD_CHECKSUM;
    }

    rx_state = RX_WAIT_SYNC;
    return RX_NONE;
}

bool esp_comm_receive_byte(uint8_t byte)
{
    return rx_step(byte) == RX_PACKET;
}

bool esp_comm_rx_in_frame(void)
{
    return rx_state != RX_WAIT_SYNC || rx_discard > 0;
}

void esp_comm_rx_touch(uint32_t now_ms)
{
    if (esp_comm_rx_in_frame())
        rx_last_ms = now_ms;
}

bool esp_comm_rx_poll(uint32_t now_ms)
{
    if (!esp_comm_rx_in_frame())
        return false;
    if ((uint32_t)(now_ms - rx_last_ms) < ESP_RX_GAP_MS)
        return false;
    rx_state = RX_WAIT_SYNC;
    rx_discard = 0;
    rx_stats.gap_timeouts++;
    /* Deliberately silent. The protocol has no request ids, so a reply
     * nobody is waiting for would be taken by the host as the answer to its
     * NEXT request. The host that abandoned this frame has already timed
     * out; the counter (usbstat) is the record. */
    return true;
}

void esp_comm_route(const uint8_t *data, uint16_t len, uint32_t now_ms,
                    esp_passthrough_fn passthrough, void *ctx)
{
    uint16_t run_start = 0;
    uint16_t i;

    (void)esp_comm_rx_poll(now_ms);

    for (i = 0; i < len; i++) {
        uint8_t b = data[i];

        if (!esp_comm_rx_in_frame() && b != ESP_SYNC_BYTE)
            continue;                       /* belongs to the passthrough run */

        /* Flush the text that preceded this frame byte, in order. */
        if (i > run_start && passthrough)
            passthrough(data + run_start, (uint16_t)(i - run_start), ctx);
        run_start = (uint16_t)(i + 1);

        rx_last_ms = now_ms;
        switch (rx_step(b)) {
        case RX_PACKET:       esp_comm_process(&rx_packet); break;
        case RX_BAD_CHECKSUM: esp_comm_send_nak(ESP_ERR_BAD_CHECKSUM); break;
        case RX_BAD_LENGTH:   esp_comm_send_nak(ESP_ERR_BAD_LENGTH); break;
        case RX_NONE:         break;
        }
    }
    if (len > run_start && passthrough)
        passthrough(data + run_start, (uint16_t)(len - run_start), ctx);
}

const esp_packet_t *esp_comm_get_packet(void)
{
    return &rx_packet;
}

/* ─── Packet sender ─── */

/* One frame whose payload is two parts sent back to back (a header built on
 * the stack and samples that live elsewhere), so a 1 KB record is never
 * copied a second time just to sit behind its header. RAM is ~1.5 KB from
 * full: there is no room for a contiguous 1048-byte response buffer. */
static void send_frame2(uint8_t cmd, const uint8_t *a, uint16_t alen,
                        const uint8_t *b, uint16_t blen)
{
    uint16_t len = (uint16_t)(alen + blen);
    uint8_t hdr[ESP_HEADER_SIZE] = {
        ESP_SYNC_BYTE, cmd, (uint8_t)(len >> 8), (uint8_t)(len & 0xFF)
    };
    uint8_t chk = (uint8_t)(cmd ^ hdr[2] ^ hdr[3]) ^ esp_comm_checksum(a, alen)
                                                  ^ esp_comm_checksum(b, blen);

    if (block_write) {
        /* One task writes the whole frame: nothing else can interleave. */
        block_write(hdr, ESP_HEADER_SIZE);
        if (alen)
            block_write(a, alen);
        if (blen)
            block_write(b, blen);
        block_write(&chk, ESP_CHECKSUM_SIZE);
        return;
    }
    if (!uart_write) return;

    uint16_t i;
    for (i = 0; i < ESP_HEADER_SIZE; i++)
        uart_write(hdr[i]);
    for (i = 0; i < alen; i++)
        uart_write(a[i]);
    for (i = 0; i < blen; i++)
        uart_write(b[i]);
    uart_write(chk);
}

void esp_comm_send_response(uint8_t cmd, const uint8_t *payload, uint16_t len)
{
    send_frame2(cmd, payload, len, 0, 0);
}

void esp_comm_send_ack(void)
{
    esp_comm_send_response(ESP_RSP_ACK, 0, 0);
}

void esp_comm_send_nak(uint8_t error_code)
{
    esp_comm_send_response(ESP_RSP_NAK, &error_code, 1);
}

bool esp_comm_transfer_active(void)
{
#if ESP_COMM_TRANSFER_STUBS
    return transfer.active;
#else
    return false;   /* staging is not compiled in: RAM is ~1.5 KB from full */
#endif
}

/* ─── Command handlers ─── */

static void snapshot(esp_status_snapshot_t *st)
{
    memset(st, 0, sizeof(*st));
    st->fw_version = fw_version;
    if (status_provider)
        status_provider(st);
    if (!st->fw_version)
        st->fw_version = fw_version;
}

static uint8_t fw_version_len(const char *v)
{
    size_t n = strlen(v);
    return (uint8_t)(n > ESP_FW_VERSION_MAX ? ESP_FW_VERSION_MAX : n);
}

static void put_u16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static void handle_ping(const esp_packet_t *pkt)
{
    esp_status_snapshot_t st;
    (void)pkt;
    snapshot(&st);
    esp_comm_send_response(ESP_RSP_DATA, (const uint8_t *)st.fw_version,
                           fw_version_len(st.fw_version));
}

/* STATUS v1 — layout documented in esp_comm.h (ESP_STATUS_FIXED_LEN). */
static void handle_status(const esp_packet_t *pkt)
{
    esp_status_snapshot_t st;
    uint8_t out[ESP_STATUS_FIXED_LEN + ESP_FW_VERSION_MAX];
    uint8_t n;
    (void)pkt;

    snapshot(&st);
    n = fw_version_len(st.fw_version);
    out[0] = ESP_PROTO_VERSION;
    out[1] = st.current_mode;
    out[2] = st.battery_pct;
    out[3] = st.flags;
    put_u16(&out[4], st.battery_mv);
    put_u32(&out[6], st.uptime_ms);
    put_u32(&out[10], st.usb_tx_stalls);
    put_u16(&out[14], st.usb_heals);
    out[16] = n;
    memcpy(&out[ESP_STATUS_FIXED_LEN], st.fw_version, n);
    esp_comm_send_response(ESP_RSP_STATUS, out, (uint16_t)(ESP_STATUS_FIXED_LEN + n));
}

static void handle_button(const esp_packet_t *pkt)
{
    if (pkt->payload_len != 1) {
        esp_comm_send_nak(ESP_ERR_BAD_LENGTH);
        return;
    }
    if (pkt->payload[0] < ESP_BTN_CH1 || pkt->payload[0] > ESP_BTN_MENU_HOLD) {
        esp_comm_send_nak(ESP_ERR_BAD_ARG);
        return;
    }
    if (!button_injector) {
        esp_comm_send_nak(ESP_ERR_UNSUPPORTED);
        return;
    }
    /* ACK only once the press is really queued (§3.7: never report an
     * action that did not happen). */
    if (!button_injector(pkt->payload[0])) {
        esp_comm_send_nak(ESP_ERR_NOT_READY);
        return;
    }
    esp_comm_send_ack();
}

static uint8_t put_str(uint8_t *p, const char *str)
{
    size_t n = str ? strlen(str) : 0;
    if (n > 15) n = 15;
    p[0] = (uint8_t)n;
    if (n) memcpy(p + 1, str, n);
    return (uint8_t)(n + 1);
}

/* METER_FRAME v1 — layout in esp_comm.h (ESP_METER_FIXED_LEN). */
static void handle_get_meter(const esp_packet_t *pkt)
{
    esp_meter_snapshot_t m;
    uint8_t out[ESP_METER_FIXED_LEN + 32];
    uint16_t n = ESP_METER_FIXED_LEN - 1;   /* index of unit_len */
    uint32_t vbits;

    if (pkt->payload_len != 0) {
        esp_comm_send_nak(ESP_ERR_BAD_LENGTH);
        return;
    }
    if (!meter_provider) {
        esp_comm_send_nak(ESP_ERR_UNSUPPORTED);
        return;
    }
    memset(&m, 0, sizeof(m));
    switch (meter_provider(&m)) {
    case ESP_METER_OK:
        break;
    case ESP_METER_WRONG_MODE:
        esp_comm_send_nak(ESP_ERR_UNSUPPORTED_IN_MODE);   /* frozen, not live */
        return;
    default:
        esp_comm_send_nak(ESP_ERR_NOT_READY);             /* no reading yet: say so */
        return;
    }
    memcpy(&vbits, &m.value, sizeof(vbits));
    put_u32(&out[0], m.update_count);
    put_u32(&out[4], vbits);
    put_u16(&out[8], (uint16_t)m.raw_bcd);
    out[10] = m.decimal_pos;
    out[11] = m.result_class;
    out[12] = m.flags;
    out[13] = m.submode;
    out[14] = m.unit_variant;
    n = (uint16_t)(n + put_str(&out[n], m.unit));
    n = (uint16_t)(n + put_str(&out[n], m.display));
    esp_comm_send_response(ESP_RSP_METER_FRAME, out, n);
}

/* A measured number goes on the wire only with the confidence that makes it
 * one: MEASURED or PROVISIONAL, and non-zero. A value the tier disowns (NONE)
 * is zeroed rather than sent bare — derive the guard, do not trust the
 * provider to keep the number and its tier in agreement (scope_cal.c). */
static uint8_t tier_flag(uint8_t tier, uint32_t value, uint8_t measured, uint8_t provisional)
{
    if (value == 0)
        return 0;
    if (tier == ESP_TIER_MEASURED)
        return measured;
    if (tier == ESP_TIER_PROVISIONAL)
        return provisional;
    return 0;
}

static bool wave_channel_ok(const esp_wave_channel_t *ch)
{
    return ch->samples != 0 && ch->count != 0 && ch->count <= ESP_WAVE_MAX_SAMPLES;
}

static void send_wave_channel(const esp_wave_snapshot_t *w, uint8_t c)
{
    const esp_wave_channel_t *ch = &w->ch[c];
    uint8_t hdr[ESP_WAVE_HDR_LEN];
    uint8_t f = 0;      /* bit0 calibrated stays clear: no per-unit cal exists (§3.5) */
    uint8_t tb, vd;

    tb = w->timebase_disagrees ? 0      /* the rate belongs to a code not in force */
                               : tier_flag(w->timebase_tier, w->sample_rate_hz,
                                           ESP_WAVE_FLAG_TB_MEASURED,
                                           ESP_WAVE_FLAG_TB_PROVISIONAL);
    vd = tier_flag(ch->vdiv_tier, ch->uv_per_div,
                   ESP_WAVE_FLAG_VDIV_MEASURED, ESP_WAVE_FLAG_VDIV_PROVISIONAL);
    f |= tb | vd;
    if (w->time_ordered)       f |= ESP_WAVE_FLAG_TIME_ORDERED;
    if (w->timebase_disagrees) f |= ESP_WAVE_FLAG_TB_DISAGREES;

    put_u32(&hdr[0], w->frame_id);
    hdr[4] = c;
    hdr[5] = f;
    hdr[6] = w->timebase_idx;
    hdr[7] = ch->vdiv_idx;
    put_u16(&hdr[8], ch->count);
    put_u16(&hdr[10], ESP_WAVE_HDR_LEN);
    put_u32(&hdr[12], tb ? w->sample_rate_hz : 0);
    put_u32(&hdr[16], vd ? ch->uv_per_div : 0);
    put_u16(&hdr[20], w->counts_per_div);
    put_u16(&hdr[22], w->head_skip);
    send_frame2(ESP_RSP_WAVEFORM_FRAME, hdr, ESP_WAVE_HDR_LEN, ch->samples, ch->count);
}

/* WAVEFORM_FRAME v1 — layout in esp_comm.h (ESP_WAVE_HDR_LEN). */
static void handle_get_waveform(const esp_packet_t *pkt)
{
    esp_wave_snapshot_t w;
    uint8_t mask, c;

    if (pkt->payload_len != 1) {
        esp_comm_send_nak(ESP_ERR_BAD_LENGTH);
        return;
    }
    mask = pkt->payload[0];
    if (mask == 0 || (mask & (uint8_t)~ESP_WAVE_MASK_ALL) != 0) {
        esp_comm_send_nak(ESP_ERR_BAD_ARG);
        return;
    }
    if (!wave_provider) {
        esp_comm_send_nak(ESP_ERR_UNSUPPORTED);
        return;
    }
    memset(&w, 0, sizeof(w));
    switch (wave_provider(mask, &w)) {
    case ESP_WAVE_OK:
        break;
    case ESP_WAVE_WRONG_MODE:
        esp_comm_send_nak(ESP_ERR_UNSUPPORTED_IN_MODE);   /* buffers not live outside scope mode */
        return;
    case ESP_WAVE_BUSY:
        esp_comm_send_nak(ESP_ERR_NOT_READY);             /* no tear-free copy: retry */
        return;
    default:
        esp_comm_send_nak(ESP_ERR_NO_CAPTURE_DATA);       /* no capture yet: never the demo trace */
        return;
    }
    /* §2.3: the demo trace (or anything else that is not a capture) is
     * refused, not sent with a flag the host might ignore. A provider that
     * says OK and hands over a synthetic record is caught here. */
    if (w.synthetic || w.frame_id == 0) {
        esp_comm_send_nak(ESP_ERR_NO_CAPTURE_DATA);       /* refused whole: not a real record */
        return;
    }
    /* All or nothing: check every requested channel before the first byte
     * goes out, so a host never receives CH1 followed by a refusal. */
    for (c = 0; c < 2; c++) {
        if ((mask & (1u << c)) && !wave_channel_ok(&w.ch[c])) {
            esp_comm_send_nak(ESP_ERR_NO_CAPTURE_DATA);   /* a channel without a record */
            return;
        }
    }
    for (c = 0; c < 2; c++) {
        if (mask & (1u << c))
            send_wave_channel(&w, c);
    }
}

#if ESP_COMM_TRANSFER_STUBS
static void handle_module_start(const esp_packet_t *pkt)
{
    if (transfer.active) {
        esp_comm_send_nak(ESP_ERR_TRANSFER_ACTIVE);
        return;
    }
    if (pkt->payload_len < 5) {
        esp_comm_send_nak(ESP_ERR_BAD_LENGTH);
        return;
    }

    uint8_t slot = pkt->payload[0];
    uint32_t size = ((uint32_t)pkt->payload[1] << 24) |
                    ((uint32_t)pkt->payload[2] << 16) |
                    ((uint32_t)pkt->payload[3] << 8) |
                    (uint32_t)pkt->payload[4];

    if (slot >= ESP_MODULE_SLOT_COUNT) {
        esp_comm_send_nak(ESP_ERR_INVALID_SLOT);
        return;
    }
    if (size > ESP_MODULE_MAX_SIZE) {
        esp_comm_send_nak(ESP_ERR_FLASH_FULL);
        return;
    }

    transfer.active = true;
    transfer.is_firmware = false;
    transfer.slot = slot;
    transfer.total_size = size;
    transfer.received = 0;
    /* SPI flash offset: slot 0 at 0x100000, slot 1 at 0x200000, etc. */
    transfer.flash_offset = (uint32_t)(slot + 1) * 0x100000;

    /* TODO: erase SPI flash sector for this slot */

    esp_comm_send_ack();
}

static void handle_module_data(const esp_packet_t *pkt)
{
    if (!transfer.active || transfer.is_firmware) {
        esp_comm_send_nak(ESP_ERR_NOT_READY);
        return;
    }

    uint32_t remaining = transfer.total_size - transfer.received;
    uint16_t chunk = pkt->payload_len;
    if (chunk > remaining)
        chunk = (uint16_t)remaining;

    /* TODO: write pkt->payload[0..chunk-1] to SPI flash at
     * transfer.flash_offset + transfer.received */

    transfer.received += chunk;
    esp_comm_send_ack();
}

static void handle_module_end(const esp_packet_t *pkt)
{
    (void)pkt;
    if (!transfer.active || transfer.is_firmware) {
        esp_comm_send_nak(ESP_ERR_NOT_READY);
        return;
    }

    /* Mark module as installed */
    modules[transfer.slot].installed = true;
    modules[transfer.slot].size = transfer.received;

    /* Copy name from first bytes of module if available */
    strncpy(modules[transfer.slot].name, "Module",
            sizeof(modules[transfer.slot].name) - 1);
    strncpy(modules[transfer.slot].version, "1.0",
            sizeof(modules[transfer.slot].version) - 1);

    transfer.active = false;

    /* TODO: write module metadata to SPI flash index */

    esp_comm_send_ack();
}

static void handle_module_list(const esp_packet_t *pkt)
{
    (void)pkt;
    /* Send module slot info for all slots */
    esp_comm_send_response(ESP_RSP_MODULE_LIST,
                           (const uint8_t *)modules,
                           sizeof(modules));
}

static void handle_module_delete(const esp_packet_t *pkt)
{
    if (pkt->payload_len < 1) {
        esp_comm_send_nak(ESP_ERR_BAD_LENGTH);
        return;
    }
    uint8_t slot = pkt->payload[0];
    if (slot >= ESP_MODULE_SLOT_COUNT) {
        esp_comm_send_nak(ESP_ERR_INVALID_SLOT);
        return;
    }

    /* TODO: erase SPI flash for this slot */
    memset(&modules[slot], 0, sizeof(module_slot_info_t));
    esp_comm_send_ack();
}

static void handle_fw_update_start(const esp_packet_t *pkt)
{
    if (transfer.active) {
        esp_comm_send_nak(ESP_ERR_TRANSFER_ACTIVE);
        return;
    }
    if (pkt->payload_len < 4) {
        esp_comm_send_nak(ESP_ERR_BAD_LENGTH);
        return;
    }

    uint32_t size = ((uint32_t)pkt->payload[0] << 24) |
                    ((uint32_t)pkt->payload[1] << 16) |
                    ((uint32_t)pkt->payload[2] << 8) |
                    (uint32_t)pkt->payload[3];

    transfer.active = true;
    transfer.is_firmware = true;
    transfer.total_size = size;
    transfer.received = 0;
    /* Stage firmware in upper half of flash: 0x08080000 */
    transfer.flash_offset = 0x08080000;

    /* TODO: erase staging flash area */

    esp_comm_send_ack();
}

static void handle_fw_update_data(const esp_packet_t *pkt)
{
    if (!transfer.active || !transfer.is_firmware) {
        esp_comm_send_nak(ESP_ERR_NOT_READY);
        return;
    }

    uint32_t remaining = transfer.total_size - transfer.received;
    uint16_t chunk = pkt->payload_len;
    if (chunk > remaining)
        chunk = (uint16_t)remaining;

    /* TODO: write to staging flash at transfer.flash_offset + transfer.received */

    transfer.received += chunk;
    esp_comm_send_ack();
}

static void handle_fw_update_commit(const esp_packet_t *pkt)
{
    (void)pkt;
    if (!transfer.active || !transfer.is_firmware) {
        esp_comm_send_nak(ESP_ERR_NOT_READY);
        return;
    }

    if (transfer.received < transfer.total_size) {
        esp_comm_send_nak(ESP_ERR_BAD_LENGTH);
        return;
    }

    /* TODO: Write "update pending" flag to a known flash location.
     * The bootloader checks this flag on boot and copies
     * staged firmware to the active slot. */

    transfer.active = false;
    esp_comm_send_ack();

    /* TODO: NVIC_SystemReset() to reboot into bootloader */
}

#endif /* ESP_COMM_TRANSFER_STUBS */

/* ─── M6: remote control surface (esp_comm.h, remote_protocol.md §3.4) ─── */

/* The wire contract for every key: its type and whether a host may write it.
 * The encoder and the SET_PARAM decoder both read THIS table, so a value can
 * never go out, or be accepted, in a shape the header does not promise. */
#define KEY_RO 0u
#define KEY_RW 1u
#define CH_KEYS(ch) \
    { (uint8_t)(0x20u + 8u * (ch) + ESP_KEY_CH_ENABLED),    ESP_VT_U8,  KEY_RW }, \
    { (uint8_t)(0x20u + 8u * (ch) + ESP_KEY_CH_VDIV),       ESP_VT_U8,  KEY_RW }, \
    { (uint8_t)(0x20u + 8u * (ch) + ESP_KEY_CH_COUPLING),   ESP_VT_U8,  KEY_RW }, \
    { (uint8_t)(0x20u + 8u * (ch) + ESP_KEY_CH_PROBE),      ESP_VT_U8,  KEY_RW }, \
    { (uint8_t)(0x20u + 8u * (ch) + ESP_KEY_CH_UV_PER_DIV), ESP_VT_U32, KEY_RO }, \
    { (uint8_t)(0x20u + 8u * (ch) + ESP_KEY_CH_VDIV_TIER),  ESP_VT_U8,  KEY_RO }
    /* offsets 6 (position) and 7 (zero) are RESERVED: not in this firmware */

static const struct { uint8_t key, type, rw; } key_table[] = {
    { ESP_KEY_MODE,           ESP_VT_U8,  KEY_RO },
    { ESP_KEY_THEME,          ESP_VT_U8,  KEY_RW },
    { ESP_KEY_STARTUP,        ESP_VT_U8,  KEY_RW },
    { ESP_KEY_MATH,           ESP_VT_U8,  KEY_RW },
    { ESP_KEY_MATH_OP,        ESP_VT_U8,  KEY_RW },
    { ESP_KEY_PERSIST,        ESP_VT_U8,  KEY_RW },
    { ESP_KEY_FRAME_GEN,      ESP_VT_U32, KEY_RO },
    { ESP_KEY_TIMEBASE,       ESP_VT_U8,  KEY_RW },
    { ESP_KEY_TIMEBASE_HW,    ESP_VT_U8,  KEY_RO },
    { ESP_KEY_SAMPLE_RATE,    ESP_VT_U32, KEY_RO },
    { ESP_KEY_RATE_TIER,      ESP_VT_U8,  KEY_RO },
    { ESP_KEY_RUNNING,        ESP_VT_U8,  KEY_RW },
    { ESP_KEY_VIEW,           ESP_VT_U8,  KEY_RW },
    { ESP_KEY_GRATICULE,      ESP_VT_U8,  KEY_RW },
    { ESP_KEY_SOFTTRIG,       ESP_VT_U8,  KEY_RW },
    { ESP_KEY_COUNTS_PER_DIV, ESP_VT_U16, KEY_RO },
    { ESP_KEY_TRIG_MODE,      ESP_VT_U8,  KEY_RW },
    { ESP_KEY_TRIG_EDGE,      ESP_VT_U8,  KEY_RW },
    { ESP_KEY_TRIG_SOURCE,    ESP_VT_U8,  KEY_RW },
    { ESP_KEY_TRIG_LEVEL,     ESP_VT_I16, KEY_RW },
    { ESP_KEY_TRIG_X,         ESP_VT_I32, KEY_RW },
    { ESP_KEY_TRIG_CODE,      ESP_VT_U8,  KEY_RO },
    { ESP_KEY_ACTIVE_CH,      ESP_VT_U8,  KEY_RW },
    CH_KEYS(0u),
    CH_KEYS(1u),
    { ESP_KEY_METER_FUNCTION, ESP_VT_U8,  KEY_RW },
    { ESP_KEY_METER_LAYOUT,   ESP_VT_U8,  KEY_RW },
    { ESP_KEY_METER_REL,      ESP_VT_U8,  KEY_RW },
    { ESP_KEY_METER_HOLD,     ESP_VT_U8,  KEY_RW },
    /* 0x40..0x46 (generator) and 0x50 (trig.volts) are RESERVED: esp_comm.h */
    { ESP_KEY_TRIG_STATE,     ESP_VT_U8,  KEY_RO },
    { ESP_KEY_READOUT,        ESP_VT_U8,  KEY_RW },
#if defined(ESP_COMM_TEST_KEYS) && ESP_COMM_TEST_KEYS
    /* Host test only (test_remote_proto.c): no f32 key is writable in this
     * firmware yet, and the f32 decode and its NaN/inf guard must stay
     * covered for when one is. Never in a firmware build. */
    { 0xF0,                   ESP_VT_F32, KEY_RW },
#endif
};

uint8_t esp_comm_vtype_size(uint8_t type)
{
    switch (type) {
    case ESP_VT_U8:  return 1;
    case ESP_VT_I16:
    case ESP_VT_U16: return 2;
    case ESP_VT_U32:
    case ESP_VT_I32:
    case ESP_VT_F32: return 4;
    default:         return 0;
    }
}

bool esp_comm_key_info(uint8_t key, uint8_t *type, bool *writable)
{
    for (size_t i = 0; i < sizeof(key_table) / sizeof(key_table[0]); i++) {
        if (key_table[i].key != key)
            continue;
        if (type) *type = key_table[i].type;
        if (writable) *writable = key_table[i].rw == KEY_RW;
        return true;
    }
    return false;
}

static bool f32_finite(float f)
{
    uint32_t bits;
    memcpy(&bits, &f, sizeof(bits));
    return ((bits >> 23) & 0xFFu) != 0xFFu;     /* exponent all ones = inf or NaN */
}

static void state_put_raw(esp_state_writer_t *w, uint8_t key, uint8_t type, uint32_t bits)
{
    uint8_t n = esp_comm_vtype_size(type);
    if (n == 0 || (uint32_t)w->len + 2u + n > w->cap) {
        w->dropped++;
        return;
    }
    w->buf[w->len++] = key;
    w->buf[w->len++] = n;
    for (uint8_t i = 0; i < n; i++)
        w->buf[w->len++] = (uint8_t)(bits >> (8u * i));
}

void esp_state_put_int(esp_state_writer_t *w, uint8_t key, int32_t v)
{
    uint8_t type;
    if (!esp_comm_key_info(key, &type, 0)) {
        w->dropped++;
        return;
    }
    if (type == ESP_VT_F32) {
        esp_state_put_f32(w, key, (float)v);
        return;
    }
    state_put_raw(w, key, type, (uint32_t)v);
}

void esp_state_put_f32(esp_state_writer_t *w, uint8_t key, float v)
{
    uint8_t type;
    uint32_t bits;
    if (!esp_comm_key_info(key, &type, 0)) {
        w->dropped++;
        return;
    }
    if (type != ESP_VT_F32) {
        esp_state_put_int(w, key, (int32_t)v);
        return;
    }
    memcpy(&bits, &v, sizeof(bits));
    state_put_raw(w, key, type, bits);
}

/* STATE: the provider's view, read now. The buffer lives on this task's
 * stack for the duration of the send only. */
static void send_state(void)
{
    uint8_t out[ESP_STATE_MAX_LEN];
    esp_state_writer_t w = { out, sizeof(out), 0, 0 };

    if (!state_provider) {
        esp_comm_send_nak(ESP_ERR_UNSUPPORTED);
        return;
    }
    out[w.len++] = ESP_STATE_VERSION;
    state_provider(&w);
    esp_comm_send_response(ESP_RSP_STATE, out, w.len);
}

static uint8_t apply_nak(esp_apply_result_t r)
{
    switch (r) {
    case ESP_APPLY_BAD_ARG:     return ESP_ERR_BAD_ARG;
    case ESP_APPLY_WRONG_MODE:  return ESP_ERR_UNSUPPORTED_IN_MODE;
    case ESP_APPLY_HW_REFUSED:  return ESP_ERR_HW_REFUSED;
    case ESP_APPLY_BUSY:        return ESP_ERR_NOT_READY;
    case ESP_APPLY_UNSUPPORTED: return ESP_ERR_UNSUPPORTED;
    case ESP_APPLY_UNKNOWN:     return ESP_ERR_UNKNOWN_KEY;
    case ESP_APPLY_TIMED_OUT:   return ESP_ERR_OUTCOME_UNKNOWN;
    default:                    return ESP_ERR_NOT_READY;   /* never an ACK for an unknown outcome */
    }
}

static void handle_get_state(const esp_packet_t *pkt)
{
    if (pkt->payload_len != 0) {
        esp_comm_send_nak(ESP_ERR_BAD_LENGTH);
        return;
    }
    send_state();
}

static void handle_set_mode(const esp_packet_t *pkt)
{
    esp_apply_result_t r;
    if (pkt->payload_len != 1) {
        esp_comm_send_nak(ESP_ERR_BAD_LENGTH);
        return;
    }
    if (pkt->payload[0] > 3u) {             /* device_mode_t: scope meter siggen settings */
        esp_comm_send_nak(ESP_ERR_BAD_ARG);
        return;
    }
    if (!mode_setter || !state_provider) {
        esp_comm_send_nak(ESP_ERR_UNSUPPORTED);
        return;
    }
    r = mode_setter(pkt->payload[0]);
    if (r != ESP_APPLY_OK) {
        esp_comm_send_nak(apply_nak(r));
        return;
    }
    send_state();
}

static void handle_set_param(const esp_packet_t *pkt)
{
    uint8_t type, n;
    bool writable;
    uint32_t bits = 0;
    esp_value_t v = { 0, 0.0f };
    esp_apply_result_t r;

    if (pkt->payload_len < 1) {
        esp_comm_send_nak(ESP_ERR_BAD_LENGTH);
        return;
    }
    if (!esp_comm_key_info(pkt->payload[0], &type, &writable)) {
        esp_comm_send_nak(ESP_ERR_UNKNOWN_KEY);
        return;
    }
    if (!writable) {
        esp_comm_send_nak(ESP_ERR_READ_ONLY);
        return;
    }
    n = esp_comm_vtype_size(type);
    if (pkt->payload_len != (uint16_t)(1u + n)) {
        esp_comm_send_nak(ESP_ERR_BAD_LENGTH);
        return;
    }
    for (uint8_t i = 0; i < n; i++)
        bits |= (uint32_t)pkt->payload[1u + i] << (8u * i);
    switch (type) {
    case ESP_VT_U8:  v.i = (int32_t)(uint8_t)bits; break;
    case ESP_VT_I16: v.i = (int32_t)(int16_t)(uint16_t)bits; break;
    case ESP_VT_U16: v.i = (int32_t)(uint16_t)bits; break;
    case ESP_VT_U32:
    case ESP_VT_I32: v.i = (int32_t)bits; break;
    case ESP_VT_F32:
        memcpy(&v.f, &bits, sizeof(v.f));
        if (!f32_finite(v.f)) {
            esp_comm_send_nak(ESP_ERR_BAD_ARG);
            return;
        }
        break;
    default:
        esp_comm_send_nak(ESP_ERR_UNKNOWN_KEY);
        return;
    }
    if (!param_setter || !state_provider) {
        esp_comm_send_nak(ESP_ERR_UNSUPPORTED);
        return;
    }
    r = param_setter(pkt->payload[0], &v);
    if (r != ESP_APPLY_OK) {
        esp_comm_send_nak(apply_nak(r));
        return;
    }
    send_state();
}

static void handle_action(const esp_packet_t *pkt)
{
    esp_apply_result_t r;
    if (pkt->payload_len != 2) {
        esp_comm_send_nak(ESP_ERR_BAD_LENGTH);
        return;
    }
    if (pkt->payload[0] != ESP_ACT_METER_RESET && pkt->payload[0] != ESP_ACT_SETTINGS_SAVE) {
        esp_comm_send_nak(ESP_ERR_UNKNOWN_KEY);
        return;
    }
    if (!action_handler) {
        esp_comm_send_nak(ESP_ERR_UNSUPPORTED);
        return;
    }
    r = action_handler(pkt->payload[0], pkt->payload[1]);
    if (r != ESP_APPLY_OK) {
        esp_comm_send_nak(apply_nak(r));
        return;
    }
    esp_comm_send_ack();
}

/* ─── Command dispatcher ─── */

void esp_comm_process(const esp_packet_t *pkt)
{
    if (!pkt->valid) {
        esp_comm_send_nak(ESP_ERR_BAD_CHECKSUM);
        return;
    }

    switch (pkt->cmd) {
    case ESP_CMD_PING:              handle_ping(pkt); break;
    case ESP_CMD_STATUS:            handle_status(pkt); break;
    case ESP_CMD_BUTTON:            handle_button(pkt); break;
    case ESP_CMD_GET_METER:         handle_get_meter(pkt); break;
    case ESP_CMD_GET_WAVEFORM:      handle_get_waveform(pkt); break;
    case ESP_CMD_GET_STATE:         handle_get_state(pkt); break;
    case ESP_CMD_SET_MODE:          handle_set_mode(pkt); break;
    case ESP_CMD_SET_PARAM:         handle_set_param(pkt); break;
    case ESP_CMD_ACTION:            handle_action(pkt); break;
#if ESP_COMM_TRANSFER_STUBS
    /* ESP32 co-processor staging. The flash writes are still TODO, so these
     * are compiled only where that is understood (the legacy flow tests). */
    case ESP_CMD_MODULE_START:      handle_module_start(pkt); break;
    case ESP_CMD_MODULE_DATA:       handle_module_data(pkt); break;
    case ESP_CMD_MODULE_END:        handle_module_end(pkt); break;
    case ESP_CMD_MODULE_LIST:       handle_module_list(pkt); break;
    case ESP_CMD_MODULE_DELETE:     handle_module_delete(pkt); break;
    case ESP_CMD_FW_UPDATE_START:   handle_fw_update_start(pkt); break;
    case ESP_CMD_FW_UPDATE_DATA:    handle_fw_update_data(pkt); break;
    case ESP_CMD_FW_UPDATE_COMMIT:  handle_fw_update_commit(pkt); break;
#else
    /* Known commands whose handlers would have ACKed data they then dropped
     * (flash writes are TODO). A success report for an action that never
     * happened is the failure mode this project keeps paying for, so they
     * answer UNSUPPORTED until they are real. */
    case ESP_CMD_MODULE_START:
    case ESP_CMD_MODULE_DATA:
    case ESP_CMD_MODULE_END:
    case ESP_CMD_MODULE_LIST:
    case ESP_CMD_MODULE_DELETE:
    case ESP_CMD_FW_UPDATE_START:
    case ESP_CMD_FW_UPDATE_DATA:
    case ESP_CMD_FW_UPDATE_COMMIT:
#endif
    case ESP_CMD_FRAMEBUFFER:
    case ESP_CMD_SIGNAL_CONFIG:
        esp_comm_send_nak(ESP_ERR_UNSUPPORTED);
        break;

    default:
        esp_comm_send_nak(ESP_ERR_UNKNOWN_CMD);
        break;
    }
}
