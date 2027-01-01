# MCM-16

![MCM-16 home screen](docs/card.png)

**MCM-16 MIDI Controller Mixer** by **John (JCB Designs)** - a
strictly-MIDI 16-track mixer controller for the M-VAVE FM-1.
Version **0.1.0**. Package identity `FM-1_3400`.

Every track gets all four controls at once - volume, pan,
Effect 1 send and Effect 2 send - plus mute and solo, so
nothing has to be sacrificed. It makes no sound of its own;
it drives your mixer, recorder, synths or DAW over MIDI.

![Mixer page](docs/mixer.png)
![Setup page](docs/setup.png)

## What it does

- 16 tracks, each volume (CC7), pan (CC10), Effect 1 send
  (CC91), Effect 2 send (CC93), mute and solo. All four CC
  numbers can be reassigned in setup.
- Master volume, SEND ALL snapshot, 8 scenes.
- Transport: STOP / PLAY / START with MIDI clock (24 PPQN,
  tempo and tap tempo) and MMC.
- USB MIDI, USB host (drive other USB-MIDI gear with one
  cable) and Bluetooth MIDI.
- Incoming MIDI can move the strips (follow-in), with no echo.
- Home picture stays on at power-on; GLO brings it back any
  time without disturbing anything.

## Install on the FM-1 (buttons only)

**Back up first.** Installing MCM-16 replaces whatever
firmware is on that unit. Make a full backup with M-Flasher
(the .bin and its matching .json) and keep a second copy -
restoring it puts the unit back exactly as it was. If the
unit runs the JCB RT8, save your RT8 songs first.

1. Charge the unit; USB-C data cable straight into the
   computer, no hub.
2. In M-Flasher: DOWNLOAD MODE, then FLASH FIRMWARE,
   CHOOSE FILE, pick `mcm-16.fwsc` from the release,
   REVIEW & FLASH, then WRITE.
3. Never unplug while it is writing.

Works on both FM-1 flash chips (Puya P25Q80 and the newer
UC25HQ80).

## Controls

SELECT picks track 1-16, then MASTER. K1 VOLUME, K2 PAN,
K3 FX 1, K4 FX 2. LFO mute, SEL solo, PRESET scene recall,
ALGO tempo, ENV SEND ALL, SAVE store scene. Transport is
labeled on screen: FX = STOP, PLAY = play/continue,
REC = START. SEQ is the mixer page, EDIT is setup, GLO is
the home picture.

## Windows version

The release also carries a Windows 10 version: unzip,
double-click `MCM-16-for-Windows.html` in Chrome or Edge,
FIND MY MIDI, pick your gear. All 16 channel strips sit
side by side across the screen.

## Source and licenses

Firmware app code in `firmware/` (MIT, see `LICENSE`), built
on fm1-base / felucca-bsp (MPL-2.0, see
`LICENSE-MPL-2.0.txt`). Windows version source in `windows/`.
No sounds are included - this firmware makes no audio.
MCM-16 is independent custom firmware, not made or endorsed
by M-VAVE. Author: John, by JCB Designs.
