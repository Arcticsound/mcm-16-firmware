// MCM-16 MIDI Controller Mixer - page wiring. by JCB Designs.
(function () {
  "use strict";
  var C = window.MCM16Core;
  var $ = function (id) { return document.getElementById(id); };
  var STORE_KEY = "mcm-16-v1";
  var LEGACY_STORE_KEY = "jcb-mm16-v1"; // same mixer, old name: keep saved scenes/settings
  var LABELS = { volume: "VOLUME", pan: "PAN", fx1: "FX 1 SEND", fx2: "FX 2 SEND" };
  var SHORT_LABELS = { volume: "VOLUME", pan: "PAN", fx1: "FX 1", fx2: "FX 2" }; // fits a narrow strip

  var state = C.defaultState();
  var scenes = C.defaultScenes();
  var activeScene = -1, saveMode = false;
  var midiAccess = null, midiIn = null, midiOut = null, sysexOk = false;
  var playing = false, learnArmed = false, learnType = null;
  var taps = [], clockTimer = null, nextClockAt = 0;
  var stripEls = []; // per track: {root, sliders:{}, vals:{}, mute, solo, channel}

  function status(msg, warn) {
    var el = $("status");
    el.textContent = msg;
    el.className = warn ? "warn" : "";
  }
  function save() {
    try {
      localStorage.setItem(STORE_KEY, JSON.stringify({ state: C.snapshotOf(state),
        followIncoming: state.followIncoming, clockOn: state.clockOn, scenes: scenes }));
    } catch (e) { /* storage full/blocked: page still works */ }
  }
  function load() {
    try {
      var raw = localStorage.getItem(STORE_KEY) || localStorage.getItem(LEGACY_STORE_KEY);
      if (!raw) return;
      var data = JSON.parse(raw);
      state = C.cleanState(data.state);
      if (data.followIncoming != null) state.followIncoming = !!data.followIncoming;
      if (data.clockOn != null) state.clockOn = !!data.clockOn;
      scenes = C.cleanScenes(data.scenes);
    } catch (e) { /* start fresh */ }
  }

  // ---- sending -----------------------------------------------------------
  function send(bytes) {
    if (!midiOut) return false;
    try { midiOut.send(bytes); return true; }
    catch (e) { return false; } // e.g. SysEx not allowed: MMC silently skipped
  }
  function sendAll(messages) {
    if (!midiOut) {
      status("No MIDI output picked yet, so nothing was sent. Press FIND MY MIDI and pick your gear in \"MIDI out\". The strips still move so you can set up a scene.", true);
      return false;
    }
    messages.forEach(send);
    return true;
  }
  function sendControl(i, type) { if (midiOut) send(C.controlMessage(state, i, type)); }

  // ---- building the strips ----------------------------------------------
  function channelOptions(selected, short) {
    var html = "";
    for (var ch = 1; ch <= 16; ch++)
      html += '<option value="' + ch + '"' + (ch === selected ? " selected" : "") + ">" +
        (short ? "Ch " + ch : "Channel " + ch) + "</option>";
    return html;
  }
  function buildMixer() {
    var mixer = $("mixer");
    mixer.innerHTML = "";
    stripEls = [];
    state.tracks.forEach(function (t, i) {
      var root = document.createElement("div");
      root.className = "strip";
      root.innerHTML =
        "<h3>TRACK <span>" + (i + 1) + "</span></h3>" +
        '<div class="chRow"><span class="chCap">MIDI CH</span><select data-role="channel" aria-label="Track ' + (i + 1) +
          ' MIDI channel">' + channelOptions(t.channel, true) + "</select></div>" +
        ctlHtml(i, "fx2") + ctlHtml(i, "fx1") + ctlHtml(i, "pan") +
        '<div class="faderWrap" data-type="volume"><span class="cap">VOLUME</span>' +
        '<input class="vfader" type="range" min="0" max="127" step="1" data-role="volume" aria-label="Track ' +
          (i + 1) + ' volume">' +
        '<span class="val" data-val="volume"></span></div>' +
        '<div class="msRow"><button class="muteBtn" data-role="mute">MUTE</button>' +
        '<button class="soloBtn" data-role="solo">SOLO</button></div>';
      mixer.appendChild(root);
      var els = { root: root, sliders: {}, vals: {},
        channel: root.querySelector('[data-role="channel"]'),
        mute: root.querySelector('[data-role="mute"]'),
        solo: root.querySelector('[data-role="solo"]') };
      C.TYPES.forEach(function (type) {
        els.sliders[type] = root.querySelector('[data-role="' + type + '"]');
        els.vals[type] = root.querySelector('[data-val="' + type + '"]');
        els.sliders[type].addEventListener("input", function () {
          if (learnArmed) return; // the click handler below picks the type
          state.tracks[i][type] = C.clamp127(els.sliders[type].value);
          refreshStrip(i); sendControl(i, type); save();
        });
        els.sliders[type].addEventListener("dblclick", function () {
          if (type === "pan") state.tracks[i].pan = 64;
          else if (type === "volume") state.tracks[i].volume = 100;
          else state.tracks[i][type] = 0;
          refreshStrip(i); sendControl(i, type); save();
        });
      });
      // LEARN pick: click any control area while LEARN is armed.
      root.addEventListener("click", function (ev) {
        if (!learnArmed) return;
        var holder = ev.target.closest ? ev.target.closest("[data-type]") : null;
        if (!holder) return;
        ev.preventDefault(); ev.stopPropagation();
        learnType = holder.getAttribute("data-type");
        status("Learning " + LABELS[learnType] + ": now move that knob or fader on your gear. (Press LEARN again to cancel.)");
      }, true);
      els.channel.addEventListener("change", function () {
        state.tracks[i].channel = C.clampChannel(els.channel.value);
        save();
        if (sendAll(C.trackMessages(state, i)))
          status("Track " + (i + 1) + " now sends on MIDI channel " + state.tracks[i].channel + ", and its settings were sent there.");
      });
      els.mute.addEventListener("click", function () {
        state.tracks[i].mute = !state.tracks[i].mute;
        refreshAllStrips(); save();
        if (midiOut) C.volumeMessages(state).forEach(send);
        status("Track " + (i + 1) + (state.tracks[i].mute ? " muted (volume 0 sent)." : " unmuted (volume " + C.effectiveVolume(state, state.tracks[i]) + " sent)."));
      });
      els.solo.addEventListener("click", function () {
        state.tracks[i].solo = !state.tracks[i].solo;
        refreshAllStrips(); save();
        if (midiOut) C.volumeMessages(state).forEach(send);
        status(state.tracks[i].solo
          ? "Track " + (i + 1) + " soloed - the other tracks were sent volume 0."
          : (C.anySolo(state) ? "Track " + (i + 1) + " solo off." : "Solo cleared - every track is back at its fader volume."));
      });
      stripEls.push(els);
    });
    refreshAllStrips();
  }
  function ctlHtml(i, type) {
    var scale = type === "pan" ? '<div class="panScale"><span>L</span><b>C</b><span>R</span></div>' : "";
    return '<div class="ctl ' + type + '" data-type="' + type + '">' +
      '<div class="cap"><span>' + SHORT_LABELS[type] + '</span><span class="val" data-val="' + type + '"></span></div>' +
      '<input type="range" min="0" max="127" step="1" data-role="' + type +
      '" aria-label="Track ' + (i + 1) + " " + LABELS[type].toLowerCase() + '">' + scale + "</div>";
  }
  function refreshStrip(i) {
    var t = state.tracks[i], els = stripEls[i];
    if (!els) return;
    C.TYPES.forEach(function (type) {
      els.sliders[type].value = t[type];
      els.vals[type].textContent = type === "pan" ? C.panLabel(t.pan) : String(t[type]);
    });
    els.channel.value = String(t.channel);
    els.mute.className = "muteBtn" + (t.mute ? " on" : "");
    els.solo.className = "soloBtn" + (t.solo ? " on" : "");
    els.root.className = "strip" + (C.isAudible(state, t) ? "" : " dim") + (learnArmed ? " learnPick" : "");
  }
  function refreshAllStrips() { state.tracks.forEach(function (_, i) { refreshStrip(i); }); }

  // ---- master, assignments, scenes --------------------------------------
  function refreshMaster() {
    $("masterFader").value = state.master.value;
    $("masterVal").textContent = String(state.master.value);
    $("masterChannel").value = String(state.master.channel);
  }
  function buildAssignments() {
    var row = $("assignRow");
    row.innerHTML = "";
    C.TYPES.forEach(function (type) {
      var box = document.createElement("div");
      box.className = "assign";
      box.innerHTML = "<b>" + LABELS[type] + "</b><label>CC <input type=\"number\" min=\"0\" max=\"127\" value=\"" +
        state.assignments[type] + '" aria-label="' + LABELS[type] + ' CC number"></label>';
      box.querySelector("input").addEventListener("change", function (ev) {
        state.assignments[type] = C.clamp127(ev.target.value);
        ev.target.value = state.assignments[type];
        save();
        status(LABELS[type] + " now sends CC " + state.assignments[type] + " on every track. Press SEND ALL / SNAPSHOT to send the whole mixer with the new numbers.");
      });
      row.appendChild(box);
    });
  }
  function buildScenes() {
    var box = $("scenes");
    box.innerHTML = "";
    scenes.forEach(function (scene, i) {
      var el = document.createElement("div");
      el.className = "scene";
      el.innerHTML = '<button type="button">SCENE ' + (i + 1) + (scene.state ? "" : " (empty)") + "</button>" +
        '<input type="text" maxlength="40" aria-label="Scene ' + (i + 1) + ' name">';
      var btn = el.querySelector("button"), name = el.querySelector("input");
      name.value = scene.name;
      btn.className = (scene.state ? "filled" : "") + (i === activeScene ? " active" : "");
      btn.addEventListener("click", function () {
        if (saveMode) {
          scenes[i] = { name: name.value.trim() || ("Scene " + (i + 1)), state: C.snapshotOf(state) };
          activeScene = i; save(); buildScenes();
          status("Saved the whole mixer into Scene " + (i + 1) + " (\"" + scenes[i].name + "\"). Turn SAVE MODE off to bring scenes back.");
          return;
        }
        if (!scenes[i].state) {
          status("Scene " + (i + 1) + " is empty. Turn SAVE MODE on and click it to store the mixer there.", true);
          return;
        }
        applyState(C.cleanState(scenes[i].state));
        activeScene = i; buildScenes(); save();
        if (sendAll(C.snapshotMessages(state)))
          status("Scene " + (i + 1) + " (\"" + scenes[i].name + "\") recalled and sent to your gear.");
      });
      name.addEventListener("change", function () {
        scenes[i].name = name.value.trim() || ("Scene " + (i + 1));
        name.value = scenes[i].name; save();
      });
      box.appendChild(el);
    });
  }
  function applyState(next) {
    var follow = state.followIncoming, clock = state.clockOn;
    state = next; state.followIncoming = follow; state.clockOn = clock;
    refreshAllStrips(); refreshMaster(); buildAssignments();
    $("bpm").value = state.bpm; $("mmcId").value = state.mmcId;
  }

  // ---- MIDI devices ------------------------------------------------------
  function fillPicker(select, ports, emptyText) {
    var keep = select.value;
    select.innerHTML = "";
    if (!ports.length) {
      select.innerHTML = '<option value="">' + emptyText + "</option>";
      return;
    }
    ports.forEach(function (p) {
      var o = document.createElement("option");
      o.value = p.id; o.textContent = p.name || ("MIDI device " + p.id);
      select.appendChild(o);
    });
    if (ports.some(function (p) { return p.id === keep; })) select.value = keep;
  }
  function refreshDevices(firstTime) {
    if (!midiAccess) return;
    var ins = Array.from(midiAccess.inputs.values());
    var outs = Array.from(midiAccess.outputs.values());
    fillPicker($("midiIn"), ins, "No MIDI input found");
    fillPicker($("midiOut"), outs, "No MIDI output found");
    pickInput(); pickOutput();
    if (firstTime) {
      if (!outs.length)
        status("No MIDI output found. Plug your MIDI cable or gear into the computer, switch the gear on, then press FIND MY MIDI again. Close other music programs that might be holding the MIDI port.", true);
      else
        status("Found your MIDI. Sending to \"" + (midiOut.name || "your gear") + "\"" +
          (midiIn ? ", listening to \"" + (midiIn.name || "your gear") + "\"" : ", no MIDI input found (that is fine - sending still works)") +
          ". Move a fader and watch your gear. Wrong device? Pick another name above.");
    }
  }
  function pickInput() {
    if (midiIn) midiIn.onmidimessage = null;
    midiIn = midiAccess && midiAccess.inputs.get($("midiIn").value) || null;
    if (midiIn) midiIn.onmidimessage = onMidiIn;
  }
  function pickOutput() {
    midiOut = midiAccess && midiAccess.outputs.get($("midiOut").value) || null;
  }
  function onMidiIn(ev) {
    var bytes = Array.from(ev.data);
    if (learnArmed && learnType) {
      var hit = C.learnCapture(bytes);
      if (hit) {
        state.assignments[learnType] = hit.cc;
        status("Learned it: " + LABELS[learnType] + " is now CC " + hit.cc +
          " (heard on MIDI channel " + hit.channel + "). Press SEND ALL / SNAPSHOT to send the whole mixer with the new number.");
        learnArmed = false; learnType = null;
        $("learnBtn").className = "big"; $("learnBtn").textContent = "LEARN";
        buildAssignments(); refreshAllStrips(); save();
      }
      return;
    }
    if (!state.followIncoming) return;
    // Update the strips only - never send received values back (no echo loop).
    C.applyIncoming(state, bytes).forEach(function (ch) { refreshStrip(ch.track); });
  }
  function findMidi() {
    if (!navigator.requestMIDIAccess) {
      status("This browser cannot do MIDI. Please open this page in Chrome or Edge - right-click the file, choose \"Open with\", and pick Chrome or Edge.", true);
      return;
    }
    status("Looking for your MIDI gear... if the browser asks permission, choose Allow.");
    navigator.requestMIDIAccess({ sysex: true }).then(function (access) {
      midiAccess = access; sysexOk = true; wireAccess(); refreshDevices(true);
    }).catch(function () {
      // SysEx refused: plain MIDI still works, only MMC transport is lost.
      navigator.requestMIDIAccess().then(function (access) {
        midiAccess = access; sysexOk = false; wireAccess(); refreshDevices(true);
        status("MIDI is working, but SysEx was not allowed, so the MMC part of STOP / PLAY / START cannot be sent (the plain MIDI start/stop still goes out). To allow it, reload the page, press FIND MY MIDI, and choose Allow.", true);
      }).catch(function () {
        status("MIDI permission was not allowed. Press FIND MY MIDI again and choose Allow when the browser asks. If no question appears, click the tune/lock icon at the left of the address bar and allow MIDI there.", true);
      });
    });
  }
  function wireAccess() {
    midiAccess.onstatechange = function () { refreshDevices(false); };
  }

  // ---- transport and clock ----------------------------------------------
  function setPlaying(on, label) {
    playing = on;
    $("playBtn").className = "big" + (on && label === "play" ? " on" : "");
    $("startBtn").className = "big" + (on && label === "start" ? " on" : "");
    restartClock();
  }
  function transport(action) {
    var messages = C.transportMessages(action, state.mmcId);
    var sent = sendAll(messages);
    if (action === "stop") setPlaying(false);
    else setPlaying(true, action);
    if (sent) {
      var words = { stop: "STOP sent (MIDI Stop + MMC Stop).",
        play: "PLAY sent (MIDI Continue + MMC Play) - your gear carries on from where it was.",
        start: "START sent (MIDI Start + MMC Deferred Play) - your gear goes back to the top and plays." };
      status(words[action] + (state.clockOn && action !== "stop" ? " MIDI clock is running at " + state.bpm + " BPM." : ""));
    }
  }
  function restartClock() {
    if (clockTimer) { clearTimeout(clockTimer); clockTimer = null; }
    if (!playing || !state.clockOn) return;
    nextClockAt = performance.now();
    var tick = function () {
      if (!playing || !state.clockOn) return;
      send([0xF8]);
      nextClockAt += C.clockIntervalMs(state.bpm);
      clockTimer = setTimeout(tick, Math.max(0, nextClockAt - performance.now()));
    };
    tick();
  }

  // ---- wire everything ----------------------------------------------------
  function init() {
    load();
    $("masterChannel").innerHTML = channelOptions(state.master.channel);
    buildMixer(); refreshMaster(); buildAssignments(); buildScenes();
    $("followIncoming").checked = state.followIncoming;
    $("clockOn").checked = state.clockOn;
    $("bpm").value = state.bpm; $("mmcId").value = state.mmcId;

    $("midiBtn").addEventListener("click", findMidi);
    $("midiIn").addEventListener("change", function () {
      pickInput();
      status(midiIn ? "Listening to \"" + (midiIn.name || "your gear") + "\" - knobs you move there will move the strips."
                    : "No MIDI input picked. Sending still works.", !midiIn);
    });
    $("midiOut").addEventListener("change", function () {
      pickOutput();
      status(midiOut ? "Now sending to \"" + (midiOut.name || "your gear") + "\". Press SEND ALL / SNAPSHOT to match it to the screen."
                     : "No MIDI output picked, so nothing will be sent.", !midiOut);
    });
    $("followIncoming").addEventListener("change", function (ev) {
      state.followIncoming = ev.target.checked; save();
      status(state.followIncoming ? "Following your gear: incoming knobs will move the strips."
                                  : "Not following your gear: incoming knobs are ignored (LEARN still works).");
    });

    $("stopBtn").addEventListener("click", function () { transport("stop"); });
    $("playBtn").addEventListener("click", function () { transport("play"); });
    $("startBtn").addEventListener("click", function () { transport("start"); });
    $("sendAllBtn").addEventListener("click", function () {
      if (sendAll(C.snapshotMessages(state)))
        status("Sent everything: all 16 tracks (volume, pan, FX 1, FX 2) and the master. Your gear now matches the screen.");
    });
    $("clockOn").addEventListener("change", function (ev) {
      state.clockOn = ev.target.checked; save(); restartClock();
      status(state.clockOn
        ? (playing ? "MIDI clock on, running at " + state.bpm + " BPM." : "MIDI clock on - it starts when you press PLAY or START.")
        : "MIDI clock off.");
    });
    $("bpm").addEventListener("change", function (ev) {
      state.bpm = Math.max(20, Math.min(300, Number(ev.target.value) || 120));
      ev.target.value = state.bpm; save();
      if (playing && state.clockOn) restartClock();
    });
    $("tapBtn").addEventListener("click", function () {
      var now = performance.now();
      if (taps.length && now - taps[taps.length - 1] > 3000) taps = [];
      taps.push(now);
      var bpm = C.tapTempo(taps);
      if (bpm) {
        state.bpm = Math.max(20, Math.min(300, bpm));
        $("bpm").value = state.bpm; save();
        if (playing && state.clockOn) restartClock();
        status("Tap tempo: " + state.bpm + " BPM. Keep tapping to fine-tune it.");
      } else status("Tap TAP TEMPO in time with the music - a few taps and the tempo is set.");
    });
    $("mmcId").addEventListener("change", function (ev) {
      state.mmcId = C.clamp127(ev.target.value); ev.target.value = state.mmcId; save();
      status("MMC device ID is now " + state.mmcId + (state.mmcId === 127 ? " (talks to everything)." : "."));
    });
    $("masterFader").addEventListener("input", function (ev) {
      state.master.value = C.clamp127(ev.target.value); refreshMaster(); save();
      if (midiOut) send(C.masterMessage(state));
    });
    $("masterChannel").addEventListener("change", function (ev) {
      state.master.channel = C.clampChannel(ev.target.value); save();
      if (midiOut) send(C.masterMessage(state));
      status("Master volume now sends CC " + state.assignments.volume + " on MIDI channel " + state.master.channel + ".");
    });

    $("saveModeBtn").addEventListener("click", function () {
      saveMode = !saveMode;
      $("saveModeBtn").textContent = "SAVE MODE: " + (saveMode ? "ON - click a scene to store" : "OFF");
      $("saveModeBtn").className = "big" + (saveMode ? " on" : "");
      status(saveMode ? "SAVE MODE is on: click a scene slot to store the whole mixer into it."
                      : "SAVE MODE off: clicking a scene brings it back and sends it.");
    });
    $("exportBtn").addEventListener("click", function () {
      var blob = new Blob([C.serializeScenes(scenes, state)], { type: "application/json" });
      var a = document.createElement("a");
      a.href = URL.createObjectURL(blob);
      a.download = "mcm-16-scenes.mcm16";
      document.body.appendChild(a); a.click(); a.remove();
      setTimeout(function () { URL.revokeObjectURL(a.href); }, 2000);
      status("Exported your 8 scenes to mcm-16-scenes.mcm16 in your Downloads folder. Keep it with your song files.");
    });
    $("importBtn").addEventListener("click", function () { $("importFile").click(); });
    $("importFile").addEventListener("change", function (ev) {
      var file = ev.target.files[0];
      ev.target.value = "";
      if (!file) return;
      file.text().then(function (text) {
        try {
          var data = C.parseScenes(text);
          scenes = data.scenes; activeScene = -1;
          if (data.current) applyState(data.current);
          buildScenes(); save();
          status("Imported the scenes from \"" + file.name + "\". Click a scene to bring it back, or press SEND ALL / SNAPSHOT to send the mixer as shown.");
        } catch (e) {
          status("That file could not be read as MCM-16 scenes. Pick a .mcm16 file made with EXPORT SCENES (older .mm16 files work too).", true);
        }
      }).catch(function () { status("That file could not be opened. Try IMPORT again.", true); });
    });

    $("learnBtn").addEventListener("click", function () {
      learnArmed = !learnArmed; learnType = null;
      $("learnBtn").className = "big" + (learnArmed ? " on" : "");
      $("learnBtn").textContent = learnArmed ? "LEARN: CLICK A CONTROL" : "LEARN";
      refreshAllStrips();
      status(learnArmed
        ? "LEARN is on: click any volume, pan, FX 1 or FX 2 control on a strip, then move that knob on your gear." +
          (midiIn ? "" : " (No MIDI input picked yet - press FIND MY MIDI first so the page can hear your gear.)")
        : "LEARN cancelled. Nothing was changed.");
    });
    $("resetCcBtn").addEventListener("click", function () {
      state.assignments = { volume: 7, pan: 10, fx1: 91, fx2: 93 };
      buildAssignments(); save();
      status("Back to the standard numbers: volume CC 7, pan CC 10, FX 1 CC 91, FX 2 CC 93. Press SEND ALL / SNAPSHOT to send the mixer with them.");
    });
  }
  if (document.readyState === "loading") document.addEventListener("DOMContentLoaded", init);
  else init();
})();
