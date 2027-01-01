/* MCM-16 MIDI Controller Mixer app contract with fm1-base.
 * Author: John. MIT licensed; fm1-base itself is MPL-2.0.
 *
 * A strictly-MIDI mixer controller for the M-VAVE FM-1: 16
 * tracks of volume / pan / Effect 1 send / Effect 2 send, mute
 * and solo, 8 scenes, master volume, and transport with clock
 * and MMC. No audio DSP at all (the render is silence), so it
 * stays light and stable like John's JCB RT8. The mixer logic
 * is mm16.c; this file is the platform contract. API use
 * follows fm1-base's template/app.h and include/plat.h, and
 * the proven JCB RT8 app. */
#pragma once
#include <stdint.h>
#include "plat.h"

#define APP_NAME "MCM-16"
#define APP_VERSION "0.1.0"  /* shown in the home footer; bump on
                                every kit John installs */
#define APP_SPLASH_RGB RGB(255, 170, 40)  /* mixer amber */
#define APP_BLOCK 256u          /* silence render; block size is
                                   not timing-critical here */
#define APP_TOUCH               /* velocity from the panel keys */
#define APP_TICK_FAST           /* 10 kHz: MIDI in polling +
                                   24 PPQN clock out */

/* Store objects: our whole mixer (settings + live strips + 8
 * scenes, one 816-byte record), the panel calibration and
 * Bluetooth's address/pairing (the platform's). Offsets as in
 * fm1-base's template and the JCB RT8. No companion files:
 * settings and scenes live on the unit only. */
enum { OBJ_SETTINGS, OBJ_PANEL, OBJ_BLE, OBJ_NOBJ };
#define APP_STORE_MAP {0xFC000u, 0xDC000u, 0xDE000u}
#define APP_BLE_AT_BOOT (mm16_ble_at_boot())
int mm16_ble_at_boot(void);

void app_init(void);
void app_render(int32_t *lr, uint32_t n, uint32_t master_q12);
void app_panic(void);
void app_ui_init(void);
void app_frame(void);
void app_input_only(void);
void app_say(const char *a, const char *b);
void app_tick_fast(void);

#define APP_USB_HOST_NAME     /* show the other unit's name */

/* The host simulator's checks (firmware/app/tests/sim.txt). */
#define APP_HOST_EXPECT
int app_expect(const char *what, int *got);
