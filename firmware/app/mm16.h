/*
 * mm16.h - MCM-16 MIDI Controller Mixer core logic.
 *
 * Author: John. MIT licensed; fm1-base itself is MPL-2.0.
 *
 * The separable heart of the firmware: 16 tracks, each with
 * volume / pan / Effect 1 send / Effect 2 send, mute and solo,
 * a master volume, 8 scenes, transport (Start / Play-Continue /
 * Stop with MMC), and 24 PPQN clock math. No platform calls, no
 * malloc, no float, no 64-bit division, so the same file builds
 * for the FM-1 (freestanding) and for the host test program
 * (firmware/tests/test_mm16.c, ASan + UBSan).
 *
 * MIDI packets are USB-MIDI event packets as fm1-base's
 * plat_midi_send takes them: byte 0 = cable/CIN, then status,
 * data 1, data 2.
 */
#pragma once
#include <stdint.h>

#define MM16_TRACKS 16
#define MM16_SCENES 8
#define MM16_MASTER_SEL 16      /* "selected" value for MASTER */
#define MM16_PAN_CENTER 64

enum { MM16_P_VOL, MM16_P_PAN, MM16_P_FX1, MM16_P_FX2,
       MM16_PARAMS };

/* MMC (MIDI Machine Control) command codes we send. */
enum { MM16_MMC_STOP = 0x01, MM16_MMC_PLAY = 0x02 };

/* Transport actions. */
enum { MM16_TR_STOP, MM16_TR_PLAY, MM16_TR_START };

typedef struct {
    uint8_t val[MM16_PARAMS];   /* VOL, PAN, FX1, FX2: 0..127 */
    uint8_t channel;            /* 0..15 */
    uint8_t muted;
    uint8_t solo;
} mm16_track_t;

typedef struct {
    mm16_track_t tr[MM16_TRACKS];
    uint8_t master;             /* master volume 0..127 */
    uint8_t master_chan;        /* 0..15 */
    uint8_t master_muted;
    uint8_t cc[MM16_PARAMS];    /* CC number per parameter */
    uint8_t mmc_id;             /* 0..127, 127 = all devices */
    uint8_t clock_on;           /* send 24 PPQN while playing */
    uint8_t follow_on;          /* incoming CCs move the strips */
    uint8_t thru_on;            /* notes etc. pass through */
    uint16_t bpm_x10;           /* 400..2400 (40.0..240.0) */
    uint8_t scene;              /* current scene 0..7 */
    uint8_t selected;           /* 0..15 track, 16 = MASTER */
    /* Radio / USB choices, kept with the rest so one saved
     * record holds everything (the app acts on these). */
    uint8_t ble_on;
    uint8_t ble_auto;           /* reconnect to ble_name itself */
    uint8_t usb_host_on;
    char ble_name[21];          /* the other unit, as it named
                                   itself ("" = none remembered) */
} mm16_state_t;

/* One scene: every track's four values + mute/solo, and the
 * master volume. Channels and CC numbers are setup, not scene. */
typedef struct {
    uint8_t val[MM16_TRACKS][MM16_PARAMS];
    uint8_t flags[MM16_TRACKS]; /* bit 0 muted, bit 1 solo */
    uint8_t master;
    uint8_t master_muted;
} mm16_scene_t;

/* The saved record: live state + all 8 scenes, one blob for
 * the settings store object (A/B sectors, CRC, torn-write
 * fallback are the platform's; the blob carries its own CRC
 * too, checked on load). Layout is explicit bytes, little
 * endian, so it never depends on struct packing:
 *   0  "MM16" magic          30 scene        37 cc[4]
 *   4  version = 1           31 clock_on     41 bpm_x10 (LE16)
 *   5  ble_on                32 follow_on    43 master_muted
 *   6  ble_auto              33 thru_on      44 tracks: 16 x 7
 *   7  usb_host_on           34 mmc_id          (val[4], channel,
 *   8  ble_name[21]          35 master_chan     muted, solo)
 *  29  selected              36 master      156 scenes: 8 x 82
 *                                              (val 64, flags 16,
 *                                               master, m_muted)
 *  812 crc32 (LE) of bytes 0..811. Total 816 bytes. */
#define MM16_BLOB_SIZE 816u
#define MM16_BLOB_BLE_ON_OFF 5u /* for the at-boot radio check */

void mm16_defaults(mm16_state_t *st, mm16_scene_t scenes[MM16_SCENES]);
uint32_t mm16_crc32(const uint8_t *data, uint32_t n);
/* Serialize into out[MM16_BLOB_SIZE]; returns MM16_BLOB_SIZE. */
uint32_t mm16_serialize(const mm16_state_t *st,
                        const mm16_scene_t scenes[MM16_SCENES],
                        uint8_t *out);
/* Parse a blob. 0 = good (state + scenes replaced, every field
 * range-checked/clamped); -1 = bad magic/version/CRC/size and
 * nothing is touched. */
int mm16_deserialize(mm16_state_t *st,
                     mm16_scene_t scenes[MM16_SCENES],
                     const uint8_t *data, uint32_t n);

/* Is track t heard right now (not muted, and solo logic)? */
int mm16_audible(const mm16_state_t *st, int t);
/* The volume CC value track t should be at on the wire:
 * its stored volume, or 0 while muted / soloed out. */
uint8_t mm16_effective_vol(const mm16_state_t *st, int t);
uint8_t mm16_effective_master(const mm16_state_t *st);

/* One CC as a USB-MIDI packet. */
uint32_t mm16_cc_packet(uint8_t channel, uint8_t cc, uint8_t val);
/* The packet for one parameter of one track (volume uses the
 * effective value, so mute/solo are honoured). */
uint32_t mm16_param_packet(const mm16_state_t *st, int t, int param);
uint32_t mm16_master_packet(const mm16_state_t *st);

/* MMC Play/Stop SysEx (F0 7F id 06 cmd F7) as two USB-MIDI
 * packets. Returns 2. */
int mm16_mmc_packets(uint8_t mmc_id, uint8_t cmd, uint32_t out[2]);
/* A whole transport action as packets, in wire order:
 *   START: MIDI Start (FA), then MMC Play
 *   PLAY:  MIDI Continue (FB), then MMC Play
 *   STOP:  MIDI Stop (FC), then MMC Stop
 * Returns the packet count (3). Real-time packets are marked
 * by CIN 0x0F; the app sends those by the fast path. */
int mm16_transport_packets(int action, uint8_t mmc_id,
                           uint32_t out[3]);

/* Microseconds between 24 PPQN clock ticks at bpm_x10.
 * 40 BPM -> 62500, 120 -> 20833, 240 -> 10416. */
uint32_t mm16_clock_us(uint16_t bpm_x10);

/* Scenes. Capture copies the live mixer into a scene; apply
 * puts a scene live (values, mute/solo, master). Neither
 * touches channels, CC numbers, tempo or setup. */
void mm16_scene_capture(const mm16_state_t *st, mm16_scene_t *sc);
void mm16_scene_apply(mm16_state_t *st, const mm16_scene_t *sc);

/* Pan value as shown: "C" at center, "L<n>"/"R<n>" either side
 * (n = distance from center, 1..64). Writes into out[5]. */
void mm16_fmt_pan(char out[5], uint8_t pan);
