// SPDX-License-Identifier: CC0-1.0
// USB descriptors: DLN2 vendor interface 0 (the Linux dln2 driver only binds
// interface 0) plus two CDC-ACM serial ports, like the Pico USB I/O board.
// Endpoints are 512 B on high speed, 64 B on full speed.
#include <string.h>
#include "bsp/board_api.h"
#include "tusb.h"

#define USB_VID 0x1d50
#define USB_PID 0x6171
#define USB_BCD 0x0100  // firmware version, shown as bcdDevice

enum {
    ITF_DLN2 = 0,
    ITF_CDC0_CMD,
    ITF_CDC0_DATA,
    ITF_CDC1_CMD,
    ITF_CDC1_DATA,
    ITF_TOTAL,
};

enum {
    STR_LANG = 0,
    STR_MANUFACTURER,
    STR_PRODUCT,
    STR_SERIAL,
    STR_DLN2,
    STR_CDC0,
    STR_CDC1,
};

#define EP_DLN2_OUT   0x01
#define EP_DLN2_IN    0x81
#define EP_CDC0_NOTIF 0x82
#define EP_CDC0_OUT   0x03
#define EP_CDC0_IN    0x83
#define EP_CDC1_NOTIF 0x84
#define EP_CDC1_OUT   0x05
#define EP_CDC1_IN    0x85

static tusb_desc_device_t const desc_device = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    // IAD for the CDC functions
    .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = USB_VID,
    .idProduct = USB_PID,
    .bcdDevice = USB_BCD,
    .iManufacturer = STR_MANUFACTURER,
    .iProduct = STR_PRODUCT,
    .iSerialNumber = STR_SERIAL,
    .bNumConfigurations = 1,
};

uint8_t const *tud_descriptor_device_cb(void) { return (uint8_t const *)&desc_device; }

#define CONFIG_TOTAL_LEN (TUD_CONFIG_DESC_LEN + TUD_VENDOR_DESC_LEN + 2 * TUD_CDC_DESC_LEN)

#define CONFIG_DESC(_ep)                                                                    \
    TUD_CONFIG_DESCRIPTOR(1, ITF_TOTAL, 0, CONFIG_TOTAL_LEN, 0x00, 100),                    \
    TUD_VENDOR_DESCRIPTOR(ITF_DLN2, STR_DLN2, EP_DLN2_OUT, EP_DLN2_IN, _ep),                \
    TUD_CDC_DESCRIPTOR(ITF_CDC0_CMD, STR_CDC0, EP_CDC0_NOTIF, 16, EP_CDC0_OUT, EP_CDC0_IN, _ep), \
    TUD_CDC_DESCRIPTOR(ITF_CDC1_CMD, STR_CDC1, EP_CDC1_NOTIF, 16, EP_CDC1_OUT, EP_CDC1_IN, _ep)

static uint8_t const desc_fs[] = { CONFIG_DESC(64) };
static uint8_t const desc_hs[] = { CONFIG_DESC(512) };

TU_VERIFY_STATIC(sizeof(desc_fs) == CONFIG_TOTAL_LEN, "config size");

#if TUD_OPT_HIGH_SPEED
static tusb_desc_device_qualifier_t const desc_qualifier = {
    .bLength = sizeof(tusb_desc_device_qualifier_t),
    .bDescriptorType = TUSB_DESC_DEVICE_QUALIFIER,
    .bcdUSB = 0x0200,
    .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .bNumConfigurations = 1,
    .bReserved = 0,
};
static uint8_t desc_other_speed[CONFIG_TOTAL_LEN];

uint8_t const *tud_descriptor_device_qualifier_cb(void) { return (uint8_t const *)&desc_qualifier; }

uint8_t const *tud_descriptor_other_speed_configuration_cb(uint8_t index)
{
    (void)index;
    memcpy(desc_other_speed, tud_speed_get() == TUSB_SPEED_HIGH ? desc_fs : desc_hs, CONFIG_TOTAL_LEN);
    desc_other_speed[1] = TUSB_DESC_OTHER_SPEED_CONFIG;
    return desc_other_speed;
}
#endif

uint8_t const *tud_descriptor_configuration_cb(uint8_t index)
{
    (void)index;
#if TUD_OPT_HIGH_SPEED
    return tud_speed_get() == TUSB_SPEED_HIGH ? desc_hs : desc_fs;
#else
    return desc_fs;
#endif
}

static char const *strings[] = {
    [STR_MANUFACTURER] = "usb-bridge",
    [STR_PRODUCT] = "USB IO bridge",
    [STR_DLN2] = "DLN2",
    [STR_CDC0] = "USB IO bridge UART0",
    [STR_CDC1] = "USB IO bridge UART1",
};
static uint16_t desc_str[33];

uint16_t const *tud_descriptor_string_cb(uint8_t index, uint16_t langid)
{
    (void)langid;
    size_t n;
    if (index == STR_LANG) {
        desc_str[1] = 0x0409;
        n = 1;
    } else if (index == STR_SERIAL) {
        n = board_usb_get_serial(desc_str + 1, 32);
    } else {
        if (index >= TU_ARRAY_SIZE(strings) || !strings[index]) return NULL;
        const char *s = strings[index];
        n = strlen(s);
        if (n > 32) n = 32;
        for (size_t i = 0; i < n; i++) desc_str[1 + i] = s[i];
    }
    desc_str[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2 * n + 2));
    return desc_str;
}
