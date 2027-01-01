/*
 * test_mm16.c - host tests for the MCM-16 core (mm16.c).
 * Author: John. MIT licensed.
 *
 * Build + run (from firmware/):
 *   cc -std=c99 -Wall -Wextra -Werror \
 *      -fsanitize=address,undefined -g \
 *      tests/test_mm16.c app/mm16.c -o /tmp/test_mm16
 *   /tmp/test_mm16
 *
 * Covers: defaults, CC packet building, mute/solo effective
 * values and restore, scene capture/apply, serialize/CRC
 * round-trip + corruption + torn (short) records, transport
 * byte sequences (Start/Continue/Stop + MMC), clock tick
 * math, pan formatting.
 */
#include <stdio.h>
#include <string.h>
#include "../app/mm16.h"

static int checks, fails;
#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        fails++; \
        printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

/* Packet byte helpers: status, data1, data2. */
static int p_st(uint32_t p) { return (int)((p >> 8) & 0xFF); }
static int p_d1(uint32_t p) { return (int)((p >> 16) & 0xFF); }
static int p_d2(uint32_t p) { return (int)((p >> 24) & 0xFF); }
static int p_cin(uint32_t p) { return (int)(p & 0x0F); }

static void test_defaults(void)
{
    mm16_state_t st;
    mm16_scene_t sc[MM16_SCENES];
    int t, s;
    mm16_defaults(&st, sc);
    for (t = 0; t < 16; t++) {
        CHECK(st.tr[t].val[MM16_P_VOL] == 100);
        CHECK(st.tr[t].val[MM16_P_PAN] == 64);
        CHECK(st.tr[t].val[MM16_P_FX1] == 0);
        CHECK(st.tr[t].val[MM16_P_FX2] == 0);
        CHECK(st.tr[t].channel == t);
        CHECK(!st.tr[t].muted && !st.tr[t].solo);
        CHECK(mm16_audible(&st, t));
        CHECK(mm16_effective_vol(&st, t) == 100);
    }
    CHECK(st.master == 100 && st.master_chan == 0);
    CHECK(st.cc[MM16_P_VOL] == 7 && st.cc[MM16_P_PAN] == 10);
    CHECK(st.cc[MM16_P_FX1] == 91 && st.cc[MM16_P_FX2] == 93);
    CHECK(st.mmc_id == 127 && st.clock_on && st.follow_on);
    CHECK(st.bpm_x10 == 1200 && st.scene == 0);
    for (s = 0; s < MM16_SCENES; s++) {
        CHECK(sc[s].val[0][MM16_P_VOL] == 100);
        CHECK(sc[s].val[15][MM16_P_PAN] == 64);
        CHECK(sc[s].master == 100 && sc[s].flags[3] == 0);
    }
}

static void test_packets(void)
{
    mm16_state_t st;
    mm16_scene_t sc[MM16_SCENES];
    uint32_t p;
    mm16_defaults(&st, sc);
    /* Track 5 (index 4) on channel 5, FX1 = 40: CC91 ch5. */
    st.tr[4].val[MM16_P_FX1] = 40;
    p = mm16_param_packet(&st, 4, MM16_P_FX1);
    CHECK(p_cin(p) == 0x0B && p_st(p) == 0xB4);
    CHECK(p_d1(p) == 91 && p_d2(p) == 40);
    /* Pan center goes out as 64. */
    p = mm16_param_packet(&st, 0, MM16_P_PAN);
    CHECK(p_st(p) == 0xB0 && p_d1(p) == 10 && p_d2(p) == 64);
    /* Reassigned CC numbers are honoured. */
    st.cc[MM16_P_FX2] = 20;
    st.tr[1].val[MM16_P_FX2] = 127;
    p = mm16_param_packet(&st, 1, MM16_P_FX2);
    CHECK(p_st(p) == 0xB1 && p_d1(p) == 20 && p_d2(p) == 127);
    /* Master: CC7 on master channel; mute sends 0, restore 100. */
    st.master_chan = 15;
    p = mm16_master_packet(&st);
    CHECK(p_st(p) == 0xBF && p_d1(p) == 7 && p_d2(p) == 100);
    st.master_muted = 1;
    CHECK(p_d2(mm16_master_packet(&st)) == 0);
    CHECK(mm16_effective_master(&st) == 0);
    st.master_muted = 0;
    CHECK(p_d2(mm16_master_packet(&st)) == 100);
    /* Channel/CC/value masking can never leak a status bit. */
    p = mm16_cc_packet(0xFF, 0xFF, 0xFF);
    CHECK(p_st(p) == 0xBF && p_d1(p) == 0x7F && p_d2(p) == 0x7F);
}

static void test_mute_solo(void)
{
    mm16_state_t st;
    mm16_scene_t sc[MM16_SCENES];
    int t;
    mm16_defaults(&st, sc);
    st.tr[2].val[MM16_P_VOL] = 90;
    /* Mute: effective 0, stored value kept, unmute restores. */
    st.tr[2].muted = 1;
    CHECK(mm16_effective_vol(&st, 2) == 0);
    CHECK(p_d2(mm16_param_packet(&st, 2, MM16_P_VOL)) == 0);
    CHECK(st.tr[2].val[MM16_P_VOL] == 90);
    st.tr[2].muted = 0;
    CHECK(mm16_effective_vol(&st, 2) == 90);
    /* Solo track 3: everyone else effective 0, track 3 kept. */
    st.tr[2].solo = 1;
    for (t = 0; t < 16; t++)
        CHECK(mm16_effective_vol(&st, t) == (t == 2 ? 90 : 0));
    /* A second solo joins; clearing both restores everyone. */
    st.tr[5].solo = 1;
    CHECK(mm16_effective_vol(&st, 5) == 100);
    CHECK(mm16_effective_vol(&st, 0) == 0);
    st.tr[2].solo = 0;
    st.tr[5].solo = 0;
    for (t = 0; t < 16; t++)
        CHECK(mm16_effective_vol(&st, t) == st.tr[t].val[MM16_P_VOL]);
    /* Muted + soloed: still silent (mute wins). */
    st.tr[1].muted = 1;
    st.tr[1].solo = 1;
    CHECK(mm16_effective_vol(&st, 1) == 0);
    CHECK(mm16_effective_vol(&st, 0) == 0);  /* soloed out */
}

static void test_scenes(void)
{
    mm16_state_t st;
    mm16_scene_t sc[MM16_SCENES];
    mm16_defaults(&st, sc);
    st.tr[0].val[MM16_P_VOL] = 33;
    st.tr[0].val[MM16_P_PAN] = 20;
    st.tr[15].val[MM16_P_FX2] = 111;
    st.tr[3].muted = 1;
    st.tr[4].solo = 1;
    st.master = 77;
    mm16_scene_capture(&st, &sc[2]);
    /* Change everything, then recall. */
    mm16_defaults(&st, sc);   /* also resets scenes: recapture */
    st.tr[0].val[MM16_P_VOL] = 33;
    st.tr[0].val[MM16_P_PAN] = 20;
    st.tr[15].val[MM16_P_FX2] = 111;
    st.tr[3].muted = 1;
    st.tr[4].solo = 1;
    st.master = 77;
    mm16_scene_capture(&st, &sc[2]);
    st.tr[0].val[MM16_P_VOL] = 100;
    st.tr[0].val[MM16_P_PAN] = 64;
    st.tr[15].val[MM16_P_FX2] = 0;
    st.tr[3].muted = 0;
    st.tr[4].solo = 0;
    st.master = 100;
    st.tr[0].channel = 9;     /* setup: recall must not touch */
    st.cc[MM16_P_VOL] = 11;
    mm16_scene_apply(&st, &sc[2]);
    CHECK(st.tr[0].val[MM16_P_VOL] == 33);
    CHECK(st.tr[0].val[MM16_P_PAN] == 20);
    CHECK(st.tr[15].val[MM16_P_FX2] == 111);
    CHECK(st.tr[3].muted == 1 && st.tr[4].solo == 1);
    CHECK(st.master == 77);
    CHECK(st.tr[0].channel == 9 && st.cc[MM16_P_VOL] == 11);
    /* Recalled solo/mute drive the wire values. */
    CHECK(mm16_effective_vol(&st, 4) == 100);
    CHECK(mm16_effective_vol(&st, 0) == 0);
}

static void test_serialize(void)
{
    mm16_state_t st, st2;
    mm16_scene_t sc[MM16_SCENES], sc2[MM16_SCENES];
    uint8_t blob[MM16_BLOB_SIZE], bad[MM16_BLOB_SIZE];
    uint32_t n;
    mm16_defaults(&st, sc);
    st.tr[7].val[MM16_P_VOL] = 55;
    st.tr[7].val[MM16_P_FX1] = 66;
    st.tr[7].channel = 3;
    st.tr[7].muted = 1;
    st.master = 88;
    st.master_chan = 2;
    st.cc[MM16_P_FX1] = 17;
    st.mmc_id = 5;
    st.bpm_x10 = 985;
    st.scene = 6;
    st.selected = 16;
    st.ble_on = 1;
    strcpy(st.ble_name, "FM-1 ABCD");
    sc[6].val[1][MM16_P_PAN] = 30;
    sc[6].flags[1] = 3;
    sc[6].master = 44;
    n = mm16_serialize(&st, sc, blob);
    CHECK(n == MM16_BLOB_SIZE);
    CHECK(blob[0] == 'M' && blob[3] == '6' && blob[4] == 1);
    CHECK(blob[MM16_BLOB_BLE_ON_OFF] == 1);
    mm16_defaults(&st2, sc2);
    CHECK(mm16_deserialize(&st2, sc2, blob, n) == 0);
    CHECK(st2.tr[7].val[MM16_P_VOL] == 55);
    CHECK(st2.tr[7].val[MM16_P_FX1] == 66);
    CHECK(st2.tr[7].channel == 3 && st2.tr[7].muted == 1);
    CHECK(st2.master == 88 && st2.master_chan == 2);
    CHECK(st2.cc[MM16_P_FX1] == 17 && st2.mmc_id == 5);
    CHECK(st2.bpm_x10 == 985 && st2.scene == 6);
    CHECK(st2.selected == 16 && st2.ble_on == 1);
    CHECK(strcmp(st2.ble_name, "FM-1 ABCD") == 0);
    CHECK(sc2[6].val[1][MM16_P_PAN] == 30);
    CHECK(sc2[6].flags[1] == 3 && sc2[6].master == 44);
    /* Byte-identical re-serialize (round trip is stable). */
    {
        uint8_t blob2[MM16_BLOB_SIZE];
        CHECK(mm16_serialize(&st2, sc2, blob2) == n);
        CHECK(memcmp(blob, blob2, n) == 0);
    }
    /* Corruption anywhere is refused, state untouched. */
    memcpy(bad, blob, n);
    bad[100] ^= 0x40;
    st2.master = 12;
    CHECK(mm16_deserialize(&st2, sc2, bad, n) == -1);
    CHECK(st2.master == 12);
    memcpy(bad, blob, n);
    bad[0] = 'X';
    CHECK(mm16_deserialize(&st2, sc2, bad, n) == -1);
    /* Torn / short / empty records are refused. */
    CHECK(mm16_deserialize(&st2, sc2, blob, n - 1) == -1);
    CHECK(mm16_deserialize(&st2, sc2, blob, 0) == -1);
    /* CRC of the empty string and "123456789" (known values). */
    CHECK(mm16_crc32((const uint8_t *)"", 0) == 0);
    CHECK(mm16_crc32((const uint8_t *)"123456789", 9)
          == 0xCBF43926u);
}

static void test_transport(void)
{
    uint32_t out[3];
    /* START: FA, then MMC Play F0 7F 7F 06 02 F7 (id 127). */
    CHECK(mm16_transport_packets(MM16_TR_START, 127, out) == 3);
    CHECK(p_cin(out[0]) == 0x0F && p_st(out[0]) == 0xFA);
    CHECK(p_cin(out[1]) == 0x04 && p_st(out[1]) == 0xF0);
    CHECK(p_d1(out[1]) == 0x7F && p_d2(out[1]) == 127);
    CHECK(p_cin(out[2]) == 0x07 && p_st(out[2]) == 0x06);
    CHECK(p_d1(out[2]) == 0x02 && p_d2(out[2]) == 0xF7);
    /* PLAY: Continue FB + MMC Play, with a chosen device ID. */
    CHECK(mm16_transport_packets(MM16_TR_PLAY, 5, out) == 3);
    CHECK(p_st(out[0]) == 0xFB && p_d2(out[1]) == 5);
    CHECK(p_d1(out[2]) == 0x02);
    /* STOP: FC + MMC Stop (01). */
    CHECK(mm16_transport_packets(MM16_TR_STOP, 127, out) == 3);
    CHECK(p_st(out[0]) == 0xFC && p_d1(out[2]) == 0x01);
}

static void test_clock(void)
{
    /* 24 PPQN: tick = beat / 24. */
    CHECK(mm16_clock_us(1200) == 20833);   /* 120 BPM */
    CHECK(mm16_clock_us(600) == 41666);    /* 60 BPM */
    CHECK(mm16_clock_us(400) == 62500);    /* 40 BPM, slowest */
    CHECK(mm16_clock_us(2400) == 10416);   /* 240 BPM, fastest */
    /* 24 ticks make a beat, within rounding (<= 24 us). */
    CHECK(24 * mm16_clock_us(1200) >= 500000 - 24);
    CHECK(24 * mm16_clock_us(1200) <= 500000);
    CHECK(24 * mm16_clock_us(2400) >= 250000 - 24);
    /* Out-of-range tempos clamp, never divide by zero. */
    CHECK(mm16_clock_us(0) == mm16_clock_us(400));
    CHECK(mm16_clock_us(9999) == mm16_clock_us(2400));
}

static void test_pan_fmt(void)
{
    char b[5];
    mm16_fmt_pan(b, 64);  CHECK(strcmp(b, "C") == 0);
    mm16_fmt_pan(b, 63);  CHECK(strcmp(b, "L1") == 0);
    mm16_fmt_pan(b, 65);  CHECK(strcmp(b, "R1") == 0);
    mm16_fmt_pan(b, 0);   CHECK(strcmp(b, "L64") == 0);
    mm16_fmt_pan(b, 127); CHECK(strcmp(b, "R63") == 0);
    mm16_fmt_pan(b, 32);  CHECK(strcmp(b, "L32") == 0);
}

int main(void)
{
    test_defaults();
    test_packets();
    test_mute_solo();
    test_scenes();
    test_serialize();
    test_transport();
    test_clock();
    test_pan_fmt();
    printf("%s: %d checks, %d failures\n",
           fails ? "FAIL" : "PASS", checks, fails);
    return fails ? 1 : 0;
}
