// I2C and ADC are the next step (docs/PINOUT.md); until then the host drivers
// get "command not supported" and fail their probe cleanly.
#include "dln2.h"

bool dln2_handle_i2c(struct dln2_slot *slot)
{
    return dln2_response_error(slot, DLN2_RES_COMMAND_NOT_SUPPORTED);
}

bool dln2_handle_adc(struct dln2_slot *slot)
{
    return dln2_response_error(slot, DLN2_RES_COMMAND_NOT_SUPPORTED);
}
