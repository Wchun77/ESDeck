#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "tinyusb.h"
#include "tusb.h"

/* Feature report payload size (bytes). Must match the HID descriptor
 * Report Count and the PC-side REPORT_SIZE (which adds 1 for Report ID). */
#define HID_FEATURE_PAYLOAD_SIZE 64

/* Vendor IN report size (ESP -> PC). Every IN report is this long on the
 * wire, zero-padded; the meaningful bytes of each report type are listed
 * with it below. PC side reads 65 (adds the report ID byte). */
#define HID_VENDOR_IN_LEN        64

/* Deck action IN report (ESP -> PC). A Deck button press sends that
 * button's action as UTF-8 JSON text (label + action fields, as in the
 * deck config), split into chunks:
 *   { HID_ACTION_PAGE, msg_id, seq, flags, total_lo, total_hi, data[58] }
 *   msg_id : +1 per message; a new id makes the PC drop an unfinished one
 *   seq    : chunk index within the message, from 0
 *   flags  : HID_ACTION_FLAG_FIRST / _LAST
 *   total  : whole message length in bytes (uint16 LE)
 * The PC reassembles all chunks before decoding -- a multi-byte UTF-8
 * character can be split across two chunks. */
#define HID_ACTION_PAGE          0xFB
#define HID_ACTION_FLAG_FIRST    0x01
#define HID_ACTION_FLAG_LAST     0x02
#define HID_ACTION_MAX_LEN       4096

/* Firmware update from ESDeckPC over HID.
 * PC -> ESP (Feature report, [0] = cmd):
 *   HID_OTA_CMD_BEGIN : [1..4] image size (uint32 LE)
 *   HID_OTA_CMD_DATA  : [1..2] chunk seq (uint16 LE, from 0), [3..63] data
 *                       (61 bytes per chunk, the last one shorter -- the
 *                       ESP knows the size, padding is ignored)
 *   HID_OTA_CMD_ABORT : give up
 * ESP -> PC (IN report): { HID_OTA_PAGE, status, value (uint32 LE) }
 *   HID_OTA_ST_ERASED : erase done, writing starts (value 0)
 *   HID_OTA_ST_ACK    : value = bytes taken off the receive buffer so far;
 *                       the PC keeps at most HID_OTA_WINDOW bytes in flight
 *                       beyond the last ACK (receive buffer is twice that)
 *   HID_OTA_ST_DONE   : flashed and verified, rebooting
 *   HID_OTA_ST_ERROR  : value = HID_OTA_ERR_* */
#define HID_OTA_CMD_BEGIN        0x0B
#define HID_OTA_CMD_DATA         0x0C
#define HID_OTA_CMD_ABORT        0x0D
#define HID_OTA_PAGE             0xFA
#define HID_OTA_ST_ERASED        0x01
#define HID_OTA_ST_ACK           0x02
#define HID_OTA_ST_DONE          0x03
#define HID_OTA_ST_ERROR         0x04
#define HID_OTA_ERR_BUSY         1   /* an update is already running */
#define HID_OTA_ERR_SIZE         2   /* size 0 / too big */
#define HID_OTA_ERR_SEQ          3   /* chunk lost / out of order */
#define HID_OTA_ERR_OVERFLOW     4   /* PC ignored the window */
#define HID_OTA_ERR_FLASH        5   /* erase / write / verify failed (wrong image?) */
#define HID_OTA_ERR_NO_UI        6   /* no handler registered */
#define HID_OTA_CHUNK            61
#define HID_OTA_WINDOW           8192

/* PC -> ESP: switch to USB Mass Storage, same as Settings > Storage Mode
 * > Switch on the device. No payload. One-way: the HID interface is gone
 * afterwards, the device restarts when the PC ejects the drive. */
#define HID_SYS_CMD_STORAGE      0x0E

/* PC -> ESP: switch UI mode, same as Settings > Mode on the device.
 * Payload: [1] = mode (0 Deck, 1 Monitor, 2 Media, 3 Touchpad, 4 Canvas, 5 Mix;
 * the same numbers as the mode query reply). Storage Mode has its own
 * command above -- it isn't a UI mode (USB changes identity, one-way). */
#define HID_SYS_CMD_MODE         0x0F

/* PC -> ESP: the current mode's configs, same as Settings > Select Config
 * on the device (ESDeckPC's Device > Config menu).
 *   CMD_CFG_LIST   : [1] seq -- answered with one HID_CFG_PAGE IN report
 *                    per *.json in the current mode's config folder
 *   CMD_CFG_SELECT : [1] mode, [2..63] file name, NUL-terminated -- make it
 *                    that mode's active config and reload, same as Confirm
 *                    in the dialog. Ignored unless mode is the current mode
 *                    and the name is in its list.
 * Not for Canvas: its configs are on the PC already (a list request in
 * Canvas is answered with total = 0).
 *
 * ESP -> PC (IN report, page HID_CFG_PAGE): [1] seq, [2] mode, [3] index,
 * [4] total, [5] flags (HID_CFG_F_*), [6..63] file name, NUL-terminated.
 * total = 0: no configs (one entry with an empty name is still sent).
 * Names longer than HID_CFG_NAME_MAX - 1 bytes don't fit and are left out. */
#define HID_SYS_CMD_CFG_LIST     0x10
#define HID_SYS_CMD_CFG_SELECT   0x11
#define HID_CFG_PAGE             0xF8
#define HID_CFG_F_ACTIVE         0x01   /* the mode's config in use */
#define HID_CFG_NAME_MAX         58     /* name bytes incl. NUL in the IN report */

/* PC -> ESP: the current mode's side icon themes, same as Settings > Select
 * Theme on the device (ESDeckPC's Device > Theme menu, see ui/ui_theme.h).
 *   CMD_THEME_LIST   : [1] seq -- answered with one HID_THEME_PAGE IN report
 *                      per theme on the SD card. Default isn't listed: it's
 *                      "no theme", i.e. no entry flagged active.
 *   CMD_THEME_SELECT : [1] mode, [2..63] theme name, NUL-terminated, empty =
 *                      Default -- save it as that mode's theme and reload,
 *                      same as Confirm in the dialog. Ignored unless mode is
 *                      the current mode and the name is a theme on the card.
 * Not for Canvas: it has no theme (a list request in Canvas is answered
 * with total = 0).
 *
 * ESP -> PC (IN report, page HID_THEME_PAGE): same layout as HID_CFG_PAGE,
 * HID_CFG_F_ACTIVE marks the theme in use. total = 0: no themes (one entry
 * with an empty name is still sent). Older firmware ignores both commands
 * (no reply). */
#define HID_SYS_CMD_THEME_LIST   0x15
#define HID_SYS_CMD_THEME_SELECT 0x16
#define HID_THEME_PAGE           0xF6

/* PC -> ESP: send the device log (sys_log.h's 64KB ring buffer, the same
 * lines as Settings' log viewer) to ESDeckPC to save as a file.
 *   CMD_LOG_DUMP : [1] seq -- answered with HID_LOG_PAGE IN reports
 * ESP -> PC (IN report, page HID_LOG_PAGE): [1] seq, [2] flags (HID_LOG_F_*),
 * [3] n, [4 .. 4+n) log bytes (n <= HID_LOG_CHUNK; the last report may
 * carry n = 0). The dump is what the buffer held when the request came in:
 * lines logged while it's being sent aren't part of it. Sent by a task of
 * its own; a request while one is still going is ignored (the PC times
 * out and asks again). Older firmware ignores the command (no reply). */
#define HID_SYS_CMD_LOG_DUMP     0x17
#define HID_LOG_PAGE             0xF5
#define HID_LOG_F_FIRST          0x01
#define HID_LOG_F_LAST           0x02
#define HID_LOG_F_DROPPED        0x04   /* the buffer had wrapped: the oldest lines are gone */
#define HID_LOG_CHUNK            60

/* Device identity (several ESDecks on one PC, see dev_info.h).
 *   CMD_NAME_GET : no payload -- answered with one HID_DEV_PAGE IN report
 *   CMD_NAME_SET : [1..] new name, NUL-terminated (ASCII, <= 16 chars) --
 *                  stored in NVS, answered with HID_DEV_PAGE (status says
 *                  whether it was taken; the name field is the one now in
 *                  use either way)
 *   CMD_IDENTIFY : no payload -- the device shows its name full screen for
 *                  a couple of seconds, so you can tell which one is which
 *
 * ESP -> PC (IN report, page HID_DEV_PAGE): [1] status (HID_DEV_ST_*),
 * [2..18] name, NUL-terminated, [19..31] serial (12 hex digits), NUL-
 * terminated -- same string as the USB serial number.
 * Older firmware ignores these commands (no reply): the PC falls back to
 * the USB serial number alone. */
#define HID_SYS_CMD_NAME_GET     0x12
#define HID_SYS_CMD_NAME_SET     0x13
#define HID_SYS_CMD_IDENTIFY     0x14
#define HID_DEV_PAGE             0xF7
#define HID_DEV_ST_OK            0x00
#define HID_DEV_ST_REJECTED      0x01   /* invalid name / NVS write failed */
#define HID_DEV_NAME_OFS         2
#define HID_DEV_NAME_FIELD       17     /* DEV_NAME_MAX + NUL */
#define HID_DEV_SERIAL_OFS       19
#define HID_DEV_SERIAL_FIELD     13     /* DEV_SERIAL_LEN + NUL */

/* Monitor OUT report command bytes (PC -> ESP) */
#define HID_MON_CMD_DATA         0x03
#define HID_MON_CMD_TIME         0x04
#define HID_MON_CMD_QUERY        0x05

/* Monitor control IN report bytes (ESP -> PC)
 * page = 0xFF signals a monitor control message, not a button press. */
#define HID_MON_PAGE_CTRL        0xFF
#define HID_MON_BTN_SUBSCRIBE    0x01
#define HID_MON_BTN_UNSUBSCRIBE  0x02
#define HID_MON_BTN_MODE_DECK    0x03
#define HID_MON_BTN_MODE_MONITOR 0x04
#define HID_MON_BTN_MODE_MEDIA   0x05
#define HID_MON_BTN_MODE_TOUCHPAD 0x06
#define HID_MON_BTN_MODE_CANVAS   0x07
#define HID_MON_BTN_MODE_MIX      0x08

/* -----------------------------------------------------------------------
 * Canvas mode (PC-rendered pages, see ui_canvas.c)
 *
 * ESDeckPC renders an HTML page (720 x 480) and sends what changed as
 * rectangles; the ESP only shows them and reports touches back. Sidebar
 * page icons (64 x 64) come from the PC the same way.
 *
 * PC -> ESP (Feature report, [0] = cmd, [1] = gen). gen is bumped by the
 * PC for every batch; REC/DATA/END with a gen other than the last BEGIN's
 * are dropped (a batch cut short by a newer one).
 *   CMD_BEGIN : [2] flags (HID_CANVAS_F_*), [3] page index, [4] page count
 *   CMD_REC   : starts one record --
 *               [2] type (HID_CANVAS_REC_*), [3] encoding (HID_CANVAS_ENC_*),
 *               [4..5] x (RECT) / slot (ICON), [6..7] y, [8..9] w, [10..11] h
 *               (uint16 LE), [12..15] data length (uint32 LE)
 *   CMD_DATA  : [2..63] next 62 bytes of the current record's data (the
 *               last one zero-padded; the length in CMD_REC is the truth)
 *   CMD_END   : batch complete
 *   CMD_CFG   : one entry of the config list asked for with EV_LIST, sent
 *               outside any batch -- [1] = the EV_LIST seq (not a gen),
 *               [2] index, [3] total, [4] flags (HID_CANVAS_CFG_F_*),
 *               [5..63] file name, UTF-8, NUL-terminated. total = 0: no
 *               configs (one entry with an empty name is still sent).
 * Batch = BEGIN, records, END. Without F_FULL the rectangles go straight
 * onto the page on screen; with F_FULL they go to the second buffer, which
 * is swapped in at END (the whole page arrives at once, no half-drawn
 * frame). F_ICONS: page count is valid and the sidebar icons follow (ICON
 * records, plus GEAR / SETTINGS_BG for the Settings look -- left out =
 * default glyph / plain bg), so the sidebar is rebuilt at END. F_EMPTY: the
 * PC has nothing to show (no config / no pages).
 *
 * Encodings (pixels are RGB565 little-endian, same as LVGL here):
 *   RAW  : w*h pixels
 *   RLE  : tokens -- byte n: n & 0x80 = run of (n & 0x7F) + 1 copies of the
 *          next pixel; otherwise n + 1 literal pixels follow
 *   JPEG : baseline JPEG, w x h (multiples of 16 from the PC)
 *
 * ESP -> PC (IN report, page HID_CANVAS_PAGE):
 *   EV_REQUEST : [2] page index, [3] reason (HID_CANVAS_REQ_*) -- send that
 *                page as a full batch (with icons for ENTER / SYNC)
 *   EV_TOUCH   : [2] action (HID_CANVAS_TOUCH_*), [3..4] x, [5..6] y
 *                (content coordinates, 0..719 / 0..479)
 *   EV_LEAVE   : left Canvas mode -- stop rendering
 *   EV_LIST    : [2] seq -- send the config list (CMD_CFG, one per config)
 *   EV_SELECT  : [2..63] config file name, NUL-terminated -- make it the
 *                active config (the PC's own selection follows) and send
 *                its first page as a full batch with icons
 * ----------------------------------------------------------------------- */
#define HID_CANVAS_CMD_BEGIN      0x20
#define HID_CANVAS_CMD_REC        0x21
#define HID_CANVAS_CMD_DATA       0x22
#define HID_CANVAS_CMD_END        0x23
#define HID_CANVAS_CMD_CFG        0x24

#define HID_CANVAS_CFG_F_ACTIVE   0x01   /* the config in use */
#define HID_CANVAS_CFG_NAME_MAX   59     /* name bytes incl. NUL in CMD_CFG */

#define HID_CANVAS_F_FULL         0x01
#define HID_CANVAS_F_EMPTY        0x02
#define HID_CANVAS_F_ICONS        0x04

#define HID_CANVAS_REC_RECT       1   /* page pixels, x/y/w/h */
#define HID_CANVAS_REC_ICON       2   /* sidebar page icon, x = slot, up to 64 x 64 */
#define HID_CANVAS_REC_GEAR       3   /* Settings gear icon, up to 64 x 64 */
#define HID_CANVAS_REC_SETTINGS_BG 4  /* Settings page background, x/y/w/h within 720 x 480 */

#define HID_CANVAS_ENC_RAW        0
#define HID_CANVAS_ENC_RLE        1
#define HID_CANVAS_ENC_JPEG       2

#define HID_CANVAS_PAGE           0xF9
#define HID_CANVAS_EV_REQUEST     0x01
#define HID_CANVAS_EV_TOUCH       0x02
#define HID_CANVAS_EV_LEAVE       0x03
#define HID_CANVAS_EV_LIST        0x04
#define HID_CANVAS_EV_SELECT      0x05

#define HID_CANVAS_REQ_ENTER      0
#define HID_CANVAS_REQ_PAGE       1
#define HID_CANVAS_REQ_SYNC       2   /* PC (re)connected while in Canvas mode */

#define HID_CANVAS_TOUCH_DOWN     0
#define HID_CANVAS_TOUCH_MOVE     1
#define HID_CANVAS_TOUCH_UP       2

/* Canvas commands (HID_CANVAS_CMD_*) are handed over raw, on the TinyUSB
 * task; ui_canvas.c does the rest. NULL = dropped. */
typedef void (*usb_hid_canvas_rx_cb_t)(const uint8_t *buf, uint16_t len);
void usb_hid_set_canvas_rx_cb(usb_hid_canvas_rx_cb_t cb);

/* Called (TinyUSB task) right after a mode query was answered with mode
 * 4 (Canvas) -- the PC just (re)connected, ui_canvas.c asks it for the
 * page. */
void usb_hid_set_canvas_sync_cb(void (*cb)(void));

/* Send one Canvas IN report (64 bytes, [0] = HID_CANVAS_PAGE). false if
 * not connected / endpoint busy -- caller retries. LVGL task. */
bool usb_hid_canvas_send(const uint8_t *report, size_t len);

/* lv_tick of the last Feature report from the PC (any command). ESDeckPC
 * syncs the time every 2 s, so this doubles as an "is ESDeckPC running"
 * heartbeat. 0 = nothing yet. */
uint32_t usb_hid_last_pc_rx_tick(void);

/* Media OUT report command byte (PC -> ESP), continuing after the monitor
 * cmd range above (0x03-0x05). Payload: position_ms(4B LE) +
 * duration_ms(4B LE) + playing(1B, 0/1). Numeric only for now -- title/
 * artist need a PC-rendered image pipeline (no CJK font on-device, see
 * project notes §4.1) and are not part of this protocol yet. */
#define HID_MEDIA_CMD_NOWPLAYING_PROGRESS  0x06

/* Media OUT report command byte (PC -> ESP): system output audio level for
 * the sidebar VU-meter bar. Payload: level(1B, 0-100). Simple single-value
 * VU meter for now (project notes §5 "簡單版") -- FFT band splitting for a
 * real spectrum bar is a later step. Sent at whatever cadence the PC side
 * chooses; ESP just displays the latest value it has, same
 * received/timeout convention as CMD_NOWPLAYING_PROGRESS. */
#define HID_MEDIA_CMD_AUDIO_LEVEL           0x07

/* Media OUT report commands (PC -> ESP), continued: cover art / title-
 * artist image transfer. Chunked over the same 64-byte Feature report
 * channel, reassembled and decoded on the ESP into a fixed-size RGB565
 * buffer per kind -- PC must resize/encode to exactly the target
 * dimensions below before sending; anything else is rejected. COVER is
 * decoded as JPEG (photographic thumbnail, esp_new_jpeg); INFO is decoded
 * as PNG (flat background + sharp text edges -- JPEG's lossy chroma
 * subsampling showed visible blocking artifacts around glyphs, PNG is
 * lossless and this content compresses to almost nothing anyway). See
 * project notes §4.3/§4.4. */
#define HID_MEDIA_CMD_NOWPLAYING_IMG_START  0x08
#define HID_MEDIA_CMD_NOWPLAYING_IMG_CHUNK  0x09
#define HID_MEDIA_CMD_NOWPLAYING_IMG_END    0x0A

/* Image "kind" byte, sent with START/CHUNK/END -- two independent transfer
 * slots so a cover update and an info-strip update can be in flight at the
 * same time without stepping on each other. */
#define HID_MEDIA_IMG_KIND_COVER  0
#define HID_MEDIA_IMG_KIND_INFO   1
#define HID_MEDIA_IMG_KIND_COUNT  2

/* Fixed target dimensions per kind (PC must encode to exactly this size,
 * ESP rejects a decoded JPEG whose header reports anything else). COVER
 * matches ui_media.c's cover art box; INFO is a single strip holding both
 * the title (top) and artist (bottom) lines, rendered PC-side since the
 * ESP has no CJK font on-device. */
#define HID_MEDIA_IMG_COVER_W  220
#define HID_MEDIA_IMG_COVER_H  220
#define HID_MEDIA_IMG_INFO_W   480
#define HID_MEDIA_IMG_INFO_H   70

/* Media control IN report bytes (ESP -> PC)
 * page = 0xFE signals a Media control message -- parallel, independent
 * namespace from the monitor 0xFF channel above (not a button press). */
#define HID_MEDIA_PAGE_CTRL       0xFE
#define HID_MEDIA_BTN_SUBSCRIBE   0x01
#define HID_MEDIA_BTN_UNSUBSCRIBE 0x02

/* Media control IN report bytes (ESP -> PC), continued: playback control
 * (ESP button press -> PC media session). One-shot commands, not gated by
 * subscribe state -- pressing these only does anything meaningful while
 * the ESP UI has them enabled (real data flowing), see ui_media.c. */
#define HID_MEDIA_BTN_PLAY_PAUSE  0x03
#define HID_MEDIA_BTN_NEXT        0x04
#define HID_MEDIA_BTN_PREV        0x05

/* Media control IN report bytes (ESP -> PC), continued: seek. Sent once on
 * slider release, not a live drag stream. Payload after the btn byte is
 * position_ms(4B LE): { HID_MEDIA_PAGE_CTRL, HID_MEDIA_BTN_SEEK,
 * pos_b0, pos_b1, pos_b2, pos_b3, 0, 0 }. */
#define HID_MEDIA_BTN_SEEK        0x06

/* Touchpad mode IN report (ESP -> PC). One report type carries everything,
 * so motion and a button transition that happened together reach the PC
 * in the right order (PC applies move, then wheel, then button diff):
 *   { HID_TP_PAGE, HID_TP_CMD_MOVE, dx_lo, dx_hi, dy_lo, dy_hi, wheel, btn_mask }
 *   dx/dy : int16 LE, raw touch pixels (PC applies sensitivity)
 *   wheel : int8 finger pixels on the wheel strip, + = scroll up
 *           (Windows sign; PC scales to fractional WHEEL_DELTA units)
 *   btn_mask : HID_TP_BTN_* state after this report
 * Horizontal wheel goes in its own report type (only sent when there's no
 * move/wheel/button to send that tick):
 *   { HID_TP_PAGE, HID_TP_CMD_HWHEEL, hwheel, btn_mask, 0, 0, 0, 0 }
 *   hwheel : int8 finger pixels, + = scroll right (Windows HWHEEL sign) */
#define HID_TP_PAGE         0xFD
#define HID_TP_CMD_MOVE     0x01
#define HID_TP_CMD_HWHEEL   0x02
#define HID_TP_BTN_LEFT     0x01
#define HID_TP_BTN_RIGHT    0x02
#define HID_TP_BTN_MIDDLE   0x04    /* mouse button 3 */
#define HID_TP_BTN_BACK     0x08    /* mouse button 4 / XBUTTON1 */
#define HID_TP_BTN_FORWARD  0x10    /* mouse button 5 / XBUTTON2 */

/* Touchpad input staging -- LVGL thread only (no locking inside).
 * Motion/wheel are accumulated and button states queued; nothing is sent
 * until usb_hid_tp_flush(), which sends at most one report per call and
 * never drops queued button states (a dropped "up" would leave the PC
 * button stuck). Call flush periodically (ui_touchpad.c: every 10 ms;
 * the IN endpoint itself polls every 1 ms). */
void usb_hid_tp_move(int dx, int dy);
void usb_hid_tp_wheel(int pixels);
void usb_hid_tp_hwheel(int pixels);
void usb_hid_tp_buttons(uint8_t mask);
void usb_hid_tp_flush(void);
/* Clear pending motion/wheel (queued button states are kept). */
void usb_hid_tp_reset_motion(void);

/* Keyboard IN report (ESP -> PC), mini keyboard (ui_keyboard.c):
 *   { HID_KB_PAGE, HID_KB_CMD_DOWN/UP, vk, mods, 0, 0, 0, 0 }
 *   vk   : Windows virtual-key code (PC sends it via SendInput as VK, not
 *          Unicode, so the Windows IME can turn it into Chinese)
 *   mods : HID_KB_MOD_* held for this key; PC presses them before the key
 *          down and releases them after the key up
 * Auto-repeat = repeated DOWN events, generated on the ESP. */
#define HID_KB_PAGE         0xFC
#define HID_KB_CMD_DOWN     0x01
#define HID_KB_CMD_UP       0x02
#define HID_KB_MOD_SHIFT    0x01
#define HID_KB_MOD_CTRL     0x02
#define HID_KB_MOD_ALT      0x04
#define HID_KB_MOD_WIN      0x08

/* Keyboard event queue -- LVGL thread only. Events are queued and sent in
 * order by usb_hid_kb_flush() (one report per call); never silently
 * dropped except when the queue is full, and a full queue always keeps
 * room for key-ups. */
bool usb_hid_kb_key(bool down, uint8_t vk, uint8_t mods);
void usb_hid_kb_flush(void);
bool usb_hid_kb_pending(void);

/* Input mode for the touchpad / keyboard queues above (LVGL thread):
 *   false (default) -- vendor reports on interface 0 (0xFD / 0xFC), turned
 *                      into SendInput by ESDeckPC
 *   true            -- standard keyboard + mouse reports on interface 1,
 *                      no ESDeckPC needed
 * Same queues, same callers; only the flush changes. Switching releases
 * everything held on the old path first. */
void usb_hid_set_native_input(bool native);
bool usb_hid_get_native_input(void);

/* -----------------------------------------------------------------------
 * Windows Precision Touchpad (USB interface 2)
 *
 * Touchpad mode's "Windows Touchpad" input: finger positions go to Windows
 * as-is and Windows does cursor speed, scrolling, taps and gestures (its
 * own Settings > Touchpad). Keyboard input still uses the native keyboard
 * (usb_hid_set_native_input(true) as well).
 *
 * usb_hid_ptp_report(): one frame -- every finger currently down on the pad
 * (tip = true) plus, once, each finger that just lifted (tip = false, last
 * position). id stays the same for a finger while it's down (0..3). x/y in
 * screen pixels. buttons: HID_TP_BTN_LEFT/RIGHT/MIDDLE. Queued and sent
 * right away when the endpoint is free, the rest by usb_hid_tp_flush().
 * ----------------------------------------------------------------------- */
#define HID_PTP_MAX_CONTACTS  3   /* = LVGL_PORT_TOUCH_MAX_POINTS; Windows needs 3..5 */

typedef struct {
    bool     tip;
    uint8_t  id;
    uint16_t x, y;
} usb_hid_ptp_contact_t;

void usb_hid_set_ptp(bool on);
void usb_hid_ptp_report(const usb_hid_ptp_contact_t *c, int n, uint8_t buttons);
bool usb_hid_ptp_host_ready(void);   /* Windows has switched the pad to PTP mode (Input Mode 3) */

void usb_hid_driver_install(void);

void usb_hid_activate(void);
void usb_hid_deactivate(void);

/* True if the device is currently attached/mounted. Tracked in software
 * (not read from tud_mounted()) -- see the s_conn_state comment in
 * usb_hid.c: on this port, tud_mounted() only clears on a real VBUS
 * session-end interrupt, so it never notices a self-initiated soft
 * disconnect (usb_hid_force_disconnect() below). Safe to call from
 * anywhere including the LVGL task. */
bool usb_hid_is_connected(void);

/* Force a soft USB disconnect / reconnect (toggles the pull-up) without
 * physically unplugging the cable. Two separate one-shot actions rather
 * than a combined "reconnect" so a UI toggle (Settings page's HID Status
 * row) can call whichever one matches the current state -- disconnect
 * stays disconnected until connect is called explicitly, useful for
 * manually testing the PC side's disconnect handling. Both are
 * non-blocking, safe to call from the LVGL task. usb_hid_is_connected()
 * reflects usb_hid_force_disconnect() immediately; after
 * usb_hid_force_connect() it stays false until the host actually
 * finishes re-enumerating (real TINYUSB_EVENT_ATTACHED, ~1-3s later). */
void usb_hid_force_disconnect(void);
void usb_hid_force_connect(void);

/* Register callback invoked whenever the device attaches/detaches (see
 * TINYUSB_EVENT_ATTACHED/DETACHED below). Pass NULL to unregister.
 * Already hopped onto the LVGL task via lvgl_port_async_call() before this
 * fires, same as the connect/disconnect toast it's called alongside --
 * safe to touch LVGL objects directly. */
typedef void (*usb_hid_conn_cb_t)(bool connected);
void usb_hid_set_conn_cb(usb_hid_conn_cb_t cb);

/* Queue a Deck action (JSON text; NUL terminator not needed) for sending
 * as HID_ACTION_PAGE chunks. Copies the data. LVGL thread only. Returns
 * false if HID isn't active, the queue is full or len is 0 / too long. */
bool usb_hid_send_action(const char *data, size_t len);

/* Firmware update over HID (see HID_OTA_*). usb_hid only moves bytes:
 * on BEGIN it calls the registered callback (from the TinyUSB task --
 * hop to the LVGL thread before touching UI), which starts a worker that
 * pulls the image with usb_hid_ota_read() and reports the end result with
 * usb_hid_ota_finish(). */
typedef void (*usb_hid_ota_begin_cb_t)(uint32_t size);
/* PC asked for Storage Mode (HID_SYS_CMD_STORAGE). Called from the
 * TinyUSB task -- hop to the LVGL thread before touching UI. */
typedef void (*usb_hid_storage_cb_t)(void);
void usb_hid_set_storage_cb(usb_hid_storage_cb_t cb);
/* PC asked for a UI mode (HID_SYS_CMD_MODE). Called from the TinyUSB
 * task -- hop to the LVGL thread before touching UI. */
typedef void (*usb_hid_mode_set_cb_t)(uint8_t mode);
void usb_hid_set_mode_set_cb(usb_hid_mode_set_cb_t cb);
/* PC asked for the config list / a config (HID_SYS_CMD_CFG_*). Called from
 * the TinyUSB task; name is a NUL-terminated copy, valid during the call. */
typedef void (*usb_hid_cfg_list_cb_t)(uint8_t seq);
typedef void (*usb_hid_cfg_select_cb_t)(uint8_t mode, const char *name);
void usb_hid_set_cfg_cbs(usb_hid_cfg_list_cb_t list_cb, usb_hid_cfg_select_cb_t select_cb);
/* Same for the theme list / a theme (HID_SYS_CMD_THEME_*); name "" = Default. */
void usb_hid_set_theme_cbs(usb_hid_cfg_list_cb_t list_cb, usb_hid_cfg_select_cb_t select_cb);
/* PC renamed the device / asked it to identify itself (HID_SYS_CMD_NAME_SET
 * / _IDENTIFY). Called from the TinyUSB task -- hop to the LVGL thread
 * (the name has to be written to NVS, and the UI redrawn). name is a
 * NUL-terminated copy, valid during the call. CMD_NAME_GET is answered by
 * usb_hid.c itself. */
typedef void (*usb_hid_name_set_cb_t)(const char *name);
typedef void (*usb_hid_identify_cb_t)(void);
void usb_hid_set_identity_cbs(usb_hid_name_set_cb_t name_cb, usb_hid_identify_cb_t identify_cb);
/* CMD_NAME_GET whose reply couldn't go out right away (vendor IN endpoint
 * busy, e.g. the mode reply sent just before): called from the TinyUSB
 * task so the reply can be retried from the LVGL thread. */
typedef void (*usb_hid_name_get_cb_t)(void);
void usb_hid_set_name_get_cb(usb_hid_name_get_cb_t cb);
/* One HID_DEV_PAGE report with the current name and serial. false if the
 * endpoint is busy or HID is off. */
bool usb_hid_send_dev_name(uint8_t status);
/* One config-list entry (HID_CFG_PAGE). false if the endpoint is busy or
 * HID is off -- the caller retries on its next tick. */
bool usb_hid_send_cfg_entry(uint8_t seq, uint8_t mode, uint8_t index, uint8_t total,
                            uint8_t flags, const char *name);
/* One theme-list entry (HID_THEME_PAGE), same layout and return value. */
bool usb_hid_send_theme_entry(uint8_t seq, uint8_t mode, uint8_t index, uint8_t total,
                              uint8_t flags, const char *name);
void usb_hid_set_ota_begin_cb(usb_hid_ota_begin_cb_t cb);
void usb_hid_ota_erased(void);                       /* worker: erase done */
int  usb_hid_ota_read(uint8_t *buf, size_t max);    /* worker: > 0 bytes, 0 = end, < 0 = error/timeout */
void usb_hid_ota_finish(bool ok);                    /* worker: DONE / ERROR to the PC, ends the session */

/* True from BEGIN until usb_hid_ota_finish(). While set, the PC's
 * Monitor / Media data and images are ignored (only time sync and mode
 * query still go through), and Touchpad mode stops sending input. */
bool usb_hid_ota_active(void);

/* Send monitor subscribe / unsubscribe control IN report */
bool usb_hid_monitor_subscribe(void);   /* false: HID off / endpoint busy, not sent */
void usb_hid_monitor_unsubscribe(void);

/* Send media subscribe / unsubscribe control IN report */
bool usb_hid_media_subscribe(void);     /* false: HID off / endpoint busy, not sent */
void usb_hid_media_unsubscribe(void);

/* Send media playback control IN report (ESP -> PC) */
void usb_hid_media_play_pause(void);
void usb_hid_media_next(void);
void usb_hid_media_prev(void);
void usb_hid_media_seek(uint32_t position_ms);

/* Reply to a CMD_QUERY with current UI mode.
 * mode: 0=deck, 1=monitor, 2=media, 3=touchpad (matches ui_mode_t in ui_settings.h --
 * usb_hid.c intentionally does not #include ui_settings.h to avoid a
 * layering dependency, so the caller passes the raw enum value). */
void usb_hid_reply_mode(uint8_t mode);

/* Mode reply ([0] 0xFF, [1] HID_MON_BTN_MODE_*) also carries what can be
 * used right now, [2..3] = uint16 LE bitmask:
 *   bit 0..7  UI modes, bit n = mode n (0 Deck .. 4 Canvas; room for more)
 *   bit 8..15 other features: HID_AVAIL_STORAGE = Storage Mode
 * 0 = not reported (older firmware) -- the PC treats everything as usable.
 * Filled in from the callback below (usb_hid.c doesn't know ui_mode_t). */
#define HID_AVAIL_STORAGE   (1u << 8)
void usb_hid_set_avail_query_cb(uint16_t (*cb)(void));

/* Called from the TinyUSB task right after a mode query has been answered
 * (ESDeckPC (re)connected). Mix mode uses it to repeat its Monitor / Media
 * subscriptions, which the PC can't infer from the mode alone. */
void usb_hid_set_query_hook(void (*cb)(void));

/* Register callback invoked when PC sends monitor data (OUT report).
 * Pass NULL to unregister. Called from the TinyUSB task context. */
void usb_hid_set_monitor_cb(void (*cb)(uint8_t cpu_usage, uint8_t cpu_temp,
                                       uint8_t ram_usage, uint8_t gpu_usage,
                                       uint8_t gpu_temp,  uint8_t gpu_vram,
                                       uint8_t cpu_freq,  uint8_t net_up,
                                       uint8_t net_down,  uint8_t disk_usage,
                                       uint8_t cpu_power, uint8_t gpu_power,
                                       uint8_t ssd_life));

/* Register callback invoked when PC sends CMD_TIME. Pass NULL to
 * unregister. Called from the TinyUSB task context -- raw field pass-
 * through only, no calendar math here (year/month/day/hour/min/sec as
 * sent by the PC; see sys_clock.c for lag compensation, drift correction
 * and wday derivation). Unlike usb_hid_set_monitor_cb(), this is
 * typically registered once at boot (my_ui_init() -> sys_clock_init()),
 * not per UI mode -- the PC may send CMD_TIME while any mode is active. */
void usb_hid_set_time_cb(void (*cb)(uint16_t year, uint8_t month, uint8_t day,
                                    uint8_t hour, uint8_t min, uint8_t sec));

/* Register callback invoked when PC sends CMD_QUERY.
 * Must return the current UI mode: 0=deck, 1=monitor, 2=media. */
void usb_hid_set_mode_query_cb(uint8_t (*cb)(void));

/* Register callback invoked when PC sends CMD_NOWPLAYING_PROGRESS.
 * Pass NULL to unregister. Called from the TinyUSB task context. */
void usb_hid_set_nowplaying_cb(void (*cb)(uint32_t position_ms,
                                          uint32_t duration_ms,
                                          bool playing));

/* Register callback invoked when PC sends CMD_AUDIO_LEVEL.
 * Pass NULL to unregister. Called from the TinyUSB task context. */
void usb_hid_set_audio_level_cb(void (*cb)(uint8_t level));

/* Register callback invoked when a cover/info image (see
 * HID_MEDIA_CMD_NOWPLAYING_IMG_*) finishes reassembly and decode.
 * kind is HID_MEDIA_IMG_KIND_COVER/INFO, w/h are the fixed dimensions for
 * that kind, and rgb565_data is a heap_caps_malloc(MALLOC_CAP_SPIRAM)
 * buffer. Ownership transfers to the callback -- it must eventually
 * heap_caps_free() it once done (see ui_media.c). Buffer format/size
 * differs by kind (COVER is opaque JPEG -> plain RGB565, w*h*2 bytes;
 * INFO is PNG with alpha -> RGB565+alpha, w*h*3 bytes -- see usb_hid.c's
 * decode_jpeg_to_rgb565()/decode_png_to_rgb565()).
 * rgb565_data is NULL (w/h both 0) as a "clear" sentinel when PC sends
 * CMD_NOWPLAYING_IMG_START with total_size=0 -- e.g. Now Playing lost
 * focus/session and has nothing to show for that kind anymore.
 * Pass NULL to unregister. Called from the TinyUSB task context -- no
 * LVGL calls here, same rule as the other callbacks. */
void usb_hid_set_nowplaying_img_cb(void (*cb)(uint8_t kind, uint8_t *rgb565_data,
                                              uint16_t w, uint16_t h));

const tusb_desc_device_t *usb_hid_get_device_desc(void);
/* The string descriptors (language, manufacturer, product, serial) --
 * shared with the MSC descriptor set so Storage Mode reports the same
 * per-device serial. Valid after usb_hid_driver_install(). */
const char **usb_hid_get_string_desc(int *count);
const uint8_t            *usb_hid_get_config_desc(void);