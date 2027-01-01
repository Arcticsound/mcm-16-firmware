# MCM-16 MIDI Controller Mixer - FM-1 firmware

A strictly-MIDI mixer controller for the M-VAVE FM-1, by John.
Version 0.1.0. 16 tracks, each with volume, pan, Effect 1 send
and Effect 2 send, mute and solo; 8 scenes; master volume;
transport (Stop / Play / Start) with MMC and 24 PPQN clock.
It makes no sound of its own (the render is silence), so it
stays light and stable like John's JCB RT8. The mixer logic is
`app/mm16.c` (host-tested); `app/app.c` is the fm1-base app
around it: panel, screens, MIDI, clock, Bluetooth, USB host,
flash.

Made for John's Roland VS-2480, whose own MIDI mixer controls
volume and pan but not the Effect 1/2 sends without giving up
other controls: here every track gets all four knobs at once
(K1 VOLUME, K2 PAN, K3 FX 1, K4 FX 2), sending CC 7 / 10 / 91 /
93 on the track's channel (all four CC numbers reassignable in
setup). Brand names are descriptive only; no Roland code,
sounds or artwork are included. The home artwork is drawn in
code (16 faders at the live volumes) and is original.

## Build (least invasive route)

The vendored fm1-base in the MIRAGE-1 tree is used read-only;
the build writes only into `jcb-mm16/firmware/app/build/`.

```sh
cd path/to/fm1-base
python3 tools/build.py path/to/mcm-16/firmware/app --host  # simulator
python3 tools/build.py path/to/mcm-16/firmware/app         # device .fwsc
```

Outputs: `firmware/app/build/host/mcm-16_host`,
`firmware/app/build/mcm-16.bin`,
`firmware/app/build/mcm-16.fwsc` (package identity
`FM-1_3400`, distinct from MIRAGE-1's `FM-1_31xx`, RT8's
`FM-1_3200`, DX-1's `FM-1_33xx`; USB product "MCM-16").
Both FM-1 flash chips are accepted - the Puya P25Q80
(JEDEC 856014) and the UC25HQ80 (B36014) - through fm1-base's
default list (`device/fm1_flash_ok.h`, not overridden here);
the build's `firmware.json` names both.

Core portability: `app/mm16.c` is freestanding-clean (no
`<string.h>`, no libm, no float, no 64-bit division).

## Tests

```sh
# Core logic, ASan + UBSan (263 checks):
cd firmware
cc -std=c99 -Wall -Wextra -Werror \
   -fsanitize=address,undefined -g \
   tests/test_mm16.c app/mm16.c -o /tmp/test_mm16
/tmp/test_mm16

# Simulator (126 + 35 checks, screenshots):
firmware/app/build/host/mcm-16_host \
    firmware/app/tests/sim.txt /tmp/mm16sim
    # home/mixer knobs/mute/solo/master/scenes/transport+clock/
    # setup CC reassign + track channel/follow-in/thru/
    # SEND ALL/clear/reboot persistence
firmware/app/build/host/mcm-16_host \
    firmware/app/tests/sim2.txt /tmp/mm16sim2
    # Bluetooth peripheral + BLE OTHER central, USB host
firmware/app/build/host/mcm-16_host \
    firmware/app/tests/demo.txt firmware/demo
    # demo-home.png / demo-mixer.png / demo-setup.png
```

Simulator-only so far: not hardware-verified. In particular
the MMC SysEx over BLE, clock jitter on BLE/USB-host, and the
VS-2480's response to CC91/CC93 sends still need John's unit
and recorder.

## Design

- **Pages.** Home artwork at power-on ("MCM-16 / 16-Ch
  MIDI CONTROLLER MIXER", 16 faders drawn at the live volumes,
  "by JCB Designs", version in the footer). It stays until a button
  selects something else; keys and knobs never leave it.
  **GLO** always returns, even mid-play, without disturbing
  transport. **SEQ** = mixer page (again in time = tap tempo),
  **EDIT** = setup (again = mixer).
- **Mixer page.** 16 mini strips (volume bar + cap, M/S state,
  selected highlighted), big readout of the selected track
  (number, channel, VOLUME/PAN/FX1/FX2 plainly; pan center
  shows C, else L/R distance), master value always visible.
  Footer labels every control: SELECT = track 1-16 then MASTER,
  K1 VOLUME, K2 PAN (snaps to center when crossing), K3 FX 1,
  K4 FX 2 - each sends its CC immediately on the track's
  channel, two steps per detent - PRESET = scene 1-8 recall
  (sends all values), ALGO = tempo, LFO = mute, SEL = solo,
  ENV = SEND ALL, ARP = clear mute/solo, SAVE = store scene.
  Mute sends volume CC 0 and unmute restores the stored value
  (the volume knob still moves the stored value silently while
  muted); solo sends 0 to every non-solo track and clearing
  restores them. Only changed volumes go on the wire.
- **Master.** SELECT past track 16 lands on MASTER; K1 is the
  master volume, sent as the VOLUME CC number (CC7 by default)
  on the master channel (default 1, setup MASTER CHAN). LFO
  mutes the master; SEL explains there is no master solo.
- **Transport.** FX = STOP, PLAY = play/continue, REC = START,
  labeled on the home and mixer footers. Each sends the MIDI
  real-time byte (Stop FC / Continue FB / Start FA) plus the
  MMC command (Stop 01 / Play 02) as SysEx `F0 7F <id> 06 <cmd>
  F7`, device ID in setup (default 127 = all). While playing
  and CLOCK OUT is on, 24 PPQN clock goes out USB (fast path)
  and BLE, tempo 40-240 BPM via ALGO, setup TEMPO, or tap
  tempo (SEQ in time). In USB host mode clock/transport ride
  the normal queue to the hosted gear, as in the RT8.
- **Scenes.** 8 scenes (every track's four values + mute/solo
  + master). SAVE stores the live mixer into the current
  scene; PRESET on the mixer recalls (all 65 values sent,
  staggered a few per frame so no output queue overruns).
  Setup SCENE PICK chooses the scene SAVE will store into
  without recalling it. Default scene: volumes 100, pan
  center, FX 0.
- **Persistence.** The whole mixer - live strips, settings,
  all 8 scenes - is one 816-byte record (own CRC32 inside) in
  the settings store object at 0xFC000 (the platform's A/B
  sectors give torn-write fallback). Autosave is debounced
  800 ms and deferred while the clock is running, so a flash
  erase (~17 ms) can never stall the clock; SAVE stores to
  flash at once when stopped, or at the stop otherwise (the
  screen says so). **Warning:** installing MCM-16 replaces
  whatever firmware is on that unit (RT8 included) and shares
  its storage: the settings record lives where RT8 keeps its
  settings, so save RT8 songs with the RT8 loader first and
  keep the M-Flasher full backup as the way back. No companion
  loader: settings and scenes live on the unit only.
- **MIDI in.** FOLLOW IN (default on): incoming CCs matching a
  track's channel and a parameter's CC number move that strip
  and are never echoed (USB, BLE, USB host, TRS in - the round
  jack is input only, there is no TRS out). Everything else
  passes through (MIDI THRU, default on) to the other ports,
  never back where it came from, so no loops. Incoming
  clock/transport is ignored and never echoed: the MCM-16 is
  the boss. Panel keys play notes on the selected track's
  channel (OCT- / OCT+ shift).
- **Setup page (EDIT).** SELECT picks the row, PRESET changes
  it (K1 fine, ALGO tempo, K2-K4 still mix): VOLUME/PAN/FX1/FX2
  CC numbers (reassigning sends every track's value on the new
  CC), track channel for the selected track, master channel,
  MMC ID, clock on/off, tempo, follow-in, MIDI thru, Bluetooth
  on/off, BLE OTHER (find/connect the other FM-1 or gear,
  remembered and auto-reconnected, passkey shown), USB HOST
  on/off (the port hosts other USB-MIDI gear; no computer
  then, and the FM-1 supplies no VBUS, so a plain cable may
  work between battery units, else a powered adapter/hub for
  power only), scene pick, save scene, SEND ALL, reset mixer
  (live strips to defaults, scenes kept). On USB-host/BLE
  connect the whole mixer is sent so the gear starts in sync.
- **Words.** `words.tsv` screen-reader words, as the RT8 does.

## Controls

| Button | Job |
| --- | --- |
| GLO / HOME | The home picture, any time |
| SEQ | Mixer page; press again in time = tap tempo |
| EDIT | Setup page (again = mixer) |
| FX | STOP (MIDI Stop + MMC Stop, clock halts) |
| PLAY | PLAY / continue (MIDI Continue + MMC Play) |
| REC | START from the top (MIDI Start + MMC Play) |
| SAVE | Store the mixer into the current scene |
| ENV | SEND ALL (snapshot: 16 tracks + master) |
| ARP | Clear all mute/solo |
| LFO | Mute selected track (or master) |
| SEL | Solo selected track |
| OCT- / OCT+ | Panel keyboard octave |

Knobs on the mixer page: SELECT = track 1-16, then MASTER;
K1 = VOLUME, K2 = PAN, K3 = FX 1, K4 = FX 2;
PRESET = scene 1-8 recall; ALGO = tempo.
Knobs on setup: SELECT = row, PRESET = change, K1 = fine,
ALGO = tempo, K2-K4 = pan/FX1/FX2 of the selected track.

## Sizes (0.1.0 device build)

Image 172,080 B of a 581,564 B app slot; RAM .data+.bss
43,308 B of 98,304; pool 69,384 B of 344,064; RAM code
3,752 B of 32,768. `.fwsc` package 616,895 B, identity
FM-1_3400. Simulator render load 0.0% of real time (silence).
Hardware-unverified: built and simulator-tested only.

Licenses: app MIT, fm1-base/felucca-bsp MPL-2.0. Artwork
original, drawn in code. Author: John.
