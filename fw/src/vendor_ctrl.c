// SPDX-License-Identifier: CC0-1.0
// Vendor control requests on EP0: DAC1 channel 1. Protocol in vendor_ctrl.h.
#include <string.h>
#include "tusb.h"
#include "vendor_ctrl.h"
#include "dac_hw.h"
#include "adc_hw.h"

static uint8_t vreq_buf[12] TU_ATTR_ALIGNED(4);

static uint16_t vreq_vdda_mv(void)
{
    // VDDA from VREFINT; the ADC stays enabled once started (see dln2-adc.c)
    if (!adc_hw_enable(true))
        return 3300;
    return (uint16_t)adc_hw_vdda_mv();
}

bool tud_vendor_control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const *req)
{
    if (req->bmRequestType_bit.recipient != TUSB_REQ_RCPT_DEVICE)
        return false;
    if (stage != CONTROL_STAGE_SETUP)
        return true;

    bool in = req->bmRequestType_bit.direction == TUSB_DIR_IN;
    uint16_t value = req->wValue, chan = req->wIndex;

    switch (req->bRequest) {
    case VREQ_DAC_INFO: {
        if (!in)
            return false;
        uint16_t mv = vreq_vdda_mv(), code = dac_hw_get();
        memset(vreq_buf, 0, sizeof(vreq_buf));
        vreq_buf[0] = 1;                       // protocol version
        vreq_buf[1] = 1;                       // channels
        vreq_buf[2] = 12;                      // bits
        vreq_buf[3] = (dac_hw_is_enabled() ? 1u : 0u) | (dac_hw_buffer() ? 2u : 0u);
        vreq_buf[4] = (uint8_t)mv;
        vreq_buf[5] = (uint8_t)(mv >> 8);
        vreq_buf[6] = (uint8_t)code;
        vreq_buf[7] = (uint8_t)(code >> 8);
        vreq_buf[8] = dac_hw_trim();
        vreq_buf[9] = 0x04;                    // PA4
        return tud_control_xfer(rhport, req, vreq_buf,
                                (uint16_t)TU_MIN(req->wLength, sizeof(vreq_buf)));
    }
    case VREQ_DAC_ENABLE:
        if (in || chan != 0 || value > 1)
            return false;
        if (!dac_hw_enable(value != 0))
            return false;
        return tud_control_status(rhport, req);
    case VREQ_DAC_DISABLE:
        if (in || chan != 0)
            return false;
        dac_hw_disable();
        return tud_control_status(rhport, req);
    case VREQ_DAC_SET:
        if (in || chan != 0 || value > 4095 || !dac_hw_is_enabled())
            return false;
        dac_hw_set(value);
        return tud_control_status(rhport, req);
    case VREQ_DAC_GET: {
        if (!in || chan != 0)
            return false;
        uint16_t code = dac_hw_get();
        vreq_buf[0] = (uint8_t)code;
        vreq_buf[1] = (uint8_t)(code >> 8);
        return tud_control_xfer(rhport, req, vreq_buf, (uint16_t)TU_MIN(req->wLength, 2));
    }
    default:
        return false;   // STALL
    }
}
