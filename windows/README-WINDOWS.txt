MCM-16 MIDI Controller Mixer, for Windows 10
by JCB Designs
===============================================

A 16-track MIDI mixer controller that runs on your Windows
computer. Every track gets volume, pan, an Effect 1 send and
an Effect 2 send, plus mute and solo - all at the same time,
nothing sacrificed. No installing, no Python, no terminal -
one page, buttons and faders only.

It is strictly a MIDI controller: it sends and receives MIDI
control messages only. It makes no sound of its own - your
gear (VS-2480, synths, drum machines) makes the sound.

START IT
--------
1. Unzip this packet somewhere easy, like your Desktop.
2. Double-click  MCM-16-for-Windows.html
   It should open in Chrome or Edge. If it opens in another
   browser, right-click the file, choose "Open with", and
   pick Chrome or Edge - MIDI only works in those two.

FIRST MIX IN ONE MINUTE
-----------------------
1. Plug your MIDI cable or gear into the computer and switch
   the gear on.
2. Click FIND MY MIDI and choose Allow if the browser asks.
3. Pick your gear by name in "MIDI out (to your gear)".
   If you also want knobs on the gear to move the screen,
   pick it in "MIDI in" too.
4. Press SEND ALL / SNAPSHOT. That sends every fader, pan
   and effect send at once, so your gear matches the screen.
5. Move a fader. The number under it is what was sent.

THE 16 TRACKS
-------------
All 16 strips sit side by side in one row, like a real
mixing desk. Widen the window (it is made for a wide
screen) and every track is in view at once; on a narrower
window the row scrolls sideways instead of wrapping.
Each strip is one track, numbered 1 to 16:
- VOLUME: the big up-and-down fader. 0 is silent, 127 is full.
  Tracks start at 100.
- PAN: left/right. L64 is hard left, C is center, R63 is hard
  right. Double-click it to jump back to center.
- FX 1 and FX 2 (the Effect 1 and Effect 2 sends): how
  much of that track goes to
  Effect 1 and Effect 2. They start at 0 (dry).
- MUTE: lights red, sends volume 0. Press again and the
  fader volume comes back.
- SOLO: lights yellow. Only soloed tracks are heard; the
  rest are sent volume 0. Turn every solo off and all tracks
  come back at their fader volumes.
- MIDI channel: track 1 sends on channel 1, track 2 on
  channel 2, and so on. Change it on the strip if your gear
  is set up differently.

Everything works with the mouse, with touch, or by clicking
a slider and using the arrow keys. The value of every control
is always shown as a number.

WHAT EACH CONTROL SENDS
-----------------------
Standard MIDI control numbers (CC), on the track's channel:
- Volume ........ CC 7
- Pan ........... CC 10
- Effect 1 send . CC 91
- Effect 2 send . CC 93
- Master volume . CC 7, on the master channel you pick
  (it starts on channel 1). The master is just one more
  volume message - label it in your head as "the channel
  my gear listens to for overall level".

If your gear wants different numbers, change them in
section 5 of the page, or teach it with LEARN: press LEARN,
click the kind of control (any volume, pan, FX 1 or FX 2),
then move that knob on your gear. The page copies its CC
number. BACK TO STANDARD NUMBERS undoes it.

ON THE VS-2480
--------------
The VS-2480's own MIDI mixer (its V.Fader side) gives you
volume and pan over MIDI, but Effect 1 and 2 sends mean
giving something else up. The MCM-16 sends all four at once,
per track, so nothing has to be sacrificed. Set each strip's
MIDI channel to match how your VS-2480 channels are set up,
press SEND ALL / SNAPSHOT, and mix. If a send does nothing,
check that effect's return is up on the VS-2480 itself and
that the track is routed to it there - the MCM-16 only sends
the knob movements, the VS-2480 still owns the effects.

FOLLOWING YOUR GEAR
-------------------
With "Follow knobs moved on my gear" ticked (it starts
ticked), moving a fader on the VS-2480 or a synth moves the
matching strip on screen. Received movements are never sent
back out, so there is no echo loop. Untick it if you want
the screen left alone - LEARN still works either way.

SCENES
------
Eight scene slots remember the whole mixer: every track,
the master, the CC numbers, tempo and MMC ID.
- Click a scene to bring it back - it sends everything, so
  your gear jumps to that mix.
- To store: turn SAVE MODE on, then click a slot. Turn it
  off again before recalling.
- Type a name under any scene ("Verse", "Chorus Verb"...).
- Scenes are kept in the browser automatically, even if you
  close the page. Scene 1 starts as "Start Here": volumes
  100, pans centered, effect sends at 0.
- EXPORT SCENES TO A FILE saves a .mcm16 file (in Downloads)
  as a backup or to carry to another computer.
  IMPORT SCENES FROM A FILE brings one back - older .mm16
  scene files from before the name change still import.

TRANSPORT AND CLOCK
-------------------
- STOP sends MIDI Stop plus MMC Stop.
- PLAY sends MIDI Continue plus MMC Play - your gear carries
  on from where it was.
- START sends MIDI Start plus MMC Deferred Play - back to
  the top, then play.
- Tick "Send MIDI clock while playing", set the tempo (or
  tap TAP TEMPO in time), and the page sends MIDI clock
  (24 ticks per beat) while PLAY or START is running.
  STOP stops the clock too.
- MMC device ID starts at 127, which talks to everything.
  Only change it if your gear is set to listen for one
  particular number. MMC needs the browser's SysEx
  permission - if you said no to that, the plain MIDI
  start/stop still goes out and the page tells you.

IF SOMETHING DOES NOT WORK
--------------------------
- Nothing moves on the gear: check the right name is picked
  in "MIDI out", the gear is on, and its MIDI in is the one
  your cable goes to. Then press SEND ALL / SNAPSHOT.
- No MIDI devices listed: plug the gear in first, switch it
  on, then click FIND MY MIDI again. Close other music
  programs that might be holding the MIDI port.
- The browser never asked permission, or you clicked Block:
  click the tune/lock icon at the left of the address bar,
  allow MIDI, reload the page, press FIND MY MIDI again.
- It opened in the wrong browser: MIDI needs Chrome or
  Edge. Right-click the file, "Open with", pick one of those.
- A fader moves the wrong track: that strip's MIDI channel
  does not match the gear. Fix the channel on the strip.
- Effect sends do nothing: see the VS-2480 note above -
  the effect return and routing live on the gear itself.
- Scenes vanished: they live in this browser on this
  computer. Use EXPORT to keep a file backup.

HONEST LIMITS
-------------
- Chrome or Edge only - that is where Web MIDI lives.
- One MIDI input and one MIDI output at a time, picked by
  name. Use a MIDI interface with several ports if you need
  to reach several machines at once, or daisy-chain with
  MIDI thru and separate channels.
- The master fader is one CC 7 on one channel, not a true
  audio master - what it controls depends on your gear.
- Mute and solo work by sending volume 0 and restoring the
  fader value; if you move a fader on the gear itself while
  a track is muted here, the two can disagree until you
  press SEND ALL / SNAPSHOT.
- MIDI clock from a browser page is steady enough for
  jamming and syncing delays, but it is not sample-accurate
  studio clock.
- This page was tested headless (message bytes, mute/solo,
  scenes, learn, clock math) but not yet on your PC or your
  VS-2480 - your first SEND ALL is the real test.

MCM-16 MIDI Controller Mixer for Windows 10, by JCB Designs.
Nothing is uploaded - everything stays on this computer.
