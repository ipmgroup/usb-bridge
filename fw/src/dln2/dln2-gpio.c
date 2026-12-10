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

#define LOG1(...)   do {} while (0)
#define LOG2(...)   do {} while (0)

#define DLN2_GPIO_CMD(cmd)       DLN2_CMD(cmd, DLN2_MODULE_GPIO)

#define DLN2_GPIO_GET_PIN_COUNT         DLN2_GPIO_CMD(0x01)
#define DLN2_GPIO_SET_DEBOUNCE          DLN2_GPIO_CMD(0x04)
#define DLN2_GPIO_PIN_GET_VAL           DLN2_GPIO_CMD(0x0B)
#define DLN2_GPIO_PIN_SET_OUT_VAL       DLN2_GPIO_CMD(0x0C)
#define DLN2_GPIO_PIN_GET_OUT_VAL       DLN2_GPIO_CMD(0x0D)
#define DLN2_GPIO_CONDITION_MET_EV      DLN2_GPIO_CMD(0x0F)
#define DLN2_GPIO_PIN_ENABLE            DLN2_GPIO_CMD(0x10)
#define DLN2_GPIO_PIN_DISABLE           DLN2_GPIO_CMD(0x11)
#define DLN2_GPIO_PIN_SET_DIRECTION     DLN2_GPIO_CMD(0x13)
#define DLN2_GPIO_PIN_GET_DIRECTION     DLN2_GPIO_CMD(0x14)
#define DLN2_GPIO_PIN_SET_EVENT_CFG     DLN2_GPIO_CMD(0x1E)

#define DLN2_GPIO_EVENT_NONE            0
#define DLN2_GPIO_EVENT_CHANGE          1
#define DLN2_GPIO_EVENT_LVL_HIGH        2
#define DLN2_GPIO_EVENT_LVL_LOW         3

#define DLN2_GPIO_NUM_PINS  IO_NUM_PINS
#define LED_PIN             IO_PIN_LED

#define GPIO_IRQ_EDGE_FALL  1u
#define GPIO_IRQ_EDGE_RISE  2u

// STM32 EXTI has one line per pin number, shared by all ports: which DLN2
// pin owns EXTI line n (0xff = none).
static uint8_t exti_owner[16];

#define get_bit(n, var)     ((var >> (n)) & 1U)

#define assign_bit(n, var, val)     \
    do{                             \
        if (val)                    \
            (var) |= 1U << (n);     \
        else                        \
            (var) &= ~(1U << (n));  \
    } while (0)

static uint32_t prev_values;

struct dln2_gpio_event {
    uint8_t gpio;
    uint8_t events;
    uint8_t value;
};

#define DLN2_GPIO_MAX_EVENTS    32
static struct dln2_gpio_event dln2_gpio_events[DLN2_GPIO_MAX_EVENTS];
uint16_t dln2_gpio_event_count;

static const char *dln2_gpio_id_to_name(uint16_t id)
{
    switch (id) {
    case DLN2_GPIO_GET_PIN_COUNT:
        return "GPIO_GET_PIN_COUNT";
    case DLN2_GPIO_SET_DEBOUNCE:
        return "GPIO_SET_DEBOUNCE";
    case DLN2_GPIO_PIN_GET_VAL:
        return "GPIO_PIN_GET_VAL";
    case DLN2_GPIO_PIN_SET_OUT_VAL:
        return "GPIO_PIN_SET_OUT_VAL";
    case DLN2_GPIO_PIN_GET_OUT_VAL:
        return "GPIO_PIN_GET_OUT_VAL";
    case DLN2_GPIO_CONDITION_MET_EV:
        return "GPIO_CONDITION_MET_EV";
    case DLN2_GPIO_PIN_ENABLE:
        return "GPIO_PIN_ENABLE";
    case DLN2_GPIO_PIN_DISABLE:
        return "GPIO_PIN_DISABLE";
    case DLN2_GPIO_PIN_SET_DIRECTION:
        return "GPIO_PIN_SET_DIRECTION";
    case DLN2_GPIO_PIN_GET_DIRECTION:
        return "GPIO_PIN_GET_DIRECTION";
    case DLN2_GPIO_PIN_SET_EVENT_CFG:
        return "GPIO_PIN_SET_EVENT_CFG";
    }
    return NULL;
}

static int dln2_gpio_slot_pin_val(struct dln2_slot *slot, uint8_t *val)
{
    size_t len = dln2_slot_header_data_size(slot);
    if ((!val && len != 2) || (val && len != 3))
        return -1;

    void *data = dln2_slot_header_data(slot);
    uint16_t *pin = data;
    if (*pin > (DLN2_GPIO_NUM_PINS - 1))
        return -1;

    if (val)
        *val = *(uint8_t *)(data + 2);

    const struct dln2_header *hdr = dln2_slot_header(slot);
    const char *name = dln2_gpio_id_to_name(hdr->id);
    if (name)
        LOG1("\n%s: ", name);
    else
        LOG1("DLN_GPIO UNKNOWN 0x%02x: ", hdr->id);
    LOG1("pin=%u val=%d\n", *pin, val ? *val : -1);

    return *pin;
}

#define DLN2_GPIO_GET_PIN_VERIFY(_slot, _pin, _val)                     \
    (_pin) = dln2_gpio_slot_pin_val((_slot), (_val));                   \
    if ((_pin) < 0 || !dln2_pin_is_requested((_pin), DLN2_MODULE_GPIO))     \
        return dln2_response_error((_slot), DLN2_RES_INVALID_PIN_NUMBER)

static bool dln2_gpio_response_pin_val(struct dln2_slot *slot, uint16_t pin, uint8_t *val)
{
    uint8_t *data = dln2_slot_response_data(slot);
    put_unaligned_le16(pin, data);
    if (val)
        data[2] = *val;

    LOG1("GPIO RSP: pin=%u val=%d\n", pin, val ? *val : -1);

    return dln2_response(slot, val ? 3 : 2);
}

// Enable edge interrupts (GPIO_IRQ_EDGE_* mask) on a pin, 0 disables.
// Returns false if the pin's EXTI line belongs to another pin.
static bool dln2_gpio_irq_set(uint pin, uint32_t edges)
{
    const io_pin_t *p = &io_pins[pin];
    uint line = p->pin;
    uint32_t bit = 1u << line;

    if (exti_owner[line] != 0xff && exti_owner[line] != pin)
        return edges == 0;

    __disable_irq();
    EXTI->IMR1 &= ~bit;
    EXTI->RTSR1 &= ~bit;
    EXTI->FTSR1 &= ~bit;
    EXTI->RPR1 = bit;
    EXTI->FPR1 = bit;
    if (edges) {
        uint port = ((uint32_t)p->port - GPIOA_BASE) / (GPIOB_BASE - GPIOA_BASE);
        volatile uint32_t *cr = &EXTI->EXTICR[line >> 2];
        uint sh = 8u * (line & 3u);
        *cr = (*cr & ~(0xffu << sh)) | (port << sh);
        if (edges & GPIO_IRQ_EDGE_RISE)
            EXTI->RTSR1 |= bit;
        if (edges & GPIO_IRQ_EDGE_FALL)
            EXTI->FTSR1 |= bit;
        EXTI->IMR1 |= bit;
        exti_owner[line] = pin;
        NVIC_EnableIRQ((IRQn_Type)(EXTI0_IRQn + line));
    } else {
        exti_owner[line] = 0xff;
        NVIC_DisableIRQ((IRQn_Type)(EXTI0_IRQn + line));
    }
    __enable_irq();
    return true;
}

static bool dln2_gpio_pin_enable(struct dln2_slot *slot, bool enable)
{
    int pin = dln2_gpio_slot_pin_val(slot, NULL);
    if (pin < 0)
        return dln2_response_error(slot, DLN2_RES_INVALID_PIN_NUMBER);

    LOG1("%s: pin=%u enable=%u\n", __func__, pin, enable);
    if (enable) {
        int res = dln2_pin_request(pin, DLN2_MODULE_GPIO);
        if (res)
            return dln2_response_error(slot, res);

        if (pin != LED_PIN) {
            io_set_mode(pin, IO_MODE_INPUT);
            io_set_pull(pin, IO_PULL_DOWN); // same default as the Pico firmware
        }
    } else {
        int res = dln2_pin_free(pin, DLN2_MODULE_GPIO);
        if (res)
            return dln2_response_error(slot, res);
        if (pin != LED_PIN) {
            dln2_gpio_irq_set(pin, 0);
            io_set_mode(pin, IO_MODE_INPUT);
            io_set_pull(pin, IO_PULL_NONE);
        }
    }
    return dln2_response(slot, 0);
}

static bool dln2_gpio_pin_set_event_cfg(struct dln2_slot *slot)
{
    struct {
        uint16_t pin;
        uint8_t type;
        uint16_t period;
    } TU_ATTR_PACKED *cmd = dln2_slot_header_data(slot);

    DLN2_VERIFY_COMMAND_SIZE(slot, sizeof(*cmd));

    LOG1("\nDLN2_GPIO_PIN_SET_EVENT_CFG: pin=%u type=%u period=%u\n", cmd->pin, cmd->type, cmd->period);

    if (!dln2_pin_is_requested(cmd->pin, DLN2_MODULE_GPIO))
        return dln2_response_error(slot, DLN2_RES_INVALID_PIN_NUMBER);

    if (cmd->period)
        return dln2_response_error(slot, DLN2_RES_INVALID_EVENT_PERIOD);

    if (cmd->pin == LED_PIN)
        return dln2_response_error(slot, DLN2_RES_INVALID_VALUE);

    assign_bit(cmd->pin, prev_values, io_get(cmd->pin));

    uint32_t edges;
    switch (cmd->type) {
    case DLN2_GPIO_EVENT_NONE:
        edges = 0;
        break;
    // The Linux driver always uses this so we don't know which edge(s) it actually cares about.
    case DLN2_GPIO_EVENT_CHANGE:
        edges = GPIO_IRQ_EDGE_FALL | GPIO_IRQ_EDGE_RISE;
        break;
    // With period=0 these are edge events according to the docs:
    // http://dlnware.com/dll/DLN_GPIO_EVENT_LEVEL_HIGH-Events
    case DLN2_GPIO_EVENT_LVL_HIGH:
        edges = GPIO_IRQ_EDGE_RISE;
        break;
    case DLN2_GPIO_EVENT_LVL_LOW:
        edges = GPIO_IRQ_EDGE_FALL;
        break;
    default:
        return dln2_response_error(slot, DLN2_RES_INVALID_EVENT_TYPE);
    }
    // Another pin with the same number already uses this EXTI line
    if (!dln2_gpio_irq_set(cmd->pin, edges))
        return dln2_response_error(slot, DLN2_RES_PIN_IN_USE);

    return dln2_response(slot, 0);
}

bool dln2_handle_gpio(struct dln2_slot *slot)
{
    struct dln2_header *hdr = dln2_slot_header(slot);
    uint8_t val;
    int pin;

    switch (hdr->id) {
    case DLN2_GPIO_GET_PIN_COUNT:
        LOG1("DLN2_GPIO_GET_PIN_COUNT\n");
        if (dln2_slot_header_data_size(slot))
            return dln2_response_error(slot, DLN2_RES_INVALID_COMMAND_SIZE);
        return dln2_response_u16(slot, DLN2_GPIO_NUM_PINS);
    case DLN2_GPIO_SET_DEBOUNCE:
        // The Linux driver can set the default debounce value, but it does not enable it for the pin?!
        // The DLN-2 adapter does not support debounce, but 4M and 4S do.
        LOG1("DLN2_GPIO_SET_DEBOUNCE\n");
        return dln2_response_error(slot, DLN2_RES_COMMAND_NOT_SUPPORTED);
    case DLN2_GPIO_PIN_GET_VAL:
        DLN2_GPIO_GET_PIN_VERIFY(slot, pin, NULL);
        val = io_get(pin);
        return dln2_gpio_response_pin_val(slot, pin, &val);
    case DLN2_GPIO_PIN_SET_OUT_VAL:
        DLN2_GPIO_GET_PIN_VERIFY(slot, pin, &val);
        io_put(pin, val);
        return dln2_gpio_response_pin_val(slot, pin, NULL);
    case DLN2_GPIO_PIN_GET_OUT_VAL:
        DLN2_GPIO_GET_PIN_VERIFY(slot, pin, NULL);
        val = io_get_out(pin);
        return dln2_gpio_response_pin_val(slot, pin, &val);
    case DLN2_GPIO_PIN_ENABLE:
        return dln2_gpio_pin_enable(slot, true);
    case DLN2_GPIO_PIN_DISABLE:
        return dln2_gpio_pin_enable(slot, false);
    case DLN2_GPIO_PIN_SET_DIRECTION:
        DLN2_GPIO_GET_PIN_VERIFY(slot, pin, &val);
        if (pin == LED_PIN && !val)
            return dln2_response_error(slot, DLN2_RES_INVALID_VALUE);
        if (pin != LED_PIN)
            io_set_mode(pin, val ? IO_MODE_OUTPUT : IO_MODE_INPUT);
        return dln2_gpio_response_pin_val(slot, pin, NULL);
    case DLN2_GPIO_PIN_GET_DIRECTION:
        DLN2_GPIO_GET_PIN_VERIFY(slot, pin, NULL);
        val = io_is_output(pin);
        return dln2_gpio_response_pin_val(slot, pin, &val);
    case DLN2_GPIO_PIN_SET_EVENT_CFG:
        return dln2_gpio_pin_set_event_cfg(slot);
    default:
        LOG1("GPIO command not supported: 0x%04x\n", hdr->id);
        return dln2_response_error(slot, DLN2_RES_COMMAND_NOT_SUPPORTED);
    }
}

static bool dln2_gpio_queue_event(struct dln2_gpio_event *event)
{
    struct {
        uint16_t count;
        uint8_t type;
        uint16_t pin;
        uint8_t value;
    } TU_ATTR_PACKED *ev;

    LOG1("%s(gpio=%u, value=%u)\n", __func__, event->gpio, event->value);

    struct dln2_slot *slot = dln2_get_slot();
    if (!slot) {
        LOG1("Run out of slots!\n");
        LOG2("-\n");
        return false;
    }

    struct dln2_header *hdr = dln2_slot_header(slot);
    hdr->size = sizeof(*hdr) + sizeof(*ev);
    hdr->id = DLN2_GPIO_CONDITION_MET_EV;
    hdr->echo = 0;
    hdr->handle = DLN2_HANDLE_EVENT;

    ev = dln2_slot_header_data(slot);
    // The Linux driver ignores count and type
    ev->count = dln2_gpio_event_count;
    ev->type = 0;
    ev->pin = event->gpio;
    ev->value = event->value;

    dln2_print_slot(slot);
    dln2_queue_slot_in(slot);

    return true;
}

void dln2_gpio_task(void)
{
    bool queued;

    do {
        queued = false;
        uint32_t ints = __get_PRIMASK();
        __disable_irq();

        if (dln2_gpio_events[0].events) {
            if (dln2_gpio_queue_event(&dln2_gpio_events[0])) {
                for (int i = 0; i < (DLN2_GPIO_MAX_EVENTS - 1); i++) {
                    dln2_gpio_events[i] = dln2_gpio_events[i + 1];
                }
                dln2_gpio_events[DLN2_GPIO_MAX_EVENTS - 1].events = 0;
                queued = true;
            }
        }
        __set_PRIMASK(ints);
    } while (queued);
}

static void dln2_gpio_irq_callback(uint gpio, uint32_t events)
{
    if (gpio >= DLN2_GPIO_NUM_PINS)
        return;

    bool prev_value = get_bit(gpio, prev_values);
    bool value;

    if (events == (GPIO_IRQ_EDGE_FALL | GPIO_IRQ_EDGE_RISE))
        value = io_get(gpio);
    else if (events == GPIO_IRQ_EDGE_FALL)
        value = 0;
    else if (events == GPIO_IRQ_EDGE_RISE)
        value = 1;
    else
        return;

    if (events == (GPIO_IRQ_EDGE_FALL | GPIO_IRQ_EDGE_RISE))
        LOG2("B");
    else if (events == GPIO_IRQ_EDGE_FALL)
        LOG2("F");
    else if (events == GPIO_IRQ_EDGE_RISE)
        LOG2("R");
    else {
        LOG2("N\n");
        return;
    }

    LOG1("%s: gpio=%u events=0x%x value=%u prev_value=%u %s\n",
         __func__, gpio, events, value, prev_value, prev_value == value ? "SKIP" : "");

    if (prev_value == value) {
        LOG2(" X\n");
        return;
    }

    assign_bit(gpio, prev_values, value);
    dln2_gpio_event_count++;

    uint i;
    for (i = 0; i < DLN2_GPIO_MAX_EVENTS; i++) {
        if (!dln2_gpio_events[i].events)
            break;
    }

    if (i == DLN2_GPIO_MAX_EVENTS) {
        LOG1("dln2_gpio_events is FULL\n");
        return;
    }

    dln2_gpio_events[i].gpio = gpio;
    dln2_gpio_events[i].events = events;
    dln2_gpio_events[i].value = value;
    LOG2("%u\n", value);
}

static void dln2_gpio_exti(uint line)
{
    uint32_t bit = 1u << line;
    uint32_t events = 0;
    if (EXTI->RPR1 & bit) {
        EXTI->RPR1 = bit;
        events |= GPIO_IRQ_EDGE_RISE;
    }
    if (EXTI->FPR1 & bit) {
        EXTI->FPR1 = bit;
        events |= GPIO_IRQ_EDGE_FALL;
    }
    uint pin = exti_owner[line];
    if (pin == 0xff || !events)
        return;
    // Both edges latched, or the configured edge type: use the level now.
    if (events == (GPIO_IRQ_EDGE_FALL | GPIO_IRQ_EDGE_RISE) ||
        ((EXTI->RTSR1 & bit) && (EXTI->FTSR1 & bit)))
        events = GPIO_IRQ_EDGE_FALL | GPIO_IRQ_EDGE_RISE;
    dln2_gpio_irq_callback(pin, events);
}

#define EXTI_HANDLER(n) void EXTI##n##_IRQHandler(void); void EXTI##n##_IRQHandler(void) { dln2_gpio_exti(n); }
EXTI_HANDLER(0) EXTI_HANDLER(1) EXTI_HANDLER(2) EXTI_HANDLER(3)
EXTI_HANDLER(4) EXTI_HANDLER(5) EXTI_HANDLER(6) EXTI_HANDLER(7)
EXTI_HANDLER(8) EXTI_HANDLER(9) EXTI_HANDLER(10) EXTI_HANDLER(11)
EXTI_HANDLER(12) EXTI_HANDLER(13) EXTI_HANDLER(14) EXTI_HANDLER(15)

void dln2_gpio_init(void)
{
    memset(exti_owner, 0xff, sizeof(exti_owner));
    for (uint i = 0; i < 16; i++)
        NVIC_SetPriority((IRQn_Type)(EXTI0_IRQn + i), 2);
}
