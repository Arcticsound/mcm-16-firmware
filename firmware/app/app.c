/*
 * app.c - MCM-16 MIDI Controller Mixer firmware app on
 * fm1-base. Author: John. MIT licensed.
 *
 * A strictly-MIDI mixer controller: 16 tracks of volume, pan,
 * Effect 1 send and Effect 2 send, mute/solo, 8 scenes, master
 * volume, transport (FX = STOP, PLAY = play/continue, REC =
 * START) with MMC and 24 PPQN clock. It makes no sound of its
 * own - the render is silence - so it stays light and stable
 * like John's JCB RT8, whose panel/screen/BLE/USB-host patterns
 * this file follows. The mixer logic is mm16.c (host-tested in
 * firmware/tests/test_mm16.c); controls are documented in
 * ../README.md and the install kit's README-WINDOWS.txt.
 *
 * Timing: app_tick_fast (10 kHz) polls MIDI in and sends the
 * clock by plat_midi_rt. Snapshot sends (scene recall, SEND
 * ALL) are staggered a few packets per frame so a 65-CC burst
 * can never overrun an output queue. The whole mixer (live
 * strips, settings, 8 scenes) is one 816-byte record in the
 * settings store object; autosave is debounced and deferred
 * while the clock is running, so a flash erase (~17 ms) can
 * never stall the clock.
 */
#include "app.h"
#include "mm16.h"

/* No string.h on the freestanding target: memset/memcpy are
 * already declared by the unity context before app.c. */
static int mm_strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}
static void mm_fmt_int(char *out, int32_t v)
{
    char tmp[12];
    int n = 0, o = 0;
    uint32_t a = v < 0 ? (uint32_t)-v : (uint32_t)v;
    if (a == 0) tmp[n++] = '0';
    while (a) { tmp[n++] = (char)('0' + a % 10); a /= 10; }
    if (v < 0) out[o++] = '-';
    while (n) out[o++] = tmp[--n];
    out[o] = 0;
}
static void mm_fmt_cat(char *out, const char *s)
{
    int i = 0;
    while (out[i]) i++;
    while (*s) out[i++] = *s++;
    out[i] = 0;
}
static void mm_fmt_cat_int(char *out, int32_t v)
{
    char tmp[12];
    mm_fmt_int(tmp, v);
    mm_fmt_cat(out, tmp);
}
/* "120.0" from bpm_x10 */
static void mm_fmt_bpm(char *out, int32_t bpm_x10)
{
    mm_fmt_int(out, bpm_x10 / 10);
    mm_fmt_cat(out, ".");
    mm_fmt_cat_int(out, bpm_x10 % 10);
}
static int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

/* ------------------------------------------------------------------ */
/* State, persistence                                                  */
/* ------------------------------------------------------------------ */

static mm16_state_t st;
static mm16_scene_t scenes[MM16_SCENES];
static uint8_t blob[MM16_BLOB_SIZE];
static int dirty;                 /* unsaved changes */
static uint32_t last_change_ms;   /* for the autosave debounce */
static uint32_t save_count;
static int16_t sent_vol[MM16_TRACKS];  /* effective vol last sent,
                                          -1 = unknown */
static int16_t sent_master;

enum { PAGE_HOME, PAGE_MIXER, PAGE_SETUP };
static int page = PAGE_HOME;
static int redraw = 1;
static char msg[2][28];
static uint32_t msg_until;

static volatile int playing;
static uint32_t clock_acc_us;     /* sub-tick accumulator */
static volatile uint32_t clocks_sent;
static volatile uint32_t thru_count, follow_count;
static int octave;                /* panel keys, -2..+2 */

static void mark_dirty(void)
{
    dirty = 1;
    last_change_ms = plat_ms();
}

/* Save the whole mixer now. 0 = saved. */
static int save_now(void)
{
    mm16_serialize(&st, scenes, blob);
    if (plat_store_save(OBJ_SETTINGS, blob, MM16_BLOB_SIZE) != 0)
        return -1;
    dirty = 0;
    save_count++;
    return 0;
}
/* A flash erase can stall things for ~17 ms: never while the
 * clock is running. Changes made then save at the stop. */
static int save_allowed(void)
{
    return !(playing && st.clock_on);
}

static void state_load(void)
{
    int n, t;
    mm16_defaults(&st, scenes);
    n = plat_store_load(OBJ_SETTINGS, blob, sizeof(blob));
    if (n == (int)MM16_BLOB_SIZE)
        (void)mm16_deserialize(&st, scenes, blob, (uint32_t)n);
    /* A bad/absent record (first boot, or another firmware's
     * settings) leaves the defaults: volumes 100, pan center,
     * FX 0, track n on channel n. */
    for (t = 0; t < MM16_TRACKS; t++) sent_vol[t] = -1;
    sent_master = -1;
    dirty = 0;
}

/* Bluetooth at power-on, as John left it (APP_BLE_AT_BOOT in
 * app.h; called before app_init, so read the saved record's
 * head directly: magic "MM16" at 0, ble_on at byte 5). */
int mm16_ble_at_boot(void)
{
    uint8_t head[MM16_BLOB_BLE_ON_OFF + 1];
    if (plat_store_head(OBJ_SETTINGS, head, sizeof(head))
            != (int)sizeof(head))
        return 0;
    if (head[0] != 'M' || head[1] != 'M' || head[2] != '1'
        || head[3] != '6')
        return 0;
    return head[MM16_BLOB_BLE_ON_OFF] == 1;
}

/* ------------------------------------------------------------------ */
/* MIDI out                                                            */
/* ------------------------------------------------------------------ */

static void send_pkt(uint32_t pkt)
{
    plat_midi_send(pkt, TO_USB | (st.ble_on ? TO_BLE : 0));
}

/* Clock/transport real-time byte out. To a computer,
 * plat_midi_rt puts it on the wire at once. In USB host mode
 * (other gear on the cable) the platform drops plat_midi_rt,
 * so it goes through the normal queue instead (as the RT8). */
static void send_rt(uint8_t status)
{
    uint32_t pkt = 0x0Fu | (uint32_t)status << 8;
    if (st.usb_host_on)
        plat_midi_send(pkt, TO_USB);
    else
        plat_midi_rt(pkt);
    if (st.ble_on)
        plat_midi_send(pkt, TO_BLE);
}

/* Snapshot sends are staggered: scene recall / SEND ALL is
 * 65 CCs, queued here and drained a few per frame so no
 * output queue (USB, BLE, hosted gear) can be overrun. Knob
 * turns and mute/solo send at once, never through this queue. */
#define SENDQ_SIZE 96
static uint32_t sendq[SENDQ_SIZE];
static int sendq_head, sendq_tail;   /* ring, head = next out */
static void queue_pkt(uint32_t pkt)
{
    int next = (sendq_tail + 1) % SENDQ_SIZE;
    if (next == sendq_head) return;  /* full: drop, never block */
    sendq[sendq_tail] = pkt;
    sendq_tail = next;
}
static int queue_pending(void)
{
    int n = sendq_tail - sendq_head;
    return n < 0 ? n + SENDQ_SIZE : n;
}
static void queue_drain(void)
{
    int i;
    for (i = 0; i < 12 && sendq_head != sendq_tail; i++) {
        send_pkt(sendq[sendq_head]);
        sendq_head = (sendq_head + 1) % SENDQ_SIZE;
    }
}

/* Send track t's volume if its effective value changed
 * (mute/solo/restore), or always when forced. */
static void send_vol(int t, int force)
{
    int v = mm16_effective_vol(&st, t);
    if (!force && sent_vol[t] == v) return;
    send_pkt(mm16_param_packet(&st, t, MM16_P_VOL));
    sent_vol[t] = (int16_t)v;
}
static void send_master(int force)
{
    int v = mm16_effective_master(&st);
    if (!force && sent_master == v) return;
    send_pkt(mm16_master_packet(&st));
    sent_master = (int16_t)v;
}
/* Every track's one parameter, staggered (CC reassign sync). */
static void queue_param_all(int param)
{
    int t;
    for (t = 0; t < MM16_TRACKS; t++) {
        queue_pkt(mm16_param_packet(&st, t, param));
        if (param == MM16_P_VOL)
            sent_vol[t] = (int16_t)mm16_effective_vol(&st, t);
    }
    if (param == MM16_P_VOL) {
        queue_pkt(mm16_master_packet(&st));
        sent_master = (int16_t)mm16_effective_master(&st);
    }
}
/* The whole mixer as it stands: 16 tracks x 4 + master. */
static void send_all(void)
{
    int t, p;
    for (t = 0; t < MM16_TRACKS; t++) {
        for (p = 0; p < MM16_PARAMS; p++)
            queue_pkt(mm16_param_packet(&st, t, p));
        sent_vol[t] = (int16_t)mm16_effective_vol(&st, t);
    }
    queue_pkt(mm16_master_packet(&st));
    sent_master = (int16_t)mm16_effective_master(&st);
}

/* ------------------------------------------------------------------ */
/* Transport + clock                                                   */
/* ------------------------------------------------------------------ */

/* FX = STOP, PLAY = play/continue, REC = START. Each sends
 * the MIDI real-time byte and the matching MMC command. */
static void transport_action(int action)
{
    uint32_t pkts[3];
    uint32_t f = plat_lock();
    if (action == MM16_TR_STOP)
        playing = 0;              /* clock halts before Stop */
    mm16_transport_packets(action, st.mmc_id, pkts);
    send_rt((uint8_t)(pkts[0] >> 8));
    send_pkt(pkts[1]);            /* MMC SysEx, two packets */
    send_pkt(pkts[2]);
    if (action != MM16_TR_STOP) {
        playing = 1;
        /* First clock tick lands right after Start/Continue. */
        clock_acc_us = mm16_clock_us(st.bpm_x10);
    }
    plat_unlock(f);
    if (action == MM16_TR_START)
        app_say("START", "FROM THE TOP");
    else if (action == MM16_TR_PLAY)
        app_say("PLAY", "CONTINUE");
    else
        app_say("STOP", "");
    redraw = 1;
}

/* ------------------------------------------------------------------ */
/* MIDI in                                                             */
/* ------------------------------------------------------------------ */

/* Incoming CCs that match a track's channel + a parameter's CC
 * number move that strip (FOLLOW IN, default on) and are not
 * echoed. Everything else passes through (MIDI THRU, default
 * on) to the other ports, never back where it came from:
 * USB in is not echoed to USB, TRS in (the round jack is
 * input only) goes out USB/BLE. Incoming clock/transport is
 * ignored - the MCM-16 is the boss - and never echoed. */
static void midi_in_poll(void)
{
    uint32_t pkt;
    int port;
    while (plat_midi_in(&pkt, &port)) {
        uint8_t status = (uint8_t)(pkt >> 8);
        uint8_t d1 = (uint8_t)(pkt >> 16) & 0x7F;
        uint8_t d2 = (uint8_t)(pkt >> 24) & 0x7F;
        uint8_t channel = status & 0x0F;
        if (status >= 0xF0)
            continue;             /* clock/transport/SysEx: no */
        if (st.follow_on && (status & 0xF0) == 0xB0) {
            int t, p, matched = 0;
            for (t = 0; t < MM16_TRACKS; t++) {
                if (st.tr[t].channel != channel) continue;
                for (p = 0; p < MM16_PARAMS; p++) {
                    if (st.cc[p] != d1) continue;
                    st.tr[t].val[p] = d2;
                    if (p == MM16_P_VOL && mm16_audible(&st, t))
                        sent_vol[t] = d2;  /* gear is already
                                              there; no echo */
                    matched = 1;
                }
            }
            if (matched) {
                follow_count++;
                mark_dirty();
                redraw = 1;
                continue;         /* consumed, never echoed */
            }
        }
        if (st.thru_on) {
            uint32_t to = (TO_USB | (st.ble_on ? TO_BLE : 0))
                & ~plat_midi_in_from();
            if (to) {
                plat_midi_send(pkt, to);
                thru_count++;
            }
        }
    }
}

/* 10 kHz: MIDI in, then the 24 PPQN clock while playing. */
void app_tick_fast(void)
{
    uint32_t interval;
    midi_in_poll();
    if (!playing || !st.clock_on) return;
    interval = mm16_clock_us(st.bpm_x10);
    clock_acc_us += 100;
    while (clock_acc_us >= interval) {
        clock_acc_us -= interval;
        send_rt(0xF8);
        clocks_sent++;
        if (!playing) break;
    }
}

/* ------------------------------------------------------------------ */
/* Audio: silence. This firmware makes no sound of its own.            */
/* ------------------------------------------------------------------ */

void app_render(int32_t *lr, uint32_t n, uint32_t master_q12)
{
    uint32_t i;
    (void)master_q12;
    for (i = 0; i < 2 * n; i++) lr[i] = 0;
}

void app_panic(void)
{
    playing = 0;
}

void app_say(const char *a, const char *b)
{
    uint32_t i;
    for (i = 0; i < sizeof(msg[0]) - 1 && a && a[i]; i++)
        msg[0][i] = a[i];
    msg[0][i] = 0;
    for (i = 0; i < sizeof(msg[1]) - 1 && b && b[i]; i++)
        msg[1][i] = b[i];
    msg[1][i] = 0;
    msg_until = plat_ms() + 1400u;
    redraw = 1;
    if (ann_on()) {
        char t[64];
        t[0] = 0;
        mm_fmt_cat(t, msg[0]);
        if (msg[1][0]) {
            mm_fmt_cat(t, " ");
            mm_fmt_cat(t, msg[1]);
        }
        ann_say(t, 0, ANN_NOW);
    }
}

/* ------------------------------------------------------------------ */
/* Panel                                                               */
/* ------------------------------------------------------------------ */

static uint32_t prev_keys, prev_buttons;
static uint8_t panel_note[NKEYS], panel_chan[NKEYS];
static uint8_t panel_vel[NKEYS];
static int setup_row;
static uint32_t tap_times[4];
static int tap_count;

static const char *const PARAM_NAME[MM16_PARAMS] = {
    "VOLUME", "PAN", "FX 1 SEND", "FX 2 SEND"
};

enum {
    ROW_CC_VOL, ROW_CC_PAN, ROW_CC_FX1, ROW_CC_FX2,
    ROW_TRACK_CHAN, ROW_MASTER_CHAN, ROW_MMC_ID, ROW_CLOCK,
    ROW_TEMPO, ROW_FOLLOW, ROW_THRU, ROW_BLE, ROW_BLEOTHER,
    ROW_USBHOST, ROW_SCENE_PICK, ROW_SAVE_SCENE, ROW_SEND_ALL,
    ROW_RESET, ROW_COUNT
};
static const char *const ROW_NAME[ROW_COUNT] = {
    "VOLUME CC", "PAN CC", "FX1 CC", "FX2 CC",
    "TRACK CHAN", "MASTER CHAN", "MMC ID", "CLOCK OUT",
    "TEMPO", "FOLLOW IN", "MIDI THRU", "BLUETOOTH", "BLE OTHER",
    "USB HOST", "SCENE PICK", "SAVE SCENE", "SEND ALL",
    "RESET MIXER"
};

static void row_value(int row, char *out)
{
    out[0] = 0;
    switch (row) {
    case ROW_CC_VOL: case ROW_CC_PAN:
    case ROW_CC_FX1: case ROW_CC_FX2:
        mm_fmt_cat(out, "CC ");
        mm_fmt_cat_int(out, st.cc[row - ROW_CC_VOL]);
        break;
    case ROW_TRACK_CHAN:
        if (st.selected == MM16_MASTER_SEL)
            mm_fmt_cat(out, "PICK A TRACK");
        else {
            mm_fmt_cat(out, "T");
            mm_fmt_cat_int(out, st.selected + 1);
            mm_fmt_cat(out, " CH");
            mm_fmt_cat_int(out, st.tr[st.selected].channel + 1);
        }
        break;
    case ROW_MASTER_CHAN:
        mm_fmt_cat(out, "CH");
        mm_fmt_cat_int(out, st.master_chan + 1);
        break;
    case ROW_MMC_ID:
        mm_fmt_cat_int(out, st.mmc_id);
        if (st.mmc_id == 127) mm_fmt_cat(out, " ALL");
        break;
    case ROW_CLOCK:
        mm_fmt_cat(out, st.clock_on ? "ON" : "OFF");
        break;
    case ROW_TEMPO: {
        char b[16];
        mm_fmt_bpm(b, st.bpm_x10);
        mm_fmt_cat(out, b);
        break;
    }
    case ROW_FOLLOW:
        mm_fmt_cat(out, st.follow_on ? "ON" : "OFF");
        break;
    case ROW_THRU:
        mm_fmt_cat(out, st.thru_on ? "ON" : "OFF");
        break;
    case ROW_BLE:
        if (!st.ble_on) mm_fmt_cat(out, "OFF");
        else if (plat_ble_connected()) mm_fmt_cat(out, "LINKED");
        else if (plat_ble_state() == BLE_READY)
            mm_fmt_cat(out, "ON - FM-1 ...");
        else mm_fmt_cat(out, "STARTING");
        break;
    case ROW_BLEOTHER:
        if (!st.ble_on) mm_fmt_cat(out, "BT OFF");
        else if (plat_ble_device() == BLE_DEV_READY)
            mm_fmt_cat(out, st.ble_name[0] ? st.ble_name
                                           : "CONNECTED");
        else if (plat_ble_device() == BLE_DEV_SCANNING)
            mm_fmt_cat(out, "LOOKING...");
        else if (plat_ble_device() >= BLE_DEV_CONNECTING)
            mm_fmt_cat(out, "CONNECTING");
        else mm_fmt_cat(out, "TURN > = FIND");
        break;
    case ROW_USBHOST:
        if (!st.usb_host_on) mm_fmt_cat(out, "OFF");
        else if (plat_usb_host_state() == USBH_CONNECTED) {
            const char *nm = plat_usb_host_name();
            mm_fmt_cat(out, nm[0] ? nm : "CONNECTED");
        } else mm_fmt_cat(out, "LOOKING...");
        break;
    case ROW_SCENE_PICK:
        mm_fmt_cat_int(out, st.scene + 1);
        mm_fmt_cat(out, " OF 8");
        break;
    case ROW_SAVE_SCENE:
        mm_fmt_cat(out, "TURN > = SAVE");
        break;
    case ROW_SEND_ALL:
        mm_fmt_cat(out, "TURN > = SEND");
        break;
    case ROW_RESET:
        mm_fmt_cat(out, "TURN > = RESET");
        break;
    default:
        break;
    }
}

static void say_row(int row)
{
    char v[28];
    row_value(row, v);
    app_say(ROW_NAME[row], v);
}

/* Recall scene n (PRESET on the mixer page): values go live
 * and every value is sent, staggered. */
static void recall_scene(int n)
{
    char v[28] = "SCENE ";
    st.scene = (uint8_t)n;
    mm16_scene_apply(&st, &scenes[n]);
    send_all();
    mark_dirty();
    mm_fmt_cat_int(v, n + 1);
    app_say(v, "SAVE BTN STORES IT");
    redraw = 1;
}

/* Store the live mixer into the current scene (SAVE button,
 * or setup SAVE SCENE). Saved to flash at once unless the
 * clock is running; then it saves when you stop. */
static void store_scene(void)
{
    char v[28] = "SCENE ";
    mm16_scene_capture(&st, &scenes[st.scene]);
    mark_dirty();
    mm_fmt_cat_int(v, st.scene + 1);
    if (save_allowed() && save_now() == 0)
        app_say(v, "SAVED");
    else if (!save_allowed())
        app_say(v, "SAVES WHEN STOPPED");
    else
        app_say(v, "SAVE FAILED");
    redraw = 1;
}

static int ble_want;           /* looking for the other unit */
static uint32_t ble_scan_since, ble_retry_at;
static int ble_was_conn, ble_was_ready;

/* Note-offs for any panel keys still held (link changes). */
static void panel_notes_off(void)
{
    int k;
    for (k = 0; k < NKEYS; k++) {
        if (panel_vel[k]) {
            uint32_t pkt = 0x08u
                | (uint32_t)(0x80 | (panel_chan[k] & 0x0F)) << 8
                | (uint32_t)panel_note[k] << 16;
            send_pkt(pkt);
            panel_vel[k] = 0;
        }
    }
}

static void row_adjust(int row, int32_t dir, int fine)
{
    int32_t step = dir > 0 ? 1 : -1;
    if (dir == 0) return;
    switch (row) {
    case ROW_CC_VOL: case ROW_CC_PAN:
    case ROW_CC_FX1: case ROW_CC_FX2: {
        int p = row - ROW_CC_VOL;
        int v = clamp_i32(st.cc[p] + dir, 0, 127);
        if (v == st.cc[p]) break;
        st.cc[p] = (uint8_t)v;
        mark_dirty();
        queue_param_all(p);       /* gear hears the new CC */
        break;
    }
    case ROW_TRACK_CHAN: {
        mm16_track_t *tr;
        int v, p;
        if (st.selected == MM16_MASTER_SEL) {
            app_say("PICK A TRACK", "SELECT KNOB");
            return;
        }
        tr = &st.tr[st.selected];
        v = clamp_i32(tr->channel + step, 0, 15);
        if (v == tr->channel) break;
        tr->channel = (uint8_t)v;
        mark_dirty();
        for (p = 0; p < MM16_PARAMS; p++)
            queue_pkt(mm16_param_packet(&st, st.selected, p));
        sent_vol[st.selected] =
            (int16_t)mm16_effective_vol(&st, st.selected);
        break;
    }
    case ROW_MASTER_CHAN: {
        int v = clamp_i32(st.master_chan + step, 0, 15);
        if (v == st.master_chan) break;
        st.master_chan = (uint8_t)v;
        mark_dirty();
        queue_pkt(mm16_master_packet(&st));
        sent_master = (int16_t)mm16_effective_master(&st);
        break;
    }
    case ROW_MMC_ID:
        st.mmc_id = (uint8_t)clamp_i32(st.mmc_id + dir, 0, 127);
        mark_dirty();
        break;
    case ROW_CLOCK:
        st.clock_on = step > 0 ? 1 : 0;
        mark_dirty();
        break;
    case ROW_TEMPO:
        st.bpm_x10 = (uint16_t)clamp_i32(
            st.bpm_x10 + dir * (fine ? 1 : 10), 400, 2400);
        mark_dirty();
        break;
    case ROW_FOLLOW:
        st.follow_on = step > 0 ? 1 : 0;
        mark_dirty();
        break;
    case ROW_THRU:
        st.thru_on = step > 0 ? 1 : 0;
        mark_dirty();
        break;
    case ROW_BLE: {
        int on = step > 0;
        if (on == st.ble_on) break;
        if (!on) panel_notes_off();
        st.ble_on = (uint8_t)on;
        if (!on) ble_want = 0;
        mark_dirty();
        if (save_allowed()) save_now();
        plat_ble_enable(on);
        app_say(on ? "BLUETOOTH ON" : "BLUETOOTH OFF",
                on ? "SHOWS AS FM-1 ...." : "");
        redraw = 1;
        return;
    }
    case ROW_BLEOTHER:
        if (!st.ble_on) {
            app_say("TURN BLUETOOTH ON", "LINE ABOVE");
            return;
        }
        if (step > 0) {
            if (plat_ble_device() == BLE_DEV_READY) {
                app_say("ALREADY LINKED", st.ble_name);
                return;
            }
            ble_want = 1;
            st.ble_auto = 1;
            mark_dirty();
            if (save_allowed()) save_now();
            app_say("LOOKING FOR", "OTHER FM-1...");
        } else {
            ble_want = 0;
            st.ble_auto = 0;
            mark_dirty();
            if (save_allowed()) save_now();
            plat_ble_scan(0);
            plat_ble_disconnect();
            app_say("BLE OTHER OFF", "");
        }
        redraw = 1;
        return;
    case ROW_USBHOST: {
        int on = step > 0;
        if (on == st.usb_host_on) break;
        panel_notes_off();
        st.usb_host_on = (uint8_t)on;
        mark_dirty();
        if (save_allowed()) save_now();
        plat_usb_host(on);
        app_say(on ? "USB HOST ON" : "USB HOST OFF",
                on ? "CONNECT OTHER GEAR" : "COMPUTER AGAIN");
        redraw = 1;
        return;
    }
    case ROW_SCENE_PICK:
        /* Pick the scene SAVE will store into, without
         * recalling it (PRESET on the mixer recalls). */
        st.scene = (uint8_t)clamp_i32(st.scene + step, 0,
                                      MM16_SCENES - 1);
        mark_dirty();
        break;
    case ROW_SAVE_SCENE:
        if (step > 0) { store_scene(); return; }
        break;
    case ROW_SEND_ALL:
        if (step > 0) {
            send_all();
            app_say("SENT ALL", "16 TRACKS + MASTER");
            redraw = 1;
            return;
        }
        break;
    case ROW_RESET:
        if (step > 0) {
            /* Live strips back to defaults; scenes, channels
             * and setup are kept. Sent at once (staggered). */
            int t;
            for (t = 0; t < MM16_TRACKS; t++) {
                st.tr[t].val[MM16_P_VOL] = 100;
                st.tr[t].val[MM16_P_PAN] = MM16_PAN_CENTER;
                st.tr[t].val[MM16_P_FX1] = 0;
                st.tr[t].val[MM16_P_FX2] = 0;
                st.tr[t].muted = 0;
                st.tr[t].solo = 0;
            }
            st.master = 100;
            st.master_muted = 0;
            send_all();
            mark_dirty();
            app_say("MIXER RESET", "SCENES KEPT");
            redraw = 1;
            return;
        }
        break;
    default:
        break;
    }
    say_row(row);
    redraw = 1;
}

static void tap_tempo(void)
{
    uint32_t now = plat_ms();
    int i;
    if (tap_count && now - tap_times[tap_count - 1] > 2000)
        tap_count = 0;
    if (tap_count == 4) {
        for (i = 0; i < 3; i++) tap_times[i] = tap_times[i + 1];
        tap_count = 3;
    }
    tap_times[tap_count++] = now;
    if (tap_count >= 2) {
        uint32_t span = tap_times[tap_count - 1] - tap_times[0];
        if (span) {
            uint32_t bpm_x10 = 600000u * (uint32_t)(tap_count - 1)
                / span;
            if (bpm_x10 >= 400 && bpm_x10 <= 2400) {
                char v[28];
                st.bpm_x10 = (uint16_t)bpm_x10;
                mark_dirty();
                mm_fmt_bpm(v, (int32_t)bpm_x10);
                app_say("TEMPO", v);
            }
        }
    }
    redraw = 1;
}

/* One K knob on the mixer page: K1 VOLUME, K2 PAN, K3 FX 1,
 * K4 FX 2, two steps per detent, sent at once. Pan lands on
 * center (64) when it crosses it, so C is easy to find. A
 * muted track's volume knob moves the stored value silently;
 * unmuting sends it. On MASTER, K1 is the master volume. */
static void knob_param(int param, int32_t detents)
{
    char v[28];
    int32_t step = detents * 2;
    if (st.selected == MM16_MASTER_SEL) {
        int nv;
        if (param != MM16_P_VOL) {
            app_say("MASTER", "K1 = VOLUME");
            return;
        }
        nv = clamp_i32(st.master + step, 0, 127);
        if (nv == st.master) return;
        st.master = (uint8_t)nv;
        send_master(0);
        mark_dirty();
        mm_fmt_int(v, nv);
        app_say(st.master_muted ? "MASTER (MUTED)" : "MASTER", v);
        redraw = 1;
        return;
    }
    {
        mm16_track_t *tr = &st.tr[st.selected];
        int old = tr->val[param];
        int nv = clamp_i32(old + step, 0, 127);
        if (param == MM16_P_PAN
            && ((old < MM16_PAN_CENTER && nv > MM16_PAN_CENTER)
                || (old > MM16_PAN_CENTER && nv < MM16_PAN_CENTER)))
            nv = MM16_PAN_CENTER;
        if (nv == old) return;
        tr->val[param] = (uint8_t)nv;
        if (param == MM16_P_VOL)
            send_vol(st.selected, 0);
        else
            send_pkt(mm16_param_packet(&st, st.selected, param));
        mark_dirty();
        if (param == MM16_P_PAN) {
            char pb[5];
            mm16_fmt_pan(pb, (uint8_t)nv);
            v[0] = 0;
            mm_fmt_cat(v, pb);
            mm_fmt_cat(v, " (");
            mm_fmt_cat_int(v, nv);
            mm_fmt_cat(v, ")");
        } else {
            mm_fmt_int(v, nv);
        }
        app_say(PARAM_NAME[param], v);
        redraw = 1;
    }
}

static void select_track(int32_t detents)
{
    int nv = clamp_i32(st.selected + detents, 0, MM16_MASTER_SEL);
    char v[28];
    if (nv == st.selected) return;
    st.selected = (uint8_t)nv;
    mark_dirty();
    if (nv == MM16_MASTER_SEL) {
        app_say("MASTER", "K1 = VOLUME");
    } else {
        v[0] = 0;
        mm_fmt_cat(v, "TRACK ");
        mm_fmt_cat_int(v, nv + 1);
        {
            char w[28] = "CH";
            mm_fmt_cat_int(w, st.tr[nv].channel + 1);
            if (st.tr[nv].muted) mm_fmt_cat(w, " MUTED");
            else if (st.tr[nv].solo) mm_fmt_cat(w, " SOLO");
            app_say(v, w);
        }
    }
    redraw = 1;
}

static void toggle_mute(void)
{
    char v[28];
    if (st.selected == MM16_MASTER_SEL) {
        st.master_muted = !st.master_muted;
        send_master(0);
        mark_dirty();
        app_say("MASTER", st.master_muted ? "MUTED" : "HEARD");
        redraw = 1;
        return;
    }
    st.tr[st.selected].muted = !st.tr[st.selected].muted;
    send_vol(st.selected, 0);    /* 0, or the stored value back */
    mark_dirty();
    v[0] = 0;
    mm_fmt_cat(v, "TRACK ");
    mm_fmt_cat_int(v, st.selected + 1);
    app_say(v, st.tr[st.selected].muted ? "MUTED" : "HEARD");
    redraw = 1;
}

static void toggle_solo(void)
{
    char v[28];
    int t;
    if (st.selected == MM16_MASTER_SEL) {
        app_say("MASTER", "NO SOLO - LFO MUTES");
        return;
    }
    st.tr[st.selected].solo = !st.tr[st.selected].solo;
    for (t = 0; t < MM16_TRACKS; t++)
        send_vol(t, 0);           /* only the changed ones go */
    mark_dirty();
    v[0] = 0;
    mm_fmt_cat(v, "TRACK ");
    mm_fmt_cat_int(v, st.selected + 1);
    app_say(v, st.tr[st.selected].solo ? "SOLO" : "SOLO OFF");
    redraw = 1;
}

static void clear_mute_solo(void)
{
    int t;
    for (t = 0; t < MM16_TRACKS; t++) {
        st.tr[t].muted = 0;
        st.tr[t].solo = 0;
        send_vol(t, 0);
    }
    st.master_muted = 0;
    send_master(0);
    mark_dirty();
    app_say("MUTE/SOLO OFF", "ALL TRACKS HEARD");
    redraw = 1;
}

static void handle_panel(void)
{
    uint32_t keys, buttons, pressed;
    int k;

    /* Panel keys play notes on the selected track's channel
     * (MASTER: the master channel), so the FM-1 is still a
     * keyboard while it mixes. They never leave the home page. */
    touch_poll();
    keys = touch_keys();
    for (k = 0; k < NKEYS; k++) {
        uint32_t bit = 1u << k;
        int note;
        if (!((keys ^ prev_keys) & bit)) continue;
        note = 53 + k + octave * 12;
        if (keys & bit) {
            uint8_t vel = touch_vel((uint32_t)k);
            uint8_t chan = st.selected == MM16_MASTER_SEL
                ? st.master_chan : st.tr[st.selected].channel;
            if (note < 0 || note > 127) continue;
            if (vel == 0) vel = 100;
            panel_note[k] = (uint8_t)note;
            panel_chan[k] = chan;
            panel_vel[k] = vel;
            send_pkt(0x09u | (uint32_t)(0x90 | (chan & 0x0F)) << 8
                     | (uint32_t)note << 16 | (uint32_t)vel << 24);
        } else if (panel_vel[k]) {
            send_pkt(0x08u
                     | (uint32_t)(0x80 | (panel_chan[k] & 0x0F)) << 8
                     | (uint32_t)panel_note[k] << 16);
            panel_vel[k] = 0;
        }
    }
    prev_keys = keys;

    buttons = plat_buttons();
    pressed = buttons & ~prev_buttons;
    prev_buttons = buttons;
    if (pressed & (1u << B_GLO) || pressed & (1u << B_HOME)) {
        page = PAGE_HOME;         /* the picture, any time */
        pressed &= ~((1u << B_GLO) | (1u << B_HOME));
        redraw = 1;
    }
    if (pressed & (1u << B_OCTDN)) {
        if (octave > -2) octave--;
        app_say("OCTAVE", octave < 0 ? "-" : octave > 0 ? "+" : "0");
        pressed &= ~(1u << B_OCTDN);
    }
    if (pressed & (1u << B_OCTUP)) {
        if (octave < 2) octave++;
        app_say("OCTAVE", octave < 0 ? "-" : octave > 0 ? "+" : "0");
        pressed &= ~(1u << B_OCTUP);
    }
    if (pressed && page == PAGE_HOME) {
        /* Selecting something else leaves the picture, and the
         * button still does its job. SEQ/EDIT from the picture
         * just go to their page. */
        if (pressed & (1u << B_EDIT)) {
            page = PAGE_SETUP;
            pressed &= ~(1u << B_EDIT);
        } else {
            page = PAGE_MIXER;
        }
        pressed &= ~(1u << B_SEQ);
        redraw = 1;
    }
    if (pressed & (1u << B_SEQ)) {
        if (page == PAGE_MIXER)
            tap_tempo();          /* SEQ again in time = tap */
        else {
            page = PAGE_MIXER;
            redraw = 1;
        }
    }
    if (pressed & (1u << B_EDIT)) {
        page = page == PAGE_SETUP ? PAGE_MIXER : PAGE_SETUP;
        redraw = 1;
    }
    if (pressed & (1u << B_PLAY)) {
        if (playing)
            app_say("ALREADY PLAYING", "FX = STOP");
        else
            transport_action(MM16_TR_PLAY);
    }
    if (pressed & (1u << B_REC))
        transport_action(MM16_TR_START);
    if (pressed & (1u << B_FX))
        transport_action(MM16_TR_STOP);
    if (pressed & (1u << B_SAVE))
        store_scene();
    if (pressed & (1u << B_ENV)) {
        send_all();
        app_say("SENT ALL", "16 TRACKS + MASTER");
    }
    if (pressed & (1u << B_ARP))
        clear_mute_solo();
    if (pressed & (1u << B_LFO))
        toggle_mute();
    if (pressed & (1u << B_SEL))
        toggle_solo();

    /* Encoders. On the home page knobs do nothing: the picture
     * stays until a button selects something else. */
    {
        int32_t sel = plat_enc(EN_SELECT);
        int32_t algo = plat_enc(EN_ALGO);
        int32_t preset = plat_enc(EN_PRESET);
        int32_t k1 = plat_enc(EN_K1);
        int32_t k2 = plat_enc(EN_K2);
        int32_t k3 = plat_enc(EN_K3);
        int32_t k4 = plat_enc(EN_K4);
        if (page == PAGE_HOME) {
            /* drain only */
        } else if (page == PAGE_SETUP) {
            if (sel) {
                setup_row = clamp_i32(setup_row + sel, 0,
                                      ROW_COUNT - 1);
                say_row(setup_row);
                redraw = 1;
            }
            if (preset) row_adjust(setup_row, preset, 0);
            if (k1) row_adjust(setup_row, k1, 1);
            if (algo) row_adjust(ROW_TEMPO, algo, 0);
            /* On setup, K2-K4 still mix the selected track. */
            if (k2) knob_param(MM16_P_PAN, k2);
            if (k3) knob_param(MM16_P_FX1, k3);
            if (k4) knob_param(MM16_P_FX2, k4);
        } else {                  /* mixer page */
            if (sel) select_track(sel);
            if (preset) {
                int nv = clamp_i32(st.scene + (preset > 0 ? 1 : -1),
                                   0, MM16_SCENES - 1);
                if (nv != st.scene) recall_scene(nv);
            }
            if (algo) row_adjust(ROW_TEMPO, algo, 0);
            if (k1) knob_param(MM16_P_VOL, k1);
            if (k2) knob_param(MM16_P_PAN, k2);
            if (k3) knob_param(MM16_P_FX1, k3);
            if (k4) knob_param(MM16_P_FX2, k4);
        }
    }

    /* Lights: PLAY while playing, FX while stopped, the page
     * button, LFO/SEL for the selected track's mute/solo,
     * SAVE while changes are unsaved. */
    {
        uint32_t lit = 0;
        if (playing) lit |= 1u << B_PLAY;
        else lit |= 1u << B_FX;
        if (page == PAGE_HOME) lit |= 1u << B_GLO;
        if (page == PAGE_MIXER) lit |= 1u << B_SEQ;
        if (page == PAGE_SETUP) lit |= 1u << B_EDIT;
        if (st.selected != MM16_MASTER_SEL) {
            if (st.tr[st.selected].muted) lit |= 1u << B_LFO;
            if (st.tr[st.selected].solo) lit |= 1u << B_SEL;
        } else if (st.master_muted) {
            lit |= 1u << B_LFO;
        }
        if (dirty) lit |= 1u << B_SAVE;
        plat_glow(1);
        plat_leds(lit, keys);
    }
}

/* ------------------------------------------------------------------ */
/* Screens. Canvas pool holds 240x144: draw in two bands.              */
/* ------------------------------------------------------------------ */

static int draw_yoff;
#define d_text(x, y, f, s, c) cv_text((x), (y) - draw_yoff, (f), (s), (c))
#define d_rect(x, y, w, h, c) cv_rect((x), (y) - draw_yoff, (w), (h), (c))

#define COL_AMBER RGB(255, 170, 40)
#define COL_BLUE RGB(40, 120, 255)
#define COL_GREEN RGB(60, 220, 120)
#define COL_YELLOW RGB(255, 200, 30)
#define COL_RED RGB(240, 60, 50)
#define COL_PANEL RGB(24, 34, 64)

/* Home: drawn artwork, a row of 16 mixer faders whose caps sit
 * at the live volumes, title, and John's name. Stays until a
 * button selects something; GLO always returns. */
static void draw_home(void)
{
    int i;
    char t[40];
    d_rect(0, 0, 240, 6, COL_AMBER);
    d_rect(0, 6, 240, 3, COL_BLUE);
    t[0] = 0;
    mm_fmt_cat(t, "MCM-16");
    d_text((240 - text_w(&FONT_L, t)) / 2, 14, &FONT_L, t, C_WHITE);
    t[0] = 0;
    mm_fmt_cat(t, "16-Ch MIDI CONTROLLER MIXER");
    d_text((240 - text_w(&FONT_S, t)) / 2, 52, &FONT_S, t, COL_AMBER);
    /* The faders. */
    for (i = 0; i < MM16_TRACKS; i++) {
        int x = 8 + i * 14;
        int top = 84, h = 78;
        int fh = st.tr[i].val[MM16_P_VOL] * h / 127;
        int audible = mm16_audible(&st, i);
        d_rect(x + 3, top, 4, h, C_LINE);
        if (fh > 0)
            d_rect(x + 3, top + h - fh, 4, fh,
                   audible ? COL_BLUE : C_DIM);
        d_rect(x, top + h - fh - 3, 10, 6,
               st.tr[i].muted ? COL_RED
               : st.tr[i].solo ? COL_YELLOW : COL_AMBER);
    }
    t[0] = 0;
    mm_fmt_cat(t, "by JCB Designs");
    d_text((240 - text_w(&FONT_XS, t)) / 2, 172, &FONT_XS, t, C_GRAY);
    t[0] = 0;
    mm_fmt_cat(t, "SEQ = MIXER    EDIT = SETUP");
    d_text((240 - text_w(&FONT_XS, t)) / 2, 192, &FONT_XS, t, C_HI);
    t[0] = 0;
    mm_fmt_cat(t, "FX = STOP   PLAY   REC = START");
    d_text((240 - text_w(&FONT_XS, t)) / 2, 206, &FONT_XS, t, C_GRAY);
    /* Footer bar: version, and transport while it runs. */
    d_rect(0, 222, 240, 18, C_BLACK);
    d_text(8, 225, &FONT_XS, "SEQ = MIXER", COL_YELLOW);
    if (playing)
        d_text(104, 225, &FONT_XS, "PLAYING", COL_GREEN);
    d_text(240 - 8 - text_w(&FONT_XS, "V" APP_VERSION), 225,
           &FONT_XS, "V" APP_VERSION, C_GRAY);
}

static void draw_header(void)
{
    char t[48];
    d_rect(0, 0, 240, 4, COL_AMBER);
    d_rect(0, 4, 240, 3, COL_BLUE);
    if (plat_ms() < msg_until && msg[0][0]) {
        int len = 0;
        const felucca_font_t *f;
        while (msg[0][len]) len++;
        f = len > 13 ? &FONT_S : &FONT_B;
        {
            int32_t x = d_text(10, 10, f, msg[0], C_WHITE);
            d_text(x + 8, 10, f, msg[1], COL_YELLOW);
        }
        return;
    }
    d_text(10, 10, &FONT_B, "MCM-16", C_WHITE);
    {
        char b[16];
        mm_fmt_bpm(b, st.bpm_x10);
        t[0] = 0;
        mm_fmt_cat(t, "SCENE ");
        mm_fmt_cat_int(t, st.scene + 1);
        mm_fmt_cat(t, " ");
        mm_fmt_cat(t, b);
        mm_fmt_cat(t, playing ? " PLAY" : " STOP");
        if (st.usb_host_on)
            mm_fmt_cat(t, plat_usb_host_state() == USBH_CONNECTED
                       ? " USBH" : " USBH?");
        if (st.ble_on)
            mm_fmt_cat(t, plat_ble_device() == BLE_DEV_READY
                          || plat_ble_connected() ? " BLE" : " BLE?");
    }
    d_text(240 - 10 - text_w(&FONT_XS, t), 14, &FONT_XS, t, C_HI);
}

static void draw_mixer(void)
{
    char t[48];
    int i, sel_master = st.selected == MM16_MASTER_SEL;
    draw_header();
    /* Big readout: selected track (or MASTER) + master value,
     * always visible. */
    t[0] = 0;
    if (sel_master) {
        mm_fmt_cat(t, "MASTER");
    } else {
        mm_fmt_cat(t, "TRACK ");
        mm_fmt_cat_int(t, st.selected + 1);
        mm_fmt_cat(t, "  CH");
        mm_fmt_cat_int(t, st.tr[st.selected].channel + 1);
    }
    if (sel_master)
        d_rect(6, 32, 120, 24, COL_PANEL);
    d_text(10, 34, &FONT_M, t, C_WHITE);
    t[0] = 0;
    mm_fmt_cat(t, "MASTER ");
    mm_fmt_cat_int(t, st.master);
    if (st.master_muted) mm_fmt_cat(t, " M");
    d_text(240 - 10 - text_w(&FONT_S, t), 38, &FONT_S, t,
           st.master_muted ? COL_RED : COL_AMBER);
    /* Four value boxes for the selected track. */
    {
        static const char *const BOX[MM16_PARAMS] = {
            "VOLUME", "PAN", "FX 1", "FX 2"
        };
        for (i = 0; i < MM16_PARAMS; i++) {
            int x = 4 + i * 59;
            d_rect(x, 60, 56, 34, COL_PANEL);
            d_text(x + 6, 63, &FONT_XS, BOX[i], C_GRAY);
            t[0] = 0;
            if (sel_master) {
                if (i == MM16_P_VOL) mm_fmt_cat_int(t, st.master);
                else mm_fmt_cat(t, "-");
            } else if (i == MM16_P_PAN) {
                char pb[5];
                mm16_fmt_pan(pb, st.tr[st.selected].val[i]);
                mm_fmt_cat(t, pb);
            } else {
                mm_fmt_cat_int(t, st.tr[st.selected].val[i]);
            }
            d_text(x + 6, 74, &FONT_M, t,
                   i == MM16_P_VOL && !sel_master
                       && !mm16_audible(&st, st.selected)
                   ? C_DIM : C_WHITE);
        }
        if (!sel_master && st.tr[st.selected].muted)
            d_text(10, 96, &FONT_XS, "MUTED - LFO HEARS IT",
                   COL_RED);
        else if (!sel_master && st.tr[st.selected].solo)
            d_text(10, 96, &FONT_XS, "SOLO - SEL CLEARS", COL_YELLOW);
        else if (sel_master && st.master_muted)
            d_text(10, 96, &FONT_XS, "MASTER MUTED - LFO HEARS IT",
                   COL_RED);
    }
    /* 16 mini strips: volume bar + cap, M/S state, selected
     * highlighted. */
    for (i = 0; i < MM16_TRACKS; i++) {
        int x = 7 + i * 14;
        int top = 112, h = 46;
        int fh = st.tr[i].val[MM16_P_VOL] * h / 127;
        int audible = mm16_audible(&st, i);
        if (i == st.selected)
            d_rect(x - 2, top - 4, 14, h + 22, COL_PANEL);
        d_rect(x + 3, top, 4, h, C_LINE);
        if (fh > 0)
            d_rect(x + 3, top + h - fh, 4, fh,
                   audible ? COL_BLUE : C_DIM);
        d_rect(x, top + h - fh - 2, 10, 5,
               i == st.selected ? COL_YELLOW : C_WHITE);
        if (st.tr[i].muted)
            d_text(x + 2, top - 14, &FONT_XS, "M", COL_RED);
        else if (st.tr[i].solo)
            d_text(x + 2, top - 14, &FONT_XS, "S", COL_YELLOW);
        t[0] = 0;
        mm_fmt_cat_int(t, i + 1);
        d_text(x + (i < 9 ? 2 : 0), top + h + 4, &FONT_XS, t,
               i == st.selected ? C_WHITE : C_GRAY);
    }
    d_text(10, 184, &FONT_XS, "SELECT=TRK PRESET=SCENE ALGO=TEMPO",
           C_GRAY);
    d_text(10, 197, &FONT_XS, "K1 VOL K2 PAN K3 FX1 K4 FX2", C_GRAY);
    d_text(10, 210, &FONT_XS, "LFO=MUTE SEL=SOLO ENV=SEND ALL",
           C_DIM);
    d_text(10, 223, &FONT_XS, "FX=STOP PLAY=PLAY REC=START", C_DIM);
}

static void draw_setup(void)
{
    int i, first = setup_row - 3;
    draw_header();
    d_text(10, 34, &FONT_M, "SETUP", C_WHITE);
    d_text(140, 40, &FONT_XS, "SELECT + PRESET", C_GRAY);
    if (first < 0) first = 0;
    if (first > ROW_COUNT - 8) first = ROW_COUNT - 8;
    for (i = 0; i < 8; i++) {
        int row = first + i;
        int y = 62 + i * 19;
        char v[28];
        if (row == setup_row)
            d_rect(6, y - 2, 228, 17, COL_PANEL);
        d_text(12, y, &FONT_XS, row == setup_row ? ">" : " ",
               COL_YELLOW);
        d_text(26, y, &FONT_XS, ROW_NAME[row],
               row == setup_row ? C_WHITE : C_GRAY);
        row_value(row, v);
        d_text(240 - 12 - text_w(&FONT_XS, v), y, &FONT_XS, v, C_HI);
    }
    d_text(10, 214, &FONT_XS, "K1 FINE  ALGO TEMPO  K2-K4 MIX",
           C_GRAY);
    d_text(10, 226, &FONT_XS, "SEQ MIXER  GLO HOME", C_DIM);
}

static void draw(void)
{
    int band;
    for (band = 0; band < 2; band++) {
        draw_yoff = band ? 144 : 0;
        cv_begin(240, band ? 96 : 144, C_BLACK);
        if (page == PAGE_HOME) draw_home();
        else if (page == PAGE_SETUP) draw_setup();
        else draw_mixer();
        cv_blit(0, (uint32_t)draw_yoff);
    }
    draw_yoff = 0;
}

/* ------------------------------------------------------------------ */
/* Init / frame                                                        */
/* ------------------------------------------------------------------ */

void app_init(void)
{
    state_load();
    page = PAGE_HOME;             /* the picture stays up */
    playing = 0;
    clock_acc_us = 0;
    clocks_sent = 0;
    thru_count = 0;
    follow_count = 0;
    octave = 0;
    setup_row = 0;
    tap_count = 0;
    prev_keys = 0;
    prev_buttons = 0;
    sendq_head = sendq_tail = 0;
    ble_want = 0;
    ble_was_conn = ble_was_ready = 0;
    memset(panel_vel, 0, sizeof(panel_vel));
    redraw = 1;
}

void app_ui_init(void)
{
    touch_on(1);
    lcd_fill(0, 0, 240, 240, C_BLACK);
    redraw = 1;
}

void app_frame(void)
{
    static int host_applied;
    if (!host_applied) {
        host_applied = 1;
        if (st.usb_host_on)
            plat_usb_host(1);     /* boot is always a device first */
        if (st.ble_on && st.ble_auto)
            ble_want = 1;         /* find the other unit again */
    }
    handle_panel();
    queue_drain();
    /* USB host link changes (other gear on the cable). */
    {
        int m = plat_usb_host_msg();
        if (m == USBH_MSG_MIDI) {
            const char *nm = plat_usb_host_name();
            app_say("CONNECTED", nm[0] ? nm : "USB MIDI");
            send_all();           /* the gear hears the mixer */
            redraw = 1;
        } else if (m == USBH_MSG_NOMIDI) {
            app_say("NO MIDI THERE", "CHECK OTHER GEAR");
            redraw = 1;
        } else if (m == USBH_MSG_LOW) {
            app_say("USB POWER LOW", "USE POWERED ADAPTER");
            redraw = 1;
        } else if (m == USBH_MSG_LOST) {
            app_say("OTHER GEAR GONE", "CHECK CABLE");
            redraw = 1;
        } else if (m == USBH_MSG_ON) {
            app_say("USB HOST ON", "CONNECT OTHER GEAR");
            redraw = 1;
        } else if (m == USBH_MSG_OFF) {
            app_say("USB HOST OFF", "COMPUTER AGAIN");
            redraw = 1;
        }
        if (plat_usb_lost()) {
            memset(panel_vel, 0, sizeof(panel_vel));
            redraw = 1;
        }
    }
    /* Bluetooth: peripheral link, and finding/reconnecting the
     * other unit as central (the RT8 pattern). */
    if (st.ble_on) {
        int conn = plat_ble_connected();
        int ready = plat_ble_device() == BLE_DEV_READY;
        int pk = plat_ble_passkey();
        if (conn && !ble_was_conn) {
            app_say("BLE LINKED", "SENDING MIXER");
            send_all();
            redraw = 1;
        } else if (!conn && ble_was_conn) {
            app_say("BLE LINK GONE", "");
            redraw = 1;
        }
        ble_was_conn = conn;
        if (ready && !ble_was_ready) {
            ble_want = 0;
            app_say("BLE CONNECTED", st.ble_name);
            send_all();
            redraw = 1;
        } else if (!ready && ble_was_ready) {
            app_say("BLE OTHER GONE", st.ble_auto
                    ? "WILL RECONNECT" : "");
            if (st.ble_auto) {
                ble_want = 1;
                ble_retry_at = plat_ms() + 3000;
            }
            redraw = 1;
        }
        ble_was_ready = ready;
        if (pk >= 0) {
            char v[28] = "CODE ";
            mm_fmt_cat_int(v, pk);
            app_say("BLE PAIRING", v);
        }
        if (ble_want && !ready
            && plat_ble_state() == BLE_READY
            && plat_ms() >= ble_retry_at) {
            int dev = plat_ble_device();
            if (dev == BLE_DEV_OFF) {
                plat_ble_scan(1);
                ble_scan_since = plat_ms();
            } else if (dev == BLE_DEV_SCANNING) {
                int i, best = -1, best_rssi = -999;
                char nm[21];
                for (i = 0; i < 8; i++) {
                    int rssi = -999;
                    if (!plat_ble_found(i, nm, &rssi)) continue;
                    if (st.ble_name[0]
                        && !mm_strcmp(nm, st.ble_name)) {
                        best = i; /* the remembered unit */
                        break;
                    }
                    if (rssi > best_rssi) {
                        best_rssi = rssi;
                        best = i;
                    }
                }
                if (best >= 0
                    && (st.ble_name[0]
                        || plat_ms() - ble_scan_since > 1500)) {
                    char nm2[21];
                    if (plat_ble_found(best, nm2, 0)) {
                        int j;
                        for (j = 0; j < 20 && nm2[j]; j++)
                            st.ble_name[j] = nm2[j];
                        st.ble_name[j] = 0;
                        mark_dirty();
                        if (save_allowed()) save_now();
                    }
                    plat_ble_connect(best);
                } else if (plat_ms() - ble_scan_since > 15000) {
                    plat_ble_scan(0);
                    ble_retry_at = plat_ms() + 10000;
                    if (!st.ble_auto) ble_want = 0;
                    app_say("BLE NOT FOUND",
                            "OTHER UNIT ON? BT ON?");
                    redraw = 1;
                }
            }
        }
    }
    ann_tick(plat_ms());
    /* Autosave: debounced, and never while the clock runs. */
    if (dirty && save_allowed()
        && plat_ms() - last_change_ms >= 800)
        save_now();
    if (msg_until && plat_ms() >= msg_until) {
        msg_until = 0;
        redraw = 1;
    }
    if (redraw) {
        redraw = 0;
        draw();
    }
}

void app_input_only(void)
{
    handle_panel();
}

/* ------------------------------------------------------------------ */
/* Host simulator checks                                               */
/* ------------------------------------------------------------------ */

#ifdef PLAT_HOST
int app_expect(const char *what, int *got)
{
    if (!mm_strcmp(what, "home") || !mm_strcmp(what, "logo"))
        *got = page == PAGE_HOME;
    else if (!mm_strcmp(what, "page")) *got = page;
    else if (!mm_strcmp(what, "mixer")) *got = page == PAGE_MIXER;
    else if (!mm_strcmp(what, "setup")) *got = page == PAGE_SETUP;
    else if (!mm_strcmp(what, "playing")) *got = playing;
    else if (!mm_strcmp(what, "selected")) *got = st.selected + 1;
    else if (!mm_strcmp(what, "scene")) *got = st.scene + 1;
    else if (!mm_strcmp(what, "bpm_x10")) *got = st.bpm_x10;
    else if (!mm_strcmp(what, "master")) *got = st.master;
    else if (!mm_strcmp(what, "master_chan"))
        *got = st.master_chan + 1;
    else if (!mm_strcmp(what, "master_muted"))
        *got = st.master_muted;
    else if (!mm_strcmp(what, "mmc_id")) *got = st.mmc_id;
    else if (!mm_strcmp(what, "clock_on")) *got = st.clock_on;
    else if (!mm_strcmp(what, "follow_on")) *got = st.follow_on;
    else if (!mm_strcmp(what, "thru_on")) *got = st.thru_on;
    else if (!mm_strcmp(what, "ble_on")) *got = st.ble_on;
    else if (!mm_strcmp(what, "ble_dev")) *got = plat_ble_device();
    else if (!mm_strcmp(what, "ble_conn"))
        *got = plat_ble_connected();
    else if (!mm_strcmp(what, "usb_host")) *got = st.usb_host_on;
    else if (!mm_strcmp(what, "usbh_state"))
        *got = plat_usb_host_state();
    else if (!mm_strcmp(what, "cc_vol")) *got = st.cc[MM16_P_VOL];
    else if (!mm_strcmp(what, "cc_pan")) *got = st.cc[MM16_P_PAN];
    else if (!mm_strcmp(what, "cc_fx1")) *got = st.cc[MM16_P_FX1];
    else if (!mm_strcmp(what, "cc_fx2")) *got = st.cc[MM16_P_FX2];
    else if (!mm_strcmp(what, "clocks_sent"))
        *got = (int)clocks_sent;
    else if (!mm_strcmp(what, "thru_count")) *got = (int)thru_count;
    else if (!mm_strcmp(what, "follow_count"))
        *got = (int)follow_count;
    else if (!mm_strcmp(what, "dirty")) *got = dirty;
    else if (!mm_strcmp(what, "saves")) *got = (int)save_count;
    else if (!mm_strcmp(what, "setup_row")) *got = setup_row;
    else if (!mm_strcmp(what, "octave")) *got = octave;
    else if (!mm_strcmp(what, "queue")) *got = queue_pending();
    else {
        /* volN / panN / fx1N / fx2N / mutedN / soloN /
         * channelN / effvolN, N = 1..16 */
        static const char *const PRE[] = {
            "vol", "pan", "fx1", "fx2", "muted", "solo",
            "channel", "effvol"
        };
        int k, n = -1, which = -1;
        for (k = 0; k < 8; k++) {
            int j = 0;
            while (PRE[k][j] && what[j] == PRE[k][j]) j++;
            if (PRE[k][j] == 0 && what[j] >= '0' && what[j] <= '9') {
                int v = what[j] - '0';
                if (what[j + 1] >= '0' && what[j + 1] <= '9')
                    v = v * 10 + (what[j + 1] - '0');
                if (v >= 1 && v <= MM16_TRACKS) {
                    which = k;
                    n = v - 1;
                }
            }
        }
        if (which < 0) return 0;
        switch (which) {
        case 0: *got = st.tr[n].val[MM16_P_VOL]; break;
        case 1: *got = st.tr[n].val[MM16_P_PAN]; break;
        case 2: *got = st.tr[n].val[MM16_P_FX1]; break;
        case 3: *got = st.tr[n].val[MM16_P_FX2]; break;
        case 4: *got = st.tr[n].muted; break;
        case 5: *got = st.tr[n].solo; break;
        case 6: *got = st.tr[n].channel + 1; break;
        case 7: *got = mm16_effective_vol(&st, n); break;
        default: *got = -1; break;
        }
    }
    return 1;
}
#endif
