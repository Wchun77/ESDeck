#pragma once

/* -----------------------------------------------------------------------
 * Device identity on screen (several ESDecks on one PC, see dev_info.h):
 *   - PC renames the device (HID_SYS_CMD_NAME_SET): saved to NVS, the PC
 *     gets a HID_DEV_PAGE reply, and the new name is shown like Identify
 *   - PC asks the device to identify itself (HID_SYS_CMD_IDENTIFY): the
 *     name (and serial, small) full screen for a couple of seconds, on the
 *     top layer above whatever mode is showing; a tap dismisses it early
 * ----------------------------------------------------------------------- */

/* Hook up the PC side. Call once at boot, from the LVGL thread. */
void ui_identity_init(void);

/* Show the name overlay (also used after a rename). LVGL thread only. */
void ui_identity_show(void);
