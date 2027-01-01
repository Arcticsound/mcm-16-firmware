/*
 * mm16.c - MCM-16 MIDI Controller Mixer core logic.
 * Author: John. MIT licensed. See mm16.h.
 *
 * Freestanding-clean: no string.h, no libm, no float, no
 * 64-bit division (the FM-1 target has no __udivdi3).
 */
#include "mm16.h"

static uint8_t clamp127(int32_t v)
{
    return (uint8_t)(v < 0 ? 0 : v > 127 ? 127 : v);
}

void mm16_defaults(mm16_state_t *st, mm16_scene_t scenes[MM16_SCENES])
{
    int t, p, s, i;
    for (t = 0; t < MM16_TRACKS; t++) {
        st->tr[t].val[MM16_P_VOL] = 100;
        st->tr[t].val[MM16_P_PAN] = MM16_PAN_CENTER;
        st->tr[t].val[MM16_P_FX1] = 0;
        st->tr[t].val[MM16_P_FX2] = 0;
        st->tr[t].channel = (uint8_t)t;   /* track n -> channel n */
        st->tr[t].muted = 0;
        st->tr[t].solo = 0;
    }
    st->master = 100;
    st->master_chan = 0;                  /* channel 1 */
    st->master_muted = 0;
    st->cc[MM16_P_VOL] = 7;
    st->cc[MM16_P_PAN] = 10;
    st->cc[MM16_P_FX1] = 91;             /* Effect 1 depth/send */
    st->cc[MM16_P_FX2] = 93;             /* Effect 2 depth/send */
    st->mmc_id = 127;                     /* all devices */
    st->clock_on = 1;
    st->follow_on = 1;
    st->thru_on = 1;
    st->bpm_x10 = 1200;
    st->scene = 0;
    st->selected = 0;
    st->ble_on = 0;
    st->ble_auto = 0;
    st->usb_host_on = 0;
    for (i = 0; i < 21; i++) st->ble_name[i] = 0;
    for (s = 0; s < MM16_SCENES; s++) {
        for (t = 0; t < MM16_TRACKS; t++) {
            for (p = 0; p < MM16_PARAMS; p++)
                scenes[s].val[t][p] = st->tr[t].val[p];
            scenes[s].flags[t] = 0;
        }
        scenes[s].master = 100;
        scenes[s].master_muted = 0;
    }
}

uint32_t mm16_crc32(const uint8_t *data, uint32_t n)
{
    /* CRC-32 IEEE, bitwise (the blob is 812 bytes; speed is
     * not the point, and no table keeps the image small). */
    uint32_t crc = 0xFFFFFFFFu;
    uint32_t i;
    int b;
    for (i = 0; i < n; i++) {
        crc ^= data[i];
        for (b = 0; b < 8; b++)
            crc = (crc >> 1)
                ^ (0xEDB88320u & (uint32_t)-(int32_t)(crc & 1u));
    }
    return crc ^ 0xFFFFFFFFu;
}

uint32_t mm16_serialize(const mm16_state_t *st,
                        const mm16_scene_t scenes[MM16_SCENES],
                        uint8_t *out)
{
    uint32_t o = 0, crc;
    int t, p, s, i;
    out[o++] = 'M'; out[o++] = 'M'; out[o++] = '1'; out[o++] = '6';
    out[o++] = 1;                         /* version */
    out[o++] = st->ble_on ? 1 : 0;
    out[o++] = st->ble_auto ? 1 : 0;
    out[o++] = st->usb_host_on ? 1 : 0;
    for (i = 0; i < 21; i++) out[o++] = (uint8_t)st->ble_name[i];
    out[o++] = st->selected;
    out[o++] = st->scene;
    out[o++] = st->clock_on ? 1 : 0;
    out[o++] = st->follow_on ? 1 : 0;
    out[o++] = st->thru_on ? 1 : 0;
    out[o++] = st->mmc_id;
    out[o++] = st->master_chan;
    out[o++] = st->master;
    for (p = 0; p < MM16_PARAMS; p++) out[o++] = st->cc[p];
    out[o++] = (uint8_t)(st->bpm_x10 & 0xFF);
    out[o++] = (uint8_t)(st->bpm_x10 >> 8);
    out[o++] = st->master_muted ? 1 : 0;
    for (t = 0; t < MM16_TRACKS; t++) {
        for (p = 0; p < MM16_PARAMS; p++) out[o++] = st->tr[t].val[p];
        out[o++] = st->tr[t].channel;
        out[o++] = st->tr[t].muted ? 1 : 0;
        out[o++] = st->tr[t].solo ? 1 : 0;
    }
    for (s = 0; s < MM16_SCENES; s++) {
        for (t = 0; t < MM16_TRACKS; t++)
            for (p = 0; p < MM16_PARAMS; p++)
                out[o++] = scenes[s].val[t][p];
        for (t = 0; t < MM16_TRACKS; t++) out[o++] = scenes[s].flags[t];
        out[o++] = scenes[s].master;
        out[o++] = scenes[s].master_muted ? 1 : 0;
    }
    crc = mm16_crc32(out, o);
    out[o++] = (uint8_t)crc;
    out[o++] = (uint8_t)(crc >> 8);
    out[o++] = (uint8_t)(crc >> 16);
    out[o++] = (uint8_t)(crc >> 24);
    return o;                             /* MM16_BLOB_SIZE */
}

int mm16_deserialize(mm16_state_t *st,
                     mm16_scene_t scenes[MM16_SCENES],
                     const uint8_t *data, uint32_t n)
{
    uint32_t crc, o;
    int t, p, s, i;
    if (n != MM16_BLOB_SIZE) return -1;
    if (data[0] != 'M' || data[1] != 'M' || data[2] != '1'
        || data[3] != '6' || data[4] != 1)
        return -1;
    crc = (uint32_t)data[MM16_BLOB_SIZE - 4]
        | (uint32_t)data[MM16_BLOB_SIZE - 3] << 8
        | (uint32_t)data[MM16_BLOB_SIZE - 2] << 16
        | (uint32_t)data[MM16_BLOB_SIZE - 1] << 24;
    if (mm16_crc32(data, MM16_BLOB_SIZE - 4) != crc) return -1;
    /* Good blob: load it, clamping every field so even a
     * hand-edited record can only produce a sane mixer. */
    o = 5;
    st->ble_on = data[o++] ? 1 : 0;
    st->ble_auto = data[o++] ? 1 : 0;
    st->usb_host_on = data[o++] ? 1 : 0;
    for (i = 0; i < 21; i++) st->ble_name[i] = (char)data[o++];
    st->ble_name[20] = 0;
    st->selected = data[o] <= MM16_MASTER_SEL ? data[o] : 0; o++;
    st->scene = data[o] < MM16_SCENES ? data[o] : 0; o++;
    st->clock_on = data[o++] ? 1 : 0;
    st->follow_on = data[o++] ? 1 : 0;
    st->thru_on = data[o++] ? 1 : 0;
    st->mmc_id = clamp127(data[o++]);
    st->master_chan = (uint8_t)(data[o++] & 0x0F);
    st->master = clamp127(data[o++]);
    for (p = 0; p < MM16_PARAMS; p++) st->cc[p] = clamp127(data[o++]);
    st->bpm_x10 = (uint16_t)(data[o] | (uint16_t)data[o + 1] << 8);
    o += 2;
    if (st->bpm_x10 < 400) st->bpm_x10 = 400;
    if (st->bpm_x10 > 2400) st->bpm_x10 = 2400;
    st->master_muted = data[o++] ? 1 : 0;
    for (t = 0; t < MM16_TRACKS; t++) {
        for (p = 0; p < MM16_PARAMS; p++)
            st->tr[t].val[p] = clamp127(data[o++]);
        st->tr[t].channel = (uint8_t)(data[o++] & 0x0F);
        st->tr[t].muted = data[o++] ? 1 : 0;
        st->tr[t].solo = data[o++] ? 1 : 0;
    }
    for (s = 0; s < MM16_SCENES; s++) {
        for (t = 0; t < MM16_TRACKS; t++)
            for (p = 0; p < MM16_PARAMS; p++)
                scenes[s].val[t][p] = clamp127(data[o++]);
        for (t = 0; t < MM16_TRACKS; t++)
            scenes[s].flags[t] = (uint8_t)(data[o++] & 0x03);
        scenes[s].master = clamp127(data[o++]);
        scenes[s].master_muted = data[o++] ? 1 : 0;
    }
    return 0;
}

int mm16_audible(const mm16_state_t *st, int t)
{
    int i, any_solo = 0;
    if (t < 0 || t >= MM16_TRACKS) return 0;
    for (i = 0; i < MM16_TRACKS; i++)
        if (st->tr[i].solo) any_solo = 1;
    if (st->tr[t].muted) return 0;
    if (any_solo && !st->tr[t].solo) return 0;
    return 1;
}

uint8_t mm16_effective_vol(const mm16_state_t *st, int t)
{
    if (!mm16_audible(st, t)) return 0;
    return st->tr[t].val[MM16_P_VOL];
}

uint8_t mm16_effective_master(const mm16_state_t *st)
{
    return st->master_muted ? 0 : st->master;
}

uint32_t mm16_cc_packet(uint8_t channel, uint8_t cc, uint8_t val)
{
    return 0x0Bu
        | (uint32_t)(0xB0 | (channel & 0x0F)) << 8
        | (uint32_t)(cc & 0x7F) << 16
        | (uint32_t)(val & 0x7F) << 24;
}

uint32_t mm16_param_packet(const mm16_state_t *st, int t, int param)
{
    uint8_t v = param == MM16_P_VOL ? mm16_effective_vol(st, t)
                                    : st->tr[t].val[param];
    return mm16_cc_packet(st->tr[t].channel, st->cc[param], v);
}

uint32_t mm16_master_packet(const mm16_state_t *st)
{
    /* Master rides the VOLUME CC number on the master channel
     * (CC7 on channel 1 until John changes either in setup). */
    return mm16_cc_packet(st->master_chan, st->cc[MM16_P_VOL],
                          mm16_effective_master(st));
}

int mm16_mmc_packets(uint8_t mmc_id, uint8_t cmd, uint32_t out[2])
{
    /* F0 7F <id> 06 <cmd> F7, as two 3-byte SysEx packets:
     * CIN 4 = SysEx start/continue, CIN 7 = SysEx ends (3). */
    out[0] = 0x04u | 0xF0u << 8 | 0x7Fu << 16
        | (uint32_t)(mmc_id & 0x7F) << 24;
    out[1] = 0x07u | 0x06u << 8 | (uint32_t)(cmd & 0x7F) << 16
        | 0xF7u << 24;
    return 2;
}

int mm16_transport_packets(int action, uint8_t mmc_id,
                           uint32_t out[3])
{
    uint8_t rt = action == MM16_TR_START ? 0xFA
               : action == MM16_TR_PLAY ? 0xFB : 0xFC;
    uint8_t cmd = action == MM16_TR_STOP ? MM16_MMC_STOP
                                         : MM16_MMC_PLAY;
    out[0] = 0x0Fu | (uint32_t)rt << 8;
    mm16_mmc_packets(mmc_id, cmd, out + 1);
    return 3;
}

uint32_t mm16_clock_us(uint16_t bpm_x10)
{
    /* 60 s / (bpm * 24 ticks) in microseconds, bpm = bpm_x10/10:
     * 600,000,000 / (bpm_x10 * 24) = 25,000,000 / bpm_x10.
     * One 32-bit divide; the range keeps it exact enough that
     * 24 ticks land within a few microseconds of the beat. */
    if (bpm_x10 < 400) bpm_x10 = 400;
    if (bpm_x10 > 2400) bpm_x10 = 2400;
    return 25000000u / bpm_x10;
}

void mm16_scene_capture(const mm16_state_t *st, mm16_scene_t *sc)
{
    int t, p;
    for (t = 0; t < MM16_TRACKS; t++) {
        for (p = 0; p < MM16_PARAMS; p++)
            sc->val[t][p] = st->tr[t].val[p];
        sc->flags[t] = (uint8_t)((st->tr[t].muted ? 1 : 0)
                                 | (st->tr[t].solo ? 2 : 0));
    }
    sc->master = st->master;
    sc->master_muted = st->master_muted;
}

void mm16_scene_apply(mm16_state_t *st, const mm16_scene_t *sc)
{
    int t, p;
    for (t = 0; t < MM16_TRACKS; t++) {
        for (p = 0; p < MM16_PARAMS; p++)
            st->tr[t].val[p] = sc->val[t][p];
        st->tr[t].muted = sc->flags[t] & 1;
        st->tr[t].solo = (sc->flags[t] >> 1) & 1;
    }
    st->master = sc->master;
    st->master_muted = sc->master_muted;
}

void mm16_fmt_pan(char out[5], uint8_t pan)
{
    int d = (int)pan - MM16_PAN_CENTER;
    int o = 0;
    if (d == 0) {
        out[0] = 'C'; out[1] = 0;
        return;
    }
    out[o++] = d < 0 ? 'L' : 'R';
    if (d < 0) d = -d;
    if (d >= 10) out[o++] = (char)('0' + d / 10);
    out[o++] = (char)('0' + d % 10);
    out[o] = 0;
}
