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
#include "adc_hw.h"

#define LOG1(...)   do {} while (0)

uint32_t tusb_time_millis_api(void);

#define DLN2_ADC_CMD(cmd)   ((DLN2_MODULE_ADC << 8) | (cmd))

#define DLN2_ADC_GET_CHANNEL_COUNT      DLN2_ADC_CMD(0x01)
#define DLN2_ADC_ENABLE                 DLN2_ADC_CMD(0x02)
#define DLN2_ADC_DISABLE                DLN2_ADC_CMD(0x03)
#define DLN2_ADC_CHANNEL_ENABLE         DLN2_ADC_CMD(0x05)
#define DLN2_ADC_CHANNEL_DISABLE        DLN2_ADC_CMD(0x06)
#define DLN2_ADC_SET_RESOLUTION         DLN2_ADC_CMD(0x08)
#define DLN2_ADC_CHANNEL_GET_VAL        DLN2_ADC_CMD(0x0A)
#define DLN2_ADC_CHANNEL_GET_ALL_VAL    DLN2_ADC_CMD(0x0B)
#define DLN2_ADC_CHANNEL_SET_CFG        DLN2_ADC_CMD(0x0C)
#define DLN2_ADC_CONDITION_MET_EV       DLN2_ADC_CMD(0x10)

#define DLN2_ADC_EVENT_NONE         0
#define DLN2_ADC_EVENT_ALWAYS       5

#define DLN2_ADC_NUM_CHANNELS   8
#define DLN2_ADC_MAX_CHANNELS   8
#define DLN2_ADC_DATA_BITS      10      // fixed in the Linux driver
#define DLN2_ADC_FULL_SCALE_MV  3300    // the Linux driver's scale: 3.3 V / 1024

/*
 * DLN2 channel -> ADC1 input (docs/PINOUT.md). A0 stays a GPIO (SX126x NRESET).
 * dln2_pin is the GPIO line the pin shares (-1: not a GPIO line).
 */
struct dln2_adc_chan {
    uint8_t adc_in;
    GPIO_TypeDef *port;
    uint8_t pin;
    int8_t dln2_pin;
};

static const struct dln2_adc_chan dln2_adc_chans[DLN2_ADC_NUM_CHANNELS] = {
    { 7,  GPIOA, 2, 17 },                  // 0: A1 PA2  CN9 pin 3
    { 4,  GPIOC, 3, 18 },                  // 1: A2 PC3  CN9 pin 5
    { 15, GPIOB, 0, 19 },                  // 2: A3 PB0  CN9 pin 7
    { 2,  GPIOC, 1, 20 },                  // 3: A4 PC1  CN9 pin 9
    { 1,  GPIOC, 0, 21 },                  // 4: A5 PC0  CN9 pin 11
    { 16, GPIOB, 1, -1 },                  // 5: A6 PB1  CN10 pin 7
    { 6,  GPIOA, 1, -1 },                  // 6: A8 PA1  CN10 pin 11
    { ADC_HW_CH_TEMP, NULL, 0, -1 },       // 7: internal temperature sensor
};

static uint8_t dln2_adc_enabled_mask;
static uint32_t dln2_adc_period_ms, dln2_adc_next_ms;

struct dln2_adc_port_chan {
    uint8_t port;
    uint8_t chan;
} TU_ATTR_PACKED;

struct dln2_adc_get_all_vals {
    uint16_t channel_mask;
    uint16_t values[DLN2_ADC_MAX_CHANNELS];
} TU_ATTR_PACKED;

static void dln2_adc_pin_analog(const struct dln2_adc_chan *c, bool analog)
{
    if (!c->port)
        return;
    uint32_t sh = 2u * c->pin;
    __disable_irq();
    c->port->PUPDR &= ~(3u << sh);
    c->port->MODER = (c->port->MODER & ~(3u << sh)) | ((analog ? 3u : 0u) << sh);
    __enable_irq();
}

/*
 * The Linux driver reports raw * 3.3 V / 1024. The 14-bit result is converted
 * with the VDDA measured on VREFINT, so raw * scale is the pin voltage even
 * when VDDA is not exactly 3.3 V. Clamped to 1023.
 */
static uint32_t dln2_adc_vdda_mv = 3300;

static uint16_t dln2_adc_read(uint chan)
{
    uint32_t raw = adc_hw_read(dln2_adc_chans[chan].adc_in);
    uint32_t mv = raw * dln2_adc_vdda_mv / 16383u;
    uint32_t v = (mv * 1024u + DLN2_ADC_FULL_SCALE_MV / 2) / DLN2_ADC_FULL_SCALE_MV;
    return v > 1023 ? 1023 : (uint16_t)v;
}

static bool dln2_adc_channel_enable(struct dln2_slot *slot, bool enable)
{
    struct dln2_adc_port_chan *port_chan = dln2_slot_header_data(slot);

    DLN2_VERIFY_COMMAND_SIZE(slot, sizeof(*port_chan));
    LOG1("%s: port=%u chan=%u\n", enable ? "DLN2_ADC_CHANNEL_ENABLE" : "DLN2_ADC_CHANNEL_DISABLE", port_chan->port, port_chan->chan);

    if (port_chan->port)
        return dln2_response_error(slot, DLN2_RES_INVALID_PORT_NUMBER);
    if (port_chan->chan >= DLN2_ADC_NUM_CHANNELS)
        return dln2_response_error(slot, DLN2_RES_INVALID_CHANNEL_NUMBER);

    const struct dln2_adc_chan *c = &dln2_adc_chans[port_chan->chan];

    if (enable) {
        if (c->dln2_pin >= 0) {
            int res = dln2_pin_request(c->dln2_pin, DLN2_MODULE_ADC);
            if (res)
                return dln2_response_error(slot, res);
        }
        dln2_adc_pin_analog(c, true);
        dln2_adc_enabled_mask |= 1u << port_chan->chan;
    } else if (dln2_adc_enabled_mask & (1u << port_chan->chan)) {
        if (c->dln2_pin >= 0) {
            int res = dln2_pin_free(c->dln2_pin, DLN2_MODULE_ADC);
            if (res)
                return dln2_response_error(slot, res);
        }
        dln2_adc_pin_analog(c, false);
        dln2_adc_enabled_mask &= ~(1u << port_chan->chan);
    }

    return dln2_response(slot, 0);
}

static bool dln2_adc_enable(struct dln2_slot *slot, bool enable)
{
    uint8_t *port = dln2_slot_header_data(slot);
    uint16_t conflict = 0;

    DLN2_VERIFY_COMMAND_SIZE(slot, sizeof(*port));
    LOG1("%s: port=%u\n", enable ? "DLN2_ADC_ENABLE" : "DLN2_ADC_DISABLE", *port);

    if (*port)
        return dln2_response_error(slot, DLN2_RES_INVALID_PORT_NUMBER);

    if (enable) {
        static uint32_t vdda_ms;
        if (!adc_hw_enable(true))
            return dln2_response_error(slot, DLN2_RES_FAIL);
        // refresh VDDA at most once a second (one 24 us VREFINT conversion)
        uint32_t now = tusb_time_millis_api();
        if (!vdda_ms || now - vdda_ms > 1000) {
            dln2_adc_vdda_mv = adc_hw_vdda_mv();
            vdda_ms = now ? now : 1;
        }
    } else {
        dln2_adc_period_ms = 0;
        for (uint i = 0; i < DLN2_ADC_NUM_CHANNELS; i++) {
            if (!(dln2_adc_enabled_mask & (1u << i)))
                continue;
            if (dln2_adc_chans[i].dln2_pin >= 0)
                dln2_pin_free(dln2_adc_chans[i].dln2_pin, DLN2_MODULE_ADC);
            dln2_adc_pin_analog(&dln2_adc_chans[i], false);
        }
        dln2_adc_enabled_mask = 0;
        // The Linux driver enables and disables the port around every single
        // read, so the ADC stays powered and calibrated: re-calibration costs ~2 ms.
    }

    put_unaligned_le16(conflict, dln2_slot_response_data(slot));
    return dln2_response(slot, sizeof(conflict));
}

static bool dln2_adc_channel_get_val(struct dln2_slot *slot)
{
    struct dln2_adc_port_chan *port_chan = dln2_slot_header_data(slot);

    DLN2_VERIFY_COMMAND_SIZE(slot, sizeof(*port_chan));
    LOG1("DLN2_ADC_CHANNEL_GET_VAL: port=%u chan=%u\n", port_chan->port, port_chan->chan);

    if (port_chan->chan >= DLN2_ADC_NUM_CHANNELS)
        return dln2_response_error(slot, DLN2_RES_INVALID_CHANNEL_NUMBER);

    uint16_t value = dln2_adc_read(port_chan->chan);
    put_unaligned_le16(value, dln2_slot_response_data(slot));
    return dln2_response(slot, sizeof(value));
}

static bool dln2_adc_channel_get_all_val(struct dln2_slot *slot)
{
    uint8_t *port = dln2_slot_header_data(slot);
    uint16_t *channel_mask = dln2_slot_response_data(slot);
    uint16_t *values = channel_mask + 1;
    size_t len = sizeof(uint16_t) * (DLN2_ADC_MAX_CHANNELS + 1);

    DLN2_VERIFY_COMMAND_SIZE(slot, sizeof(*port));
    LOG1("DLN2_ADC_CHANNEL_GET_ALL_VAL: port=%u\n", *port);

    // zero the buffer to ease debugging
    memset(channel_mask, 0, len);

    put_unaligned_le16(dln2_adc_enabled_mask, channel_mask);

    // only the enabled channels are converted, ~6 us each
    for (uint i = 0; i < DLN2_ADC_NUM_CHANNELS; i++) {
        if (dln2_adc_enabled_mask & (1u << i))
            put_unaligned_le16(dln2_adc_read(i), &values[i]);
    }

    return dln2_response(slot, len);
}

static void dln2_adc_event(void)
{
    // the Linux driver ignores these values entirely...
    struct {
        uint16_t count;
        uint8_t port;
        uint8_t chan;
        uint16_t value;
        uint8_t type;
    } TU_ATTR_PACKED *event;

    LOG1("%s:\n", __func__);

    struct dln2_slot *slot = dln2_get_slot();
    if (!slot) {
        LOG1("Run out of slots!\n");
        return;
    }

    struct dln2_header *hdr = dln2_slot_header(slot);
    hdr->size = sizeof(*hdr) + sizeof(*event);
    hdr->id = DLN2_ADC_CONDITION_MET_EV;
    hdr->echo = 0;
    hdr->handle = DLN2_HANDLE_EVENT;

    event = dln2_slot_header_data(slot);
    event->count = 0;
    event->port = 0;
    event->chan = 0;
    event->value = 0;
    event->type = 0;

    dln2_print_slot(slot);
    dln2_queue_slot_in(slot);
}

// Periodic DLN2_ADC_CONDITION_MET_EV, the Linux driver's buffer trigger.
void dln2_adc_task(void)
{
    if (!dln2_adc_period_ms)
        return;
    uint32_t now = tusb_time_millis_api();
    if ((int32_t)(now - dln2_adc_next_ms) < 0)
        return;
    dln2_adc_next_ms += dln2_adc_period_ms;
    if ((int32_t)(now - dln2_adc_next_ms) > 0)   // fell behind: no burst
        dln2_adc_next_ms = now + dln2_adc_period_ms;
    dln2_adc_event();
}

static bool dln2_adc_channel_set_cfg(struct dln2_slot *slot)
{
    struct {
        struct dln2_adc_port_chan port_chan;
        uint8_t type;
        uint16_t period;
        uint16_t low;
        uint16_t high;
    } TU_ATTR_PACKED *cfg = dln2_slot_header_data(slot);

    DLN2_VERIFY_COMMAND_SIZE(slot, sizeof(*cfg));

    LOG1("DLN2_ADC_CHANNEL_SET_CFG: port=%u chan=%u type=%u period=%ums low=%u high=%u\n",
         cfg->port_chan.port, cfg->port_chan.chan, cfg->type, cfg->period, cfg->low, cfg->high);

    if (cfg->type != DLN2_ADC_EVENT_NONE && cfg->type != DLN2_ADC_EVENT_ALWAYS) {
        LOG1("ADC event type not implemented\n");
        return dln2_response_error(slot, DLN2_RES_NOT_IMPLEMENTED);
    }

    /*
     * FIXME:
     * DLN_RES_INVALID_EVENT_PERIOD (0xAC)
     * Defining the event configuration, you specified the invalid event period.
     * It may occur, for example, if you set the zero event period for the ALWAYS event type.
     * For details, read Digital Input Events.
     */

    if (!dln2_response(slot, 0))
        return false;

    if (cfg->type == DLN2_ADC_EVENT_NONE && !cfg->period) {
        dln2_adc_period_ms = 0;
        // send a single event
        dln2_adc_event();
    } else if (cfg->type == DLN2_ADC_EVENT_ALWAYS && cfg->period) {
        dln2_adc_period_ms = cfg->period;
        dln2_adc_next_ms = tusb_time_millis_api() + cfg->period;
    }

    return true;
}

bool dln2_handle_adc(struct dln2_slot *slot)
{
    struct dln2_header *hdr = dln2_slot_header(slot);

    switch (hdr->id) {
    case DLN2_ADC_GET_CHANNEL_COUNT:
        LOG1("DLN2_ADC_GET_CHANNEL_COUNT\n");
        DLN2_VERIFY_COMMAND_SIZE(slot, 1);
        if (*(uint8_t *)dln2_slot_header_data(slot))
            return dln2_response_error(slot, DLN2_RES_INVALID_PORT_NUMBER);
        return dln2_response_u8(slot, DLN2_ADC_NUM_CHANNELS);
    case DLN2_ADC_ENABLE:
        return dln2_adc_enable(slot, true);
    case DLN2_ADC_DISABLE:
        return dln2_adc_enable(slot, false);
    case DLN2_ADC_CHANNEL_ENABLE:
        return dln2_adc_channel_enable(slot, true);
    case DLN2_ADC_CHANNEL_DISABLE:
        return dln2_adc_channel_enable(slot, false);
    case DLN2_ADC_SET_RESOLUTION:
        LOG1("DLN2_ADC_SET_RESOLUTION\n");
        DLN2_VERIFY_COMMAND_SIZE(slot, 2);
        // port, bits: only the Linux driver's 10 bits are offered
        if (((uint8_t *)dln2_slot_header_data(slot))[1] != DLN2_ADC_DATA_BITS)
            return dln2_response_error(slot, DLN2_RES_BAD_PARAMETER);
        return dln2_response(slot, 0);
    case DLN2_ADC_CHANNEL_GET_VAL:
        return dln2_adc_channel_get_val(slot);
    case DLN2_ADC_CHANNEL_GET_ALL_VAL:
        return dln2_adc_channel_get_all_val(slot);
    case DLN2_ADC_CHANNEL_SET_CFG:
        return dln2_adc_channel_set_cfg(slot);
    default:
        LOG1("ADC command not supported: 0x%04x\n", hdr->id);
        return dln2_response_error(slot, DLN2_RES_COMMAND_NOT_SUPPORTED);
    }
}
