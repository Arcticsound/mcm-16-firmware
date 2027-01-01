// Headless tests for the MCM-16 core logic + shipped page checks.
// Run: node tests/test_core.js
"use strict";
const assert = require("assert");
const fs = require("fs");
const path = require("path");
const C = require("../src/core.js");
let passed = 0;
function test(name, fn) { fn(); passed++; console.log("ok -", name); }

// CC message building
test("ccMessage bytes + clamping", () => {
  assert.deepStrictEqual(C.ccMessage(1, 7, 100), [0xB0, 7, 100]);
  assert.deepStrictEqual(C.ccMessage(16, 91, 127), [0xBF, 91, 127]);
  assert.deepStrictEqual(C.ccMessage(99, 300, -5), [0xBF, 127, 0]);
  assert.deepStrictEqual(C.ccMessage(0, 10, 64), [0xB0, 10, 64]);
});
test("defaults: 16 tracks, ch n, vol 100, pan C, FX 0, CC 7/10/91/93", () => {
  const s = C.defaultState();
  assert.strictEqual(s.tracks.length, 16);
  s.tracks.forEach((t, i) => {
    assert.strictEqual(t.channel, i + 1);
    assert.deepStrictEqual([t.volume, t.pan, t.fx1, t.fx2, t.mute, t.solo], [100, 64, 0, 0, false, false]);
  });
  assert.deepStrictEqual(s.assignments, { volume: 7, pan: 10, fx1: 91, fx2: 93 });
  assert.deepStrictEqual(s.master, { value: 100, channel: 1 });
  assert.strictEqual(s.mmcId, 127);
});
test("control messages per type/channel", () => {
  const s = C.defaultState();
  s.tracks[2].fx1 = 55; s.tracks[2].fx2 = 66; s.tracks[2].pan = 20;
  assert.deepStrictEqual(C.controlMessage(s, 2, "fx1"), [0xB2, 91, 55]);
  assert.deepStrictEqual(C.controlMessage(s, 2, "fx2"), [0xB2, 93, 66]);
  assert.deepStrictEqual(C.controlMessage(s, 2, "pan"), [0xB2, 10, 20]);
  s.assignments.fx1 = 12;
  assert.deepStrictEqual(C.controlMessage(s, 2, "fx1"), [0xB2, 12, 55]);
});
test("mute sends 0, unmute restores fader value", () => {
  const s = C.defaultState();
  s.tracks[0].volume = 90; s.tracks[0].mute = true;
  assert.deepStrictEqual(C.controlMessage(s, 0, "volume"), [0xB0, 7, 0]);
  s.tracks[0].mute = false;
  assert.deepStrictEqual(C.controlMessage(s, 0, "volume"), [0xB0, 7, 90]);
});
test("solo mutes non-soloed, clearing restores; mute beats solo", () => {
  const s = C.defaultState();
  s.tracks[4].solo = true;
  const vols = C.volumeMessages(s);
  assert.strictEqual(vols[4][2], 100);
  vols.forEach((m, i) => { if (i !== 4) assert.strictEqual(m[2], 0); });
  s.tracks[4].mute = true;
  assert.strictEqual(C.effectiveVolume(s, s.tracks[4]), 0);
  s.tracks[4].mute = false; s.tracks[4].solo = false;
  C.volumeMessages(s).forEach((m) => assert.strictEqual(m[2], 100));
});
test("snapshot = 16*4 + master, master last on its channel", () => {
  const s = C.defaultState();
  s.master = { value: 80, channel: 5 };
  const msgs = C.snapshotMessages(s);
  assert.strictEqual(msgs.length, 65);
  assert.deepStrictEqual(msgs[64], [0xB4, 7, 80]);
  assert.ok(msgs.every((m) => m.length === 3 && (m[0] & 0xF0) === 0xB0));
});
test("MMC bytes + transport combos", () => {
  assert.deepStrictEqual(C.mmcMessage(127, C.MMC.PLAY), [0xF0, 0x7F, 127, 0x06, 0x02, 0xF7]);
  assert.deepStrictEqual(C.transportMessages("stop", 127), [[0xFC], [0xF0, 0x7F, 127, 6, 1, 0xF7]]);
  assert.deepStrictEqual(C.transportMessages("play", 16), [[0xFB], [0xF0, 0x7F, 16, 6, 2, 0xF7]]);
  assert.deepStrictEqual(C.transportMessages("start", 127), [[0xFA], [0xF0, 0x7F, 127, 6, 3, 0xF7]]);
  assert.deepStrictEqual(C.transportMessages("bogus", 127), []);
});
test("clock interval math (24 PPQN)", () => {
  assert.ok(Math.abs(C.clockIntervalMs(120) - 60000 / 2880) < 1e-9);
  assert.ok(Math.abs(C.clockIntervalMs(60) - 2 * C.clockIntervalMs(120)) < 1e-9);
  assert.strictEqual(C.clockIntervalMs(9999), C.clockIntervalMs(300));
});
test("tap tempo", () => {
  assert.strictEqual(C.tapTempo([0]), null);
  assert.strictEqual(C.tapTempo([0, 500, 1000, 1500]), 120);
  assert.strictEqual(C.tapTempo([0, 1000]), 60);
});
test("pan labels", () => {
  assert.strictEqual(C.panLabel(64), "C");
  assert.strictEqual(C.panLabel(0), "L64");
  assert.strictEqual(C.panLabel(127), "R63");
  assert.strictEqual(C.panLabel(32), "L32");
});
test("incoming CC updates matching strip only; no echo data returned as sends", () => {
  const s = C.defaultState();
  const changes = C.applyIncoming(s, [0xB2, 91, 77]); // ch3 FX1
  assert.deepStrictEqual(changes, [{ track: 2, type: "fx1", value: 77 }]);
  assert.strictEqual(s.tracks[2].fx1, 77);
  assert.deepStrictEqual(C.applyIncoming(s, [0x90, 60, 100]), []); // note on ignored
  assert.deepStrictEqual(C.applyIncoming(s, [0xB2, 99, 1]), []);   // unassigned CC ignored
  // remapped channel: track 1 moved to channel 5 hears channel 5, not 1
  s.tracks[0].channel = 5;
  assert.strictEqual(C.applyIncoming(s, [0xB4, 7, 33])[0].track, 0);
  assert.deepStrictEqual(C.applyIncoming(s, [0xB0, 7, 33]), []);
});
test("learn capture", () => {
  assert.deepStrictEqual(C.learnCapture([0xB9, 74, 10]), { cc: 74, channel: 10, value: 10 });
  assert.strictEqual(C.learnCapture([0xF8]), null);
  assert.strictEqual(C.learnCapture([0x90, 60, 90]), null);
});
test("scene serialize/parse round-trip", () => {
  const s = C.defaultState();
  s.tracks[7] = { channel: 9, volume: 44, pan: 100, fx1: 31, fx2: 62, mute: true, solo: false };
  s.assignments.fx2 = 20; s.master = { value: 70, channel: 3 }; s.bpm = 96; s.mmcId = 17;
  const scenes = C.defaultScenes();
  scenes[3] = { name: "Chorus Verb", state: C.snapshotOf(s) };
  const back = C.parseScenes(C.serializeScenes(scenes, s));
  assert.strictEqual(back.scenes.length, 8);
  assert.strictEqual(back.scenes[3].name, "Chorus Verb");
  assert.deepStrictEqual(back.scenes[3].state.tracks[7], s.tracks[7]);
  assert.strictEqual(back.scenes[3].state.assignments.fx2, 20);
  assert.deepStrictEqual(back.current.master, { value: 70, channel: 3 });
  assert.strictEqual(back.current.bpm, 96);
  assert.strictEqual(back.current.mmcId, 17);
  const written = JSON.parse(C.serializeScenes(scenes, s));
  assert.strictEqual(written.format, "mcm-16");
  assert.strictEqual(written.app, "MCM-16 MIDI Controller Mixer");
  assert.strictEqual(written.author, "JCB Designs");
});
test("scene files from before the rename still load", () => {
  const legacy = JSON.stringify({ format: "jcb-mm16", version: 1,
    scenes: C.defaultScenes(), current: null });
  assert.strictEqual(C.parseScenes(legacy).scenes.length, 8);
});
test("parse rejects foreign/broken files, cleans wild values", () => {
  assert.throws(() => C.parseScenes("{}"));
  assert.throws(() => C.parseScenes("not json"));
  const wild = C.cleanState({ tracks: [{ channel: 99, volume: 999, pan: -3 }], master: { value: "x", channel: 0 } });
  assert.strictEqual(wild.tracks.length, 16);
  assert.deepStrictEqual([wild.tracks[0].channel, wild.tracks[0].volume, wild.tracks[0].pan], [16, 127, 0]);
  assert.deepStrictEqual(wild.master, { value: 0, channel: 1 });
  assert.strictEqual(wild.tracks[15].channel, 16);
});
test("default scene 1 is the sensible start", () => {
  const scenes = C.defaultScenes();
  assert.strictEqual(scenes.length, 8);
  assert.ok(scenes[0].state);
  assert.strictEqual(scenes[0].state.tracks[0].volume, 100);
  assert.strictEqual(scenes[1].state, null);
});

// Shipped page checks
const dist = path.join(__dirname, "..", "dist", "MCM-16-for-Windows.html");
const html = fs.readFileSync(dist, "utf8");
test("shipped HTML is self-contained (no external resources)", () => {
  assert.ok(!/src\s*=\s*["']https?:/i.test(html), "external src");
  assert.ok(!/href\s*=\s*["']https?:/i.test(html), "external href");
  assert.ok(!/@import|url\(\s*https?:/i.test(html), "external css");
  assert.ok(!html.includes("__CORE__") && !html.includes("__APP__"));
});
test("shipped HTML has plain-words labels + JCB Designs credited", () => {
  ["MCM-16", "16-Ch MIDI CONTROLLER MIXER", "by JCB Designs", "FIND MY MIDI", "SEND ALL / SNAPSHOT", "STOP", "PLAY",
   "START (from the top)", "MASTER VOLUME", "SAVE MODE", "EXPORT SCENES", "IMPORT SCENES",
   "LEARN", "TAP TEMPO", "MIDI clock", "MMC device ID", "Follow knobs moved on my gear",
   "VOLUME", "PAN", "FX 1 SEND", "FX 2 SEND", "MUTE", "SOLO", "SCENE"]
    .forEach((label) => assert.ok(html.includes(label), "missing label: " + label));
  assert.ok(!html.includes("JCB MM-16"), "old product name still in page");
  assert.ok(!html.includes("MM-16"), "old product name still in page");
  assert.ok(!html.includes("by John"), "credit should read by JCB Designs");
});
test("subtitle is the same size as the title, under it", () => {
  assert.ok(html.includes("header h1{font-size:22px"), "title size");
  assert.ok(html.includes("header .subtitle{color:var(--yellow);font-weight:700;font-size:22px"), "subtitle same size");
  assert.ok(html.indexOf("<h1>MCM") < html.indexOf("16-Ch MIDI CONTROLLER MIXER"), "subtitle under title");
});
test("mixer is one row of 16 strips, sideways scroll when narrow", () => {
  assert.ok(html.includes("grid-template-columns:repeat(16,minmax(0,1fr))"), "16-column grid");
  assert.ok(html.includes("#mixerWrap{overflow-x:auto"), "sideways scroll wrapper");
  assert.ok(!/repeat\((8|4|2),1fr\)[^}]*#mixer|#mixer\{grid-template-columns:repeat\((8|4|2),/.test(html),
    "mixer must never wrap to fewer columns");
  const minWidth = Number(html.match(/#mixer\{[^}]*min-width:(\d+)px/)[1]);
  // At 1600px wide: main padding 12*2 + panel padding 12*2 + panel border 2 = 50px of chrome,
  // so the row fits without scrolling and each strip is (1600-50-15*6)/16 = 91px.
  assert.ok(minWidth <= 1600 - 50, "16 strips fit at 1600px without scrolling, min-width=" + minWidth);
  assert.ok((1600 - 50 - 15 * 6) / 16 >= 88, "strip width at 1600px stays usable");
});
test("every id the app looks up exists in the page", () => {
  const app = fs.readFileSync(path.join(__dirname, "..", "src", "app.js"), "utf8");
  const ids = new Set([...app.matchAll(/\$\("([A-Za-z0-9]+)"\)/g)].map((m) => m[1]));
  assert.ok(ids.size >= 20, "expected many ids, got " + ids.size);
  ids.forEach((id) => assert.ok(html.includes('id="' + id + '"'), "missing id in page: " + id));
});
test("both inline scripts parse", () => {
  const scripts = [...html.matchAll(/<script>([\s\S]*?)<\/script>/g)].map((m) => m[1]);
  assert.strictEqual(scripts.length, 2);
  scripts.forEach((s) => new Function(s)); // syntax check only
});

console.log("\n" + passed + " tests passed");
