// SPDX-License-Identifier: CC0-1.0
/*
 * Written in 2021 by Noralf Trønnes <noralf@tronnes.org>
 *
 * To the extent possible under law, the author(s) have dedicated all copyright and related and
 * neighboring rights to this software to the public domain worldwide. This software is
 * distributed without any warranty.
 *
 * You should have received a copy of the CC0 Public Domain Dedication along with this software.
 * If not, see <http://creativecommons.org/publicdomain/zero/1.0/>.
 */

#include <stdio.h>
#include "dln2.h"
#include "board_io.h"
#include "spi_hw.h"

#define LOG1(...)   do {} while (0)

#define DLN2_SPI_DEFAULT_FREQUENCY  (1 * 1000 * 1000) // 1MHz

#define DLN2_SPI_CMD(cmd)       DLN2_CMD(cmd, DLN2_MODULE_SPI)

/* SPI commands used by the Linux driver */
#define DLN2_SPI_ENABLE                         DLN2_SPI_CMD(0x11)
#define DLN2_SPI_DISABLE                        DLN2_SPI_CMD(0x12)
#define DLN2_SPI_SET_MODE                       DLN2_SPI_CMD(0x14)
#define DLN2_SPI_SET_FRAME_SIZE                 DLN2_SPI_CMD(0x16)
#define DLN2_SPI_SET_FREQUENCY                  DLN2_SPI_CMD(0x18)
#define DLN2_SPI_READ_WRITE                     DLN2_SPI_CMD(0x1A)
#define DLN2_SPI_READ                           DLN2_SPI_CMD(0x1B)
#define DLN2_SPI_WRITE                          DLN2_SPI_CMD(0x1C)
#define DLN2_SPI_SET_SS                         DLN2_SPI_CMD(0x26)
#define DLN2_SPI_SS_MULTI_ENABLE                DLN2_SPI_CMD(0x38)
#define DLN2_SPI_SS_MULTI_DISABLE               DLN2_SPI_CMD(0x39)
#define DLN2_SPI_GET_SUPPORTED_FRAME_SIZES      DLN2_SPI_CMD(0x43)
#define DLN2_SPI_GET_SS_COUNT                   DLN2_SPI_CMD(0x44)
#define DLN2_SPI_GET_MIN_FREQUENCY              DLN2_SPI_CMD(0x45)
#define DLN2_SPI_GET_MAX_FREQUENCY              DLN2_SPI_CMD(0x46)

#define DLN2_SPI_CPHA                           (1 << 0)
#define DLN2_SPI_CPOL                           (1 << 1)

#define DLN2_SPI_MAX_XFER_SIZE          256
#define DLN2_SPI_ATTR_LEAVE_SS_LOW      (1 << 0)

#define div_round_up(n,d)   (((n) + (d) - 1) / (d))

struct {
    uint32_t freq;          // achieved clock
    uint32_t freq_req;      // last requested clock, to skip reprogramming
    uint8_t mode;
    uint8_t bpw;
} dln2_spi_config;

static uint8_t dln2_spi_tmp_buf[DLN2_SPI_MAX_XFER_SIZE];

static bool dln2_spi_enable(struct dln2_slot *slot, bool enable)
{
    uint8_t *port = dln2_slot_header_data(slot);
    // wait_for_completion is always DLN2_TRANSFERS_WAIT_COMPLETE in the Linux driver
    //uint8_t *wait_for_completion = dln2_slot_header_data(slot) + 1;
    uint sck = IO_SPI_SCK;
    uint mosi = IO_SPI_MOSI;
    uint miso = IO_SPI_MISO;
    int res;

    LOG1("%s: port=%u\n", enable ? "DLN2_SPI_ENABLE" : "DLN2_SPI_DISABLE", *port);

    if (enable)
        DLN2_VERIFY_COMMAND_SIZE(slot, 1);
    else
        DLN2_VERIFY_COMMAND_SIZE(slot, 2);

    if (*port)
        return dln2_response_error(slot, DLN2_RES_INVALID_PORT_NUMBER);

    if (enable) {
        res = dln2_pin_request(sck, DLN2_MODULE_SPI);
        if (res)
            return dln2_response_error(slot, res);

        res = dln2_pin_request(mosi, DLN2_MODULE_SPI);
        if (res) {
            dln2_pin_free(sck, DLN2_MODULE_SPI);
            return dln2_response_error(slot, res);
        }

        res = dln2_pin_request(miso, DLN2_MODULE_SPI);
        if (res) {
            dln2_pin_free(sck, DLN2_MODULE_SPI);
            dln2_pin_free(mosi, DLN2_MODULE_SPI);
            return dln2_response_error(slot, res);
        }

        spi_hw_enable(true);
        spi_hw_set_format(dln2_spi_config.bpw, dln2_spi_config.mode & DLN2_SPI_CPOL,
                          dln2_spi_config.mode & DLN2_SPI_CPHA);
        dln2_spi_config.freq = spi_hw_set_freq(dln2_spi_config.freq_req);
    } else {
        spi_hw_enable(false);
        res = dln2_pin_free(sck, DLN2_MODULE_SPI);
        if (res)
            return dln2_response_error(slot, res);
        res = dln2_pin_free(mosi, DLN2_MODULE_SPI);
        if (res)
            return dln2_response_error(slot, res);
        res = dln2_pin_free(miso, DLN2_MODULE_SPI);
        if (res)
            return dln2_response_error(slot, res);
    }

    return dln2_response(slot, 0);
}

static bool dln2_spi_set_mode(struct dln2_slot *slot)
{
    struct {
        uint8_t port;
        uint8_t mode;
    } *cmd = dln2_slot_header_data(slot);
    uint8_t mask = DLN2_SPI_CPOL | DLN2_SPI_CPHA;

    DLN2_VERIFY_COMMAND_SIZE(slot, sizeof(*cmd));

    LOG1("DLN2_SPI_SET_MODE: port=%u mode=0x%02x\n", cmd->port, cmd->mode);

    if (cmd->port)
        return dln2_response_error(slot, DLN2_RES_INVALID_PORT_NUMBER);

    if (cmd->mode & ~mask)
        return dln2_response_error(slot, DLN2_RES_INVALID_MODE);

    dln2_spi_config.mode = cmd->mode;
    spi_hw_set_format(dln2_spi_config.bpw, cmd->mode & DLN2_SPI_CPOL, cmd->mode & DLN2_SPI_CPHA);

    return dln2_response(slot, 0);
}

static bool dln2_spi_set_bpw(struct dln2_slot *slot)
{
    struct {
        uint8_t port;
        uint8_t bpw;
    } *cmd = dln2_slot_header_data(slot);

    DLN2_VERIFY_COMMAND_SIZE(slot, sizeof(*cmd));

    LOG1("DLN2_SPI_SET_BPW: port=%u bpw=%u\n", cmd->port, cmd->bpw);

    if (cmd->port)
        return dln2_response_error(slot, DLN2_RES_INVALID_PORT_NUMBER);

    if (cmd->bpw < 4 || cmd->bpw > 16)
        return dln2_response_error(slot, DLN2_RES_BAD_PARAMETER);
    dln2_spi_config.bpw = cmd->bpw;
    spi_hw_set_format(cmd->bpw, dln2_spi_config.mode & DLN2_SPI_CPOL, dln2_spi_config.mode & DLN2_SPI_CPHA);

    return dln2_response(slot, 0);
}

static uint dln2_spi_min_frequency(void)
{
    return spi_hw_min_freq();
}

static uint dln2_spi_max_frequency(void)
{
    return spi_hw_max_freq();
}

static bool dln2_spi_set_frequency(struct dln2_slot *slot)
{
    struct {
        uint8_t port;
        uint32_t speed;
    } TU_ATTR_PACKED *cmd = dln2_slot_header_data(slot);
    uint32_t speed;

    DLN2_VERIFY_COMMAND_SIZE(slot, sizeof(*cmd));

    LOG1("DLN2_SPI_SET_FREQUENCY: port=%u speed=%u\n", cmd->port, cmd->speed);

    if (cmd->port)
        return dln2_response_error(slot, DLN2_RES_INVALID_PORT_NUMBER);

    if (cmd->speed < dln2_spi_min_frequency())
        cmd->speed = dln2_spi_min_frequency();
    else if (cmd->speed > dln2_spi_max_frequency())
        cmd->speed = dln2_spi_max_frequency();

    dln2_spi_config.freq_req = cmd->speed;
    speed = spi_hw_set_freq(cmd->speed);
    LOG1("SPI: actual frequency: %uHz\n", speed);
    dln2_spi_config.freq = speed;

    // The Linux driver ignores the returned value
    return dln2_response_u32(slot, speed);
}

static const uint8_t dln2_spi_cs_pins[IO_SPI_NUM_CS] = { IO_SPI_CS0, IO_SPI_CS1 };
static uint8_t dln2_spi_cs_enabled;   // mask of lines claimed by SS_MULTI_ENABLE
static uint8_t dln2_spi_cs_selected;  // index chosen by SET_SS

static void dln2_spi_cs_active(bool active)
{
    // http://dlnware.com/dll/DlnSpiMasterSetDelayAfterSS
    // With a 0ns delay time, the actual delay is half an SPI clock period.
    uint32_t cycles = SystemCoreClock / (2 * dln2_spi_config.freq) + 1;
    uint cs = dln2_spi_cs_selected;

    if (!(dln2_spi_cs_enabled & (1u << cs)))
        return;

    if (!active)
        io_delay_cycles(cycles);

    io_put(dln2_spi_cs_pins[cs], !active);

    if (active)
        io_delay_cycles(cycles);
}

static bool dln2_spi_read_write(struct dln2_slot *slot)
{
    struct {
        uint8_t port;
        uint16_t size;
        uint8_t attr;
        uint8_t buf[DLN2_SPI_MAX_XFER_SIZE];
    } TU_ATTR_PACKED *cmd = dln2_slot_header_data(slot);
    uint8_t attr = cmd->attr;
    uint16_t *size = dln2_slot_response_data(slot);
    uint8_t *buf = dln2_slot_response_data(slot) + sizeof(*size);

    size_t len = dln2_slot_header_data_size(slot);
    if (len < 4)
        return dln2_response_error(slot, DLN2_RES_INVALID_COMMAND_SIZE);

    LOG1("DLN2_SPI_READ_WRITE: port=%u size=%u attr=0x%02x\n", cmd->port, cmd->size, cmd->attr);

    if (cmd->port)
        return dln2_response_error(slot, DLN2_RES_INVALID_PORT_NUMBER);
    if (cmd->size > DLN2_SPI_MAX_XFER_SIZE)
        return dln2_response_error(slot, DLN2_RES_BAD_PARAMETER);
    /* Check if the size matches the expected length */
    if (cmd->size != (len - 4))
        return dln2_response_error(slot, DLN2_RES_INVALID_BUFFER_SIZE);

    /* Compute transfer length from the received USB payload and write that
     * as the 16-bit response length before performing the transfer so the
     * host parser can read rx_len correctly. */
    uint16_t tx_len = (uint16_t)(len - 4);
    put_unaligned_le16(tx_len, size);

    dln2_spi_cs_active(true);

    // The buffer addresses are 32-bit aligned and can be used directly.
    // It looks like txbuf can move ahead 8 bytes on rxbuf so we can't use buf directly
    spi_hw_transfer(cmd->buf, dln2_spi_tmp_buf, tx_len);

    if (!(attr & DLN2_SPI_ATTR_LEAVE_SS_LOW))
        dln2_spi_cs_active(false);

    memcpy(buf, dln2_spi_tmp_buf, tx_len);

    return dln2_response(slot, sizeof(uint16_t) + tx_len);
}

static bool dln2_spi_read(struct dln2_slot *slot)
{
    struct {
        uint8_t port;
        uint16_t size;
        uint8_t attr;
    } TU_ATTR_PACKED *cmd = dln2_slot_header_data(slot);
    size_t len = cmd->size;
    uint8_t attr = cmd->attr;
    uint16_t *size = dln2_slot_response_data(slot);
    uint8_t *buf = dln2_slot_response_data(slot) + sizeof(*size);

    DLN2_VERIFY_COMMAND_SIZE(slot, sizeof(*cmd));
    LOG1("DLN2_SPI_READ: port=%u size=%zu attr=0x%02x\n", cmd->port, len, cmd->attr);

    if (cmd->port)
        return dln2_response_error(slot, DLN2_RES_INVALID_PORT_NUMBER);
    if (len > DLN2_SPI_MAX_XFER_SIZE)
        return dln2_response_error(slot, DLN2_RES_BAD_PARAMETER);

    put_unaligned_le16(len, size);

    dln2_spi_cs_active(true);

    // The buffer address is 32-bit aligned and can be used directly
    spi_hw_transfer(NULL, dln2_spi_tmp_buf, len);
    memcpy(buf, dln2_spi_tmp_buf, len);

    if (!(attr & DLN2_SPI_ATTR_LEAVE_SS_LOW))
        dln2_spi_cs_active(false);

    return dln2_response(slot, sizeof(uint16_t) + len);
}

static bool dln2_spi_write(struct dln2_slot *slot)
{
    struct {
        uint8_t port;
        uint16_t size;
        uint8_t attr;
        uint8_t buf[DLN2_SPI_MAX_XFER_SIZE];
    } TU_ATTR_PACKED *cmd = dln2_slot_header_data(slot);

    size_t len = dln2_slot_header_data_size(slot);
    if (len < 4)
        return dln2_response_error(slot, DLN2_RES_INVALID_COMMAND_SIZE);

    LOG1("DLN2_SPI_WRITE: port=%u size=%u attr=0x%02x\n", cmd->port, cmd->size, cmd->attr);

    if (cmd->port)
        return dln2_response_error(slot, DLN2_RES_INVALID_PORT_NUMBER);
    if (cmd->size > DLN2_SPI_MAX_XFER_SIZE)
        return dln2_response_error(slot, DLN2_RES_BAD_PARAMETER);
    if (cmd->size != (len - 4))
        return dln2_response_error(slot, DLN2_RES_INVALID_BUFFER_SIZE);

    dln2_spi_cs_active(true);

    // The buffer address is 32-bit aligned and can be used directly
    spi_hw_transfer(cmd->buf, NULL, cmd->size);

    if (!(cmd->attr & DLN2_SPI_ATTR_LEAVE_SS_LOW))
        dln2_spi_cs_active(false);

    return dln2_response(slot, 0);
}

static bool dln2_spi_set_ss(struct dln2_slot *slot)
{
    struct {
        uint8_t port;
        uint8_t cs_mask;
    } *cmd = dln2_slot_header_data(slot);

    DLN2_VERIFY_COMMAND_SIZE(slot, sizeof(*cmd));

    LOG1("DLN2_SPI_SET_SS: port=%u cs_mask=0x%02x\n", cmd->port, cmd->cs_mask);

    if (cmd->port)
        return dln2_response_error(slot, DLN2_RES_INVALID_PORT_NUMBER);

    // active-low mask: exactly one of the implemented lines must be 0
    uint8_t sel = (uint8_t)~cmd->cs_mask & ((1u << IO_SPI_NUM_CS) - 1);
    if (!sel || (sel & (sel - 1)))
        return dln2_response_error(slot, DLN2_RES_SPI_MASTER_INVALID_SS_VALUE);

    dln2_spi_cs_selected = (uint8_t)__builtin_ctz(sel);

    return dln2_response(slot, 0);
}

static bool dln2_spi_ss_multi_enable(struct dln2_slot *slot, bool enable)
{
    struct {
        uint8_t port;
        uint8_t cs_mask;
    } *cmd = dln2_slot_header_data(slot);
    DLN2_VERIFY_COMMAND_SIZE(slot, sizeof(*cmd));

    LOG1("%s: port=%u cs_mask=0x%02x\n", enable ? "DLN2_SPI_SS_MULTI_ENABLE" : "DLN2_SPI_SS_MULTI_DISABLE", cmd->port, cmd->cs_mask);

    if (cmd->port)
        return dln2_response_error(slot, DLN2_RES_INVALID_PORT_NUMBER);

    if (!cmd->cs_mask || (cmd->cs_mask >> IO_SPI_NUM_CS))
        return dln2_response_error(slot, DLN2_RES_SPI_MASTER_INVALID_SS_VALUE);

    for (uint i = 0; i < IO_SPI_NUM_CS; i++) {
        if (!(cmd->cs_mask & (1u << i)))
            continue;
        uint cs = dln2_spi_cs_pins[i];
        if (enable) {
            int res = dln2_pin_request(cs, DLN2_MODULE_SPI);
            if (res)
                return dln2_response_error(slot, res);
            io_put(cs, 1);
            io_set_speed(cs, 2);
            io_set_mode(cs, IO_MODE_OUTPUT);
            dln2_spi_cs_enabled |= 1u << i;
        } else {
            int res = dln2_pin_free(cs, DLN2_MODULE_SPI);
            if (res)
                return dln2_response_error(slot, res);
            io_set_mode(cs, IO_MODE_INPUT);
            dln2_spi_cs_enabled &= ~(1u << i);
        }
    }

    return dln2_response(slot, 0);
}

static bool dln2_spi_get_supported_frame_sizes(struct dln2_slot *slot)
{
    uint8_t *port = dln2_slot_header_data(slot);
    uint8_t *data = dln2_slot_response_data(slot);
    int i, j;

    LOG1("DLN2_SPI_GET_SUPPORTED_FRAME_SIZES: port=%u\n", *port);
    DLN2_VERIFY_COMMAND_SIZE(slot, sizeof(*port));

    if (*port)
        return dln2_response_error(slot, DLN2_RES_INVALID_PORT_NUMBER);

    memset(data, 0, 1 + 36);
    j = 1;
    for (i = 4; i <= 16; i++)
        data[j++] = i;
    data[0] = j - 1;

    return dln2_response(slot, 1 + 36);
}

static bool dln2_spi_get_ss_count(struct dln2_slot *slot)
{
    uint8_t *port = dln2_slot_header_data(slot);

    LOG1("DLN2_SPI_GET_SS_COUNT: port=%u\n", *port);
    DLN2_VERIFY_COMMAND_SIZE(slot, sizeof(*port));

    if (*port)
        return dln2_response_error(slot, DLN2_RES_INVALID_PORT_NUMBER);

    return dln2_response_u16(slot, IO_SPI_NUM_CS);
}

static uint dln2_spi_get_frequency(struct dln2_slot *slot, uint32_t freq)
{
    struct dln2_header *hdr = dln2_slot_header(slot);
    uint8_t *port = dln2_slot_header_data(slot);

    LOG1("%s: port=%u freq=%u\n",
         hdr->id == DLN2_SPI_GET_MIN_FREQUENCY ? "DLN2_SPI_GET_MIN_FREQUENCY" : "DLN2_SPI_GET_MAX_FREQUENCY" , *port, freq);
    DLN2_VERIFY_COMMAND_SIZE(slot, 1);

    if (*port)
        return dln2_response_error(slot, DLN2_RES_INVALID_PORT_NUMBER);

    return dln2_response_u32(slot, freq);
}

/*
 * DLN2_SPI_MESSAGE: a whole spi_message in one USB exchange. Not part of the
 * Diolan protocol; the spi-dln2x host driver probes for it.
 *
 * request:  u8 port, u8 nseg, then nseg segments:
 *             u16 len, u8 flags, u8 delay_us, u32 speed_hz (0 = keep),
 *             len tx bytes if flags & TX
 * response: u16 rx_total, then the bytes of every segment with flags & RX,
 *           in order
 *
 * CS goes low before the first segment and high after the last one. A
 * segment with CS_CHANGE releases CS after it and asserts it again before
 * the next. delay_us is waited after the segment.
 */
#define DLN2_SPI_MESSAGE                        DLN2_SPI_CMD(0x60)
#define DLN2_SPI_MSG_TX                         (1 << 0)
#define DLN2_SPI_MSG_RX                         (1 << 1)
#define DLN2_SPI_MSG_CS_CHANGE                  (1 << 2)
#define DLN2_SPI_MSG_MAX_RX                     (DLN2_RX_URB_SIZE - sizeof(struct dln2_response) - 2)

struct dln2_spi_msg_seg {
    uint16_t len;
    uint8_t flags;
    uint8_t delay_us;
    uint32_t speed_hz;
} TU_ATTR_PACKED;

static uint8_t dln2_spi_msg_rx[DLN2_SPI_MSG_MAX_RX];

static bool dln2_spi_message(struct dln2_slot *slot)
{
    uint8_t *p = dln2_slot_header_data(slot);
    size_t left = dln2_slot_header_data_size(slot);
    uint16_t rx_total = 0;

    if (left < 2)
        return dln2_response_error(slot, DLN2_RES_INVALID_COMMAND_SIZE);
    uint8_t port = p[0], nseg = p[1];
    p += 2;
    left -= 2;
    if (port)
        return dln2_response_error(slot, DLN2_RES_INVALID_PORT_NUMBER);

    // Validate the whole request before touching the bus.
    uint8_t *walk = p;
    size_t wleft = left;
    for (uint i = 0; i < nseg; i++) {
        struct dln2_spi_msg_seg seg;
        if (wleft < sizeof(seg))
            return dln2_response_error(slot, DLN2_RES_INVALID_COMMAND_SIZE);
        memcpy(&seg, walk, sizeof(seg));
        walk += sizeof(seg);
        wleft -= sizeof(seg);
        if (seg.flags & DLN2_SPI_MSG_TX) {
            if (wleft < seg.len)
                return dln2_response_error(slot, DLN2_RES_INVALID_COMMAND_SIZE);
            walk += seg.len;
            wleft -= seg.len;
        }
        if (seg.flags & DLN2_SPI_MSG_RX)
            rx_total += seg.len;
        if (seg.len > DLN2_BATCH_MAX_TX || rx_total > DLN2_SPI_MSG_MAX_RX)
            return dln2_response_error(slot, DLN2_RES_INVALID_BUFFER_SIZE);
    }
    if (wleft)
        return dln2_response_error(slot, DLN2_RES_INVALID_COMMAND_SIZE);

    // The request lives in the slot buffer, which the response overwrites, so
    // the rx bytes are collected in a separate buffer first.
    uint16_t rx_pos = 0;
    bool selected = false;
    for (uint i = 0; i < nseg; i++) {
        struct dln2_spi_msg_seg seg;
        memcpy(&seg, p, sizeof(seg));
        p += sizeof(seg);
        const uint8_t *tx = NULL;
        if (seg.flags & DLN2_SPI_MSG_TX) {
            tx = p;
            p += seg.len;
        }

        if (seg.speed_hz && seg.speed_hz != dln2_spi_config.freq_req) {
            uint32_t s = seg.speed_hz;
            dln2_spi_config.freq_req = s;
            if (s < dln2_spi_min_frequency())
                s = dln2_spi_min_frequency();
            else if (s > dln2_spi_max_frequency())
                s = dln2_spi_max_frequency();
            dln2_spi_config.freq = spi_hw_set_freq(s);
        }

        if (!selected) {
            dln2_spi_cs_active(true);
            selected = true;
        }

        if (seg.len) {
            if (seg.flags & DLN2_SPI_MSG_RX) {
                uint8_t *rx = dln2_spi_msg_rx + rx_pos;
                spi_hw_transfer(tx, rx, seg.len);
                rx_pos += seg.len;
            } else {
                // tx only, or clocks only (tx == NULL sends zeros)
                spi_hw_transfer(tx, NULL, seg.len);
            }
        }

        if (seg.delay_us)
            io_delay_us(seg.delay_us);

        bool last = i + 1 == nseg;
        if (last || (seg.flags & DLN2_SPI_MSG_CS_CHANGE)) {
            dln2_spi_cs_active(false);
            selected = false;
        }
    }

    uint8_t *out = dln2_slot_response_data(slot);
    put_unaligned_le16(rx_pos, out);
    memcpy(out + 2, dln2_spi_msg_rx, rx_pos);
    return dln2_response(slot, 2 + rx_pos);
}

void dln2_spi_init(void)
{
    dln2_spi_config.freq_req = DLN2_SPI_DEFAULT_FREQUENCY;
    dln2_spi_config.freq = DLN2_SPI_DEFAULT_FREQUENCY;
    dln2_spi_config.bpw = 8;
    dln2_spi_config.mode = 0;
}

bool dln2_handle_spi(struct dln2_slot *slot)
{
    struct dln2_header *hdr = dln2_slot_header(slot);

    switch (hdr->id) {
    case DLN2_SPI_ENABLE:
        return dln2_spi_enable(slot, true);
    case DLN2_SPI_DISABLE:
        return dln2_spi_enable(slot, false);
    case DLN2_SPI_SET_MODE:
        return dln2_spi_set_mode(slot);
    case DLN2_SPI_SET_FRAME_SIZE:
        return dln2_spi_set_bpw(slot);
    case DLN2_SPI_SET_FREQUENCY:
        return dln2_spi_set_frequency(slot);
    case DLN2_SPI_READ_WRITE:
        return dln2_spi_read_write(slot);
    case DLN2_SPI_READ:
        return dln2_spi_read(slot);
    case DLN2_SPI_WRITE:
        return dln2_spi_write(slot);
    case DLN2_SPI_SET_SS:
        return dln2_spi_set_ss(slot);
    case DLN2_SPI_SS_MULTI_ENABLE:
        return dln2_spi_ss_multi_enable(slot, true);
    case DLN2_SPI_SS_MULTI_DISABLE:
        return dln2_spi_ss_multi_enable(slot, false);
    case DLN2_SPI_GET_SUPPORTED_FRAME_SIZES:
        return dln2_spi_get_supported_frame_sizes(slot);
    case DLN2_SPI_GET_SS_COUNT:
        return dln2_spi_get_ss_count(slot);
    case DLN2_SPI_GET_MIN_FREQUENCY:
        return dln2_spi_get_frequency(slot, dln2_spi_min_frequency());
    case DLN2_SPI_GET_MAX_FREQUENCY:
        return dln2_spi_get_frequency(slot, dln2_spi_max_frequency());
    case DLN2_SPI_MESSAGE:
        return dln2_spi_message(slot);
    default:
        LOG1("SPI: unknown command 0x%02x\n", hdr->id);
        return dln2_response_error(slot, DLN2_RES_COMMAND_NOT_SUPPORTED);
    }
}
