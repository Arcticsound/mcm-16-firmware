// MCM-16 MIDI Controller Mixer - core logic (no page/DOM code here).
// by JCB Designs. Pure functions so they can be tested headless with node.
(function (root) {
  "use strict";
  var TYPES = ["volume", "pan", "fx1", "fx2"];
  var DEFAULT_CC = { volume: 7, pan: 10, fx1: 91, fx2: 93 };
  var MMC = { STOP: 0x01, PLAY: 0x02, DEFERRED_PLAY: 0x03 };

  function clamp(v, lo, hi) {
    v = Math.round(Number(v));
    if (!isFinite(v)) v = lo;
    return Math.max(lo, Math.min(hi, v));
  }
  function clamp127(v) { return clamp(v, 0, 127); }
  function clampChannel(v) { return clamp(v, 1, 16); }

  function defaultTrack(n) { // n is 1..16
    return { channel: clampChannel(n), volume: 100, pan: 64, fx1: 0, fx2: 0, mute: false, solo: false };
  }
  function defaultState() {
    var tracks = [];
    for (var i = 1; i <= 16; i++) tracks.push(defaultTrack(i));
    return {
      tracks: tracks,
      master: { value: 100, channel: 1 },
      assignments: { volume: 7, pan: 10, fx1: 91, fx2: 93 },
      mmcId: 127, bpm: 120, followIncoming: true, clockOn: false
    };
  }
  function defaultScenes() {
    var scenes = [];
    for (var i = 0; i < 8; i++) scenes.push({ name: "Scene " + (i + 1), state: null });
    scenes[0].state = snapshotOf(defaultState());
    scenes[0].name = "Start Here";
    return scenes;
  }
  // The part of the state a scene remembers (not device choices).
  function snapshotOf(state) {
    return JSON.parse(JSON.stringify({
      tracks: state.tracks, master: state.master,
      assignments: state.assignments, mmcId: state.mmcId, bpm: state.bpm
    }));
  }

  function ccMessage(channel, cc, value) {
    return [0xB0 | (clampChannel(channel) - 1), clamp127(cc), clamp127(value)];
  }
  function mmcMessage(deviceId, command) {
    return [0xF0, 0x7F, clamp127(deviceId), 0x06, command & 0x7F, 0xF7];
  }
  // Returns a list of MIDI messages (each a byte array).
  function transportMessages(action, deviceId) {
    if (action === "start") return [[0xFA], mmcMessage(deviceId, MMC.DEFERRED_PLAY)];
    if (action === "play") return [[0xFB], mmcMessage(deviceId, MMC.PLAY)];
    if (action === "stop") return [[0xFC], mmcMessage(deviceId, MMC.STOP)];
    return [];
  }
  function clockIntervalMs(bpm) {
    bpm = Math.max(20, Math.min(300, Number(bpm) || 120));
    return 60000 / (bpm * 24); // 24 clocks per quarter note
  }
  // timestamps: array of ms times, newest last. Returns BPM or null.
  function tapTempo(timestamps) {
    if (!timestamps || timestamps.length < 2) return null;
    var taps = timestamps.slice(-5), gaps = [];
    for (var i = 1; i < taps.length; i++) {
      var g = taps[i] - taps[i - 1];
      if (g > 200 && g < 3000) gaps.push(g);
    }
    if (!gaps.length) return null;
    var avg = gaps.reduce(function (a, b) { return a + b; }, 0) / gaps.length;
    return Math.round((60000 / avg) * 10) / 10;
  }
  function panLabel(v) {
    v = clamp127(v);
    if (v === 64) return "C";
    if (v < 64) return "L" + (64 - v);
    return "R" + (v - 64);
  }
  function anySolo(state) { return state.tracks.some(function (t) { return t.solo; }); }
  function effectiveVolume(state, track) {
    if (track.mute) return 0;
    if (anySolo(state) && !track.solo) return 0;
    return clamp127(track.volume);
  }
  function isAudible(state, track) { return effectiveVolume(state, track) > 0 || (!track.mute && !(anySolo(state) && !track.solo)); }

  function controlMessage(state, trackIndex, type) {
    var t = state.tracks[trackIndex];
    var value = type === "volume" ? effectiveVolume(state, t) : t[type];
    return ccMessage(t.channel, state.assignments[type], value);
  }
  function masterMessage(state) {
    return ccMessage(state.master.channel, state.assignments.volume, state.master.value);
  }
  function trackMessages(state, trackIndex) {
    return ["pan", "fx1", "fx2", "volume"].map(function (type) {
      return controlMessage(state, trackIndex, type);
    });
  }
  function volumeMessages(state) { // every track's effective volume (mute/solo changes)
    return state.tracks.map(function (_, i) { return controlMessage(state, i, "volume"); });
  }
  function snapshotMessages(state) { // SEND ALL: everything, master last
    var out = [];
    state.tracks.forEach(function (_, i) { out = out.concat(trackMessages(state, i)); });
    out.push(masterMessage(state));
    return out;
  }

  // Parse an incoming message. Returns {channel, cc, value} for CCs, else null.
  function parseCC(bytes) {
    if (!bytes || bytes.length < 3) return null;
    if ((bytes[0] & 0xF0) !== 0xB0) return null;
    return { channel: (bytes[0] & 0x0F) + 1, cc: bytes[1] & 0x7F, value: bytes[2] & 0x7F };
  }
  // LEARN: capture the CC number from an incoming message, or null.
  function learnCapture(bytes) {
    var p = parseCC(bytes);
    return p ? { cc: p.cc, channel: p.channel, value: p.value } : null;
  }
  // Apply an incoming CC to matching strips. Mutates state, returns the list
  // of {track, type, value} changes. Caller must NOT send these back out
  // (that is what stops the echo loop).
  function applyIncoming(state, bytes) {
    var p = parseCC(bytes);
    if (!p) return [];
    var changes = [];
    state.tracks.forEach(function (t, i) {
      if (t.channel !== p.channel) return;
      TYPES.forEach(function (type) {
        if (state.assignments[type] === p.cc) {
          t[type] = p.value;
          changes.push({ track: i, type: type, value: p.value });
        }
      });
    });
    return changes;
  }

  function cleanTrack(raw, n) {
    var t = defaultTrack(n);
    if (!raw || typeof raw !== "object") return t;
    t.channel = clampChannel(raw.channel == null ? n : raw.channel);
    t.volume = clamp127(raw.volume == null ? 100 : raw.volume);
    t.pan = clamp127(raw.pan == null ? 64 : raw.pan);
    t.fx1 = clamp127(raw.fx1 == null ? 0 : raw.fx1);
    t.fx2 = clamp127(raw.fx2 == null ? 0 : raw.fx2);
    t.mute = !!raw.mute; t.solo = !!raw.solo;
    return t;
  }
  function cleanState(raw) {
    var s = defaultState();
    if (!raw || typeof raw !== "object") return s;
    if (Array.isArray(raw.tracks))
      s.tracks = s.tracks.map(function (_, i) { return cleanTrack(raw.tracks[i], i + 1); });
    if (raw.master) {
      s.master.value = clamp127(raw.master.value == null ? 100 : raw.master.value);
      s.master.channel = clampChannel(raw.master.channel == null ? 1 : raw.master.channel);
    }
    if (raw.assignments) TYPES.forEach(function (type) {
      if (raw.assignments[type] != null) s.assignments[type] = clamp127(raw.assignments[type]);
    });
    if (raw.mmcId != null) s.mmcId = clamp127(raw.mmcId);
    if (raw.bpm != null) s.bpm = Math.max(20, Math.min(300, Number(raw.bpm) || 120));
    if (raw.followIncoming != null) s.followIncoming = !!raw.followIncoming;
    if (raw.clockOn != null) s.clockOn = !!raw.clockOn;
    return s;
  }
  function cleanScenes(raw) {
    var scenes = defaultScenes();
    if (!Array.isArray(raw)) return scenes;
    return scenes.map(function (fallback, i) {
      var r = raw[i];
      if (!r || typeof r !== "object") return fallback;
      return {
        name: String(r.name == null ? fallback.name : r.name).slice(0, 40),
        state: r.state ? snapshotOf(cleanState(r.state)) : null
      };
    });
  }
  function serializeScenes(scenes, state) {
    return JSON.stringify({
      format: "mcm-16", version: 1, app: "MCM-16 MIDI Controller Mixer", author: "JCB Designs",
      scenes: cleanScenes(scenes), current: state ? snapshotOf(state) : null
    }, null, 2);
  }
  function parseScenes(text) {
    var data = JSON.parse(text); // throws on bad JSON - caller shows plain words
    // "jcb-mm16" is the old name for this same mixer - its scene files still load.
    if (!data || (data.format !== "mcm-16" && data.format !== "jcb-mm16"))
      throw new Error("That file is not an MCM-16 scene file.");
    return { scenes: cleanScenes(data.scenes), current: data.current ? cleanState(data.current) : null };
  }

  var api = {
    TYPES: TYPES, DEFAULT_CC: DEFAULT_CC, MMC: MMC,
    clamp: clamp, clamp127: clamp127, clampChannel: clampChannel,
    defaultTrack: defaultTrack, defaultState: defaultState, defaultScenes: defaultScenes,
    snapshotOf: snapshotOf, ccMessage: ccMessage, mmcMessage: mmcMessage,
    transportMessages: transportMessages, clockIntervalMs: clockIntervalMs,
    tapTempo: tapTempo, panLabel: panLabel, anySolo: anySolo,
    effectiveVolume: effectiveVolume, isAudible: isAudible,
    controlMessage: controlMessage, masterMessage: masterMessage,
    trackMessages: trackMessages, volumeMessages: volumeMessages,
    snapshotMessages: snapshotMessages, parseCC: parseCC,
    learnCapture: learnCapture, applyIncoming: applyIncoming,
    cleanTrack: cleanTrack, cleanState: cleanState, cleanScenes: cleanScenes,
    serializeScenes: serializeScenes, parseScenes: parseScenes
  };
  root.MCM16Core = api;
  if (typeof module !== "undefined" && module.exports) module.exports = api;
})(typeof window !== "undefined" ? window : globalThis);
