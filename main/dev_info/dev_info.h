#pragma once

#include <stdbool.h>
#include <stddef.h>

/* -----------------------------------------------------------------------
 * Device identity -- what tells one ESDeck from another when several are
 * plugged into the same PC.
 *
 *   serial : 12 upper-case hex digits of the factory base MAC (eFuse),
 *            e.g. "7CDFA1B2C3D4". Fixed for the chip's lifetime. Used as
 *            the USB serial number string, so Windows (which keys device
 *            instances on VID + PID + serial) sees each board as its own
 *            device, and ESDeckPC can tell them apart.
 *   name   : what people read. Printable ASCII (0x20..0x7E), 1..16 chars,
 *            no leading/trailing space. Kept in NVS, so it travels with
 *            the device to any PC. Defaults to "ESDeck-" + last 4 serial
 *            digits until something sets it.
 *
 * The name is only a label -- it never feeds into the USB descriptors, so
 * renaming doesn't make Windows re-enumerate anything.
 * ----------------------------------------------------------------------- */

#define DEV_SERIAL_LEN   12   /* hex digits, without NUL */
#define DEV_NAME_MAX     16   /* chars, without NUL */

/* Call once at boot, after nvs_manager_init() and before
 * usb_manager_init() (the USB string descriptor needs the serial). */
void dev_info_init(void);

/* Static string, valid forever after dev_info_init(). */
const char *dev_info_serial(void);

/* Copy of the current name (NUL-terminated, truncated to out_size).
 * Safe from any task. */
void dev_info_get_name(char *out, size_t out_size);

/* true if name is acceptable as-is (see the rules above). */
bool dev_info_name_valid(const char *name);

/* Validate, store in NVS and make it current. false (nothing changed) if
 * name is invalid or the NVS write failed. Writes flash -- call from the
 * LVGL thread / a worker, not the TinyUSB task. */
bool dev_info_set_name(const char *name);
