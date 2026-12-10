// SPDX-License-Identifier: CC0-1.0
// Vendor control requests on EP0 for the DAC (not part of DLN2).
//
// Device-recipient vendor requests need no interface claim, so user space can
// use them through libusb while the kernel dln2 driver keeps interface 0.
//
//   bmRequestType 0x40 (OUT, vendor, device) / 0xC0 (IN, vendor, device)
//
//   req  dir  wValue        wIndex  data         meaning
//   0x10 IN   0             0       12 B info    struct below
//   0x11 OUT  buffer (0/1)  channel -            enable channel, calibrate if buffered
//   0x12 OUT  0             channel -            disable channel (pin high-Z)
//   0x13 OUT  code 0..4095  channel -            set output code
//   0x14 IN   0             channel 2 B          code on the output (DOR), LE
//
// info (little endian): u8 version, u8 channels, u8 bits, u8 flags
// (bit0 enabled, bit1 buffer), u16 vdda_mv, u16 code, u8 trim, u8 pin
// (0x04 = PA4), u16 reserved.
#ifndef VENDOR_CTRL_H_
#define VENDOR_CTRL_H_

#define VREQ_DAC_INFO     0x10
#define VREQ_DAC_ENABLE   0x11
#define VREQ_DAC_DISABLE  0x12
#define VREQ_DAC_SET      0x13
#define VREQ_DAC_GET      0x14

#endif
