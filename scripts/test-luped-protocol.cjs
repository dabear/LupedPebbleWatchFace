"use strict";

// Protocol and JSON-parsing parity goldens (C_PORT_PLAN.md, M0).
//
// Drives the phone link — DATA parsing (including malformed and edge-case JSON),
// CONFIGURED/ERROR/RESULT/COMMAND handling, host-change and protocol-version
// warnings, alert and stale transitions, and the outbound write queue — and
// freezes the resulting state, vibrations, native calls and writes. A plain-C
// port must reproduce these.
//
// Set UPDATE_GOLDENS=1 to refresh scripts/goldens/protocol-scenarios.json.

const assert = require("node:assert/strict");
const vm = require("node:vm");
const { createFace, golden } = require("./luped-harness.cjs");

const NOW = 1700000000000;

// [version, glucose, delta, trend, history, mmol, updated, fullScreen,
//  alert level, alert event, iob, cob, lastLoop, closedLoop, statusLine, host]
const DATA = (overrides = {}) => {
  const base = [
    1,
    142,
    -3,
    3,
    [],
    0,
    NOW,
    0,
    0,
    1,
    null,
    null,
    null,
    null,
    null,
    "Loop",
  ];
  for (const [index, value] of Object.entries(overrides)) base[Number(index)] = value;
  return JSON.stringify(base);
};

const STATE_KEYS = [
  "glucose",
  "delta",
  "direction",
  "units",
  "updated",
  "configured",
  "fullScreen",
  "hostAlertState",
  "error",
  "battery",
  "iob",
  "cob",
  "lastLoop",
  "closedLoop",
  "statusLine",
  "readings",
];
const FACE_KEYS = [
  "configurationKnown",
  "stale",
  "host",
  "hostChange",
  "newProtocol",
  "result",
  "isConnected",
  "speakerReportPending",
  "refreshPending",
  "view",
  "menuIndex",
];

const pick = (object, keys) =>
  Object.fromEntries(
    keys.map((key) => [key, object[key] === undefined ? null : object[key]])
  );

function snapshot(api) {
  const { face } = api;
  return {
    state: pick(face.state, STATE_KEYS),
    face: pick(face, FACE_KEYS),
    bolusAuth: face.bolusAuth
      ? { sid: face.bolusAuth.sid, seq: face.bolusAuth.seq }
      : null,
    vibes: api.vibes,
    nativeCalls: api.nativeCalls,
    exits: api.exits,
    writes: api.writes,
    writeCount: api.host.writeCount,
  };
}

// A started, connected watchface with a clean slate and a recorded render log.
function startedFace(variant, options = {}) {
  const api = createFace(variant, { now: NOW, ...options });
  api.start();
  api.reset();
  return api;
}

const scenarios = [];
function scenario(name, variant, run, options) {
  const api = startedFace(variant, options);
  const result = run(api) || snapshot(api);
  scenarios.push({ name, variant, result });
}

// ---- Luped: DATA parsing ------------------------------------------------------

scenario("data-full", "luped", (api) => {
  api.receive([
    [
      "DATA",
      DATA({
        4: [150, 148, 147, 146, 145, 144],
        10: 1.25,
        11: 12,
        12: NOW - 300000,
        13: 1,
        14: "ISF\t3.0",
      }),
    ],
  ]);
  return snapshot(api);
});

scenario("data-short", "luped", (api) => {
  // Hosts may send only the first 10 fields (PROTOCOL.md).
  api.receive([["DATA", JSON.stringify([1, 142, -3, 3, [], 0, NOW, 0, 0, 1])]]);
  return snapshot(api);
});

scenario("data-extra-fields", "luped", (api) => {
  api.receive([
    [
      "DATA",
      JSON.stringify([
        1,
        142,
        -3,
        3,
        [],
        0,
        NOW,
        0,
        0,
        1,
        null,
        null,
        null,
        null,
        null,
        "Loop",
        1,
        "future",
      ]),
    ],
  ]);
  return snapshot(api);
});

scenario("data-mmol", "luped", (api) => {
  api.receive([["DATA", DATA({ 1: 7.8, 2: 0.2, 5: 1 })]]);
  return snapshot(api);
});

scenario("data-null-iob-cob", "luped", (api) => {
  api.receive([["DATA", DATA({ 10: null, 11: null, 12: null, 13: null, 14: null })]]);
  return snapshot(api);
});

scenario("data-string-numbers", "luped", (api) => {
  // A host that sends numbers as JSON strings.
  api.receive([["DATA", DATA({ 1: "142", 2: "-3" })]]);
  return snapshot(api);
});

scenario("data-float-glucose", "luped", (api) => {
  api.receive([["DATA", DATA({ 1: 142.4, 2: -3.25 })]]);
  return snapshot(api);
});

scenario("data-missing-host", "luped", (api) => {
  api.receive([["DATA", JSON.stringify([1, 142, -3, 3, [], 0, NOW, 0, 0, 1])]]);
  return snapshot(api);
});

scenario("data-null-host", "luped", (api) => {
  api.receive([["DATA", DATA({ 15: null })]]);
  return snapshot(api);
});

// Direction indices 0..6 map to the seven arrows; an out-of-range index is Flat.
for (let index = 0; index <= 7; index += 1) {
  scenario(`direction-${index}`, "luped", (api) => {
    api.receive([["DATA", DATA({ 3: index })]]);
    return snapshot(api);
  });
}

// A one-element array names the same arrow (the lookup key is String([4]), "4").
scenario("direction-array", "luped", (api) => {
  api.receive([["DATA", DATA({ 3: [4] })]]);
  return snapshot(api);
});

// A long history (PROTOCOL.md allows 12; the C port keeps up to 64) parses.
scenario("data-64-readings", "luped", (api) => {
  const readings = Array.from({ length: 64 }, (_, i) => 100 + i);
  api.receive([["DATA", DATA({ 4: readings })]]);
  return snapshot(api);
});

// An empty ERROR is stored (and later drawn as "Waiting for CGM").
scenario("error-empty", "luped", (api) => {
  api.receive([["ERROR", ""]]);
  return snapshot(api);
});

scenario("data-empty-array", "luped", (api) => {
  api.receive([["DATA", "[]"]]);
  return snapshot(api);
});

scenario("data-null", "luped", (api) => {
  api.receive([["DATA", "null"]]);
  return snapshot(api);
});

scenario("data-malformed", "luped", (api) => {
  api.receive([["DATA", "{not json"]]);
  return snapshot(api);
});

scenario("data-truncated", "luped", (api) => {
  api.receive([["DATA", "[1, 142, -3"]]);
  return snapshot(api);
});

// ---- Luped: protocol version and host change ----------------------------------

scenario("version-2", "luped", (api) => {
  api.receive([["DATA", DATA({ 0: 2 })]]);
  return snapshot(api);
});

scenario("version-2-then-1", "luped", (api) => {
  api.receive([["DATA", DATA({ 0: 2 })]]);
  api.receive([["DATA", DATA({ 0: 1 })]]);
  return snapshot(api);
});

scenario("host-change", "luped", (api) => {
  api.receive([["DATA", DATA({ 15: "Loop" })]]);
  api.receive([["DATA", DATA({ 1: 90, 15: "Trio" })]]);
  return snapshot(api);
});

scenario("host-change-then-first-host-again", "luped", (api) => {
  api.receive([["DATA", DATA({ 15: "Loop" })]]);
  api.receive([["DATA", DATA({ 15: "Trio" })]]);
  api.receive([["DATA", DATA({ 1: 100, 15: "Loop" })]]);
  return snapshot(api);
});

scenario("host-unnamed-then-named", "luped", (api) => {
  api.receive([["DATA", DATA({ 15: null })]]);
  api.receive([["DATA", DATA({ 15: "Loop" })]]);
  return snapshot(api);
});

// ---- Luped: alerts and stale --------------------------------------------------

scenario("alert-first-no-buzz", "luped", (api) => {
  api.receive([["DATA", DATA({ 8: 3, 9: 10 })]]);
  return snapshot(api);
});

scenario("alert-changed-active", "luped", (api) => {
  api.receive([["DATA", DATA({ 8: 3, 9: 10 })]]);
  api.receive([["DATA", DATA({ 8: 3, 9: 11 })]]);
  return snapshot(api);
});

scenario("alert-changed-silent", "luped", (api) => {
  api.receive([["DATA", DATA({ 8: 0, 9: 10 })]]);
  api.receive([["DATA", DATA({ 8: 0, 9: 11 })]]);
  return snapshot(api);
});

scenario("alert-negative-event", "luped", (api) => {
  api.receive([["DATA", DATA({ 8: 1, 9: 10 })]]);
  api.receive([["DATA", DATA({ 8: 1, 9: -12 })]]);
  return snapshot(api);
});

scenario("alert-unchanged-event", "luped", (api) => {
  api.receive([["DATA", DATA({ 8: 3, 9: 10 })]]);
  api.receive([["DATA", DATA({ 8: 3, 9: 10 })]]);
  return snapshot(api);
});

scenario("stale-transition", "luped", (api) => {
  api.receive([["DATA", DATA({ 6: NOW - 16 * 60 * 1000 })]]);
  return snapshot(api);
});

scenario("stale-then-fresh", "luped", (api) => {
  api.receive([["DATA", DATA({ 6: NOW - 16 * 60 * 1000 })]]);
  api.receive([["DATA", DATA({ 6: NOW })]]);
  return snapshot(api);
});

// ---- Luped: other keys --------------------------------------------------------

scenario("configured-0", "luped", (api) => {
  api.receive([["CONFIGURED", 0]]);
  return snapshot(api);
});

scenario("error-key", "luped", (api) => {
  api.receive([["ERROR", "Sensor failed"]]);
  return snapshot(api);
});

scenario("result-ok", "luped", (api) => {
  api.receive([["RESULT", "signedbolus:ok"]]);
  return snapshot(api);
});

scenario("result-refused", "luped", (api) => {
  api.receive([["RESULT", "carbs:refused:too soon"]]);
  return snapshot(api);
});

scenario("command-findpebble", "luped", (api) => {
  api.receive([["COMMAND", "findpebble:60"]]);
  return snapshot(api);
});

scenario("command-auth", "luped", (api) => {
  api.receive([["COMMAND", "auth:v1:0123456789abcdef:" + "00".repeat(32)]]);
  return snapshot(api);
});

scenario("command-speaker", "luped", (api) => {
  api.receive([["COMMAND", "speaker"]]);
  return snapshot(api);
});

scenario("command-diagnostics", "luped", (api) => {
  api.receive([["COMMAND", "diagnostics"]]);
  return snapshot(api);
});

scenario("unknown-command-ignored", "luped", (api) => {
  api.receive([["COMMAND", "something-else"]]);
  return snapshot(api);
});

// Outbound queue precedence: a bolus command wins over a speaker report.
scenario("outbound-precedence", "luped", (api) => {
  api.receive([["COMMAND", "diagnostics"]]);
  api.face.bolusCommand = "mute:30@" + Math.floor(NOW / 1000);
  api.face.speakerReportPending = true;
  api.face.flushOutbound();
  return snapshot(api);
});

// A failed write keeps the request pending; onWritable retries it. No DATA has
// been received yet, so the Message is not reopened (see PROTOCOL.md).
scenario("write-failure-keeps-pending", "luped", (api) => {
  api.host.failNextWrites = 1;
  api.face.requestDataRefresh();
  return snapshot(api);
});

scenario("write-failure-then-writable-retries", "luped", (api) => {
  api.host.failNextWrites = 1;
  api.face.requestDataRefresh();
  api.onWritable();
  return snapshot(api);
});

// A failed write after a DATA arrived reopens the Message (at most every 30 s).
scenario("write-failure-reopens-message", "luped", (api) => {
  api.receive([["DATA", DATA()]]);
  api.host.failNextWrites = 1;
  api.face.requestDataRefresh();
  return snapshot(api);
});

// Connection events: onWritable means connected, onSuspend disconnected.
scenario("suspend-then-writable", "luped", (api) => {
  api.receive([["DATA", DATA()]]);
  api.onSuspend();
  api.onWritable();
  return snapshot(api);
});

scenario("connected-event", "luped", (api) => {
  api.fire("connected", { app: true });
  return snapshot(api);
});

// A minutechange while a warning screen shows buzzes; a normal minute does not.
scenario("minute-during-warning", "luped", (api) => {
  api.receive([
    ["CONFIGURED", 1],
    ["DATA", DATA()],
    ["DATA", DATA({ 0: 2 })],
  ]);
  api.reset();
  api.fire("minutechange", { date: new Date(NOW + 60000) });
  return snapshot(api);
});

scenario("minute-normal", "luped", (api) => {
  api.receive([
    ["CONFIGURED", 1],
    ["DATA", DATA()],
  ]);
  api.reset();
  api.fire("minutechange", { date: new Date(NOW + 60000) });
  return snapshot(api);
});

// ---- Luped Remote -------------------------------------------------------------

scenario("helper-recommend-ok", "lupedhelper", (api) => {
  api.receive([["DATA", DATA({ 15: "Loop", 16: 1 })]]);
  api.face.asking = { grams: 10, absorption: null, until: NOW + 6000 };
  api.face.view = "asking";
  api.reset();
  api.receive([["RECOMMEND", "10:ok:0.45:5"]]);
  return snapshot(api);
});

scenario("helper-recommend-refused", "lupedhelper", (api) => {
  api.receive([["DATA", DATA({ 15: "Loop", 16: 1 })]]);
  api.face.asking = { grams: 10, absorption: null, until: NOW + 6000 };
  api.face.view = "asking";
  api.reset();
  api.receive([["RECOMMEND", "10:refused:not allowed"]]);
  return snapshot(api);
});

scenario("helper-presets", "lupedhelper", (api) => {
  api.receive([["DATA", DATA({ 15: "Loop", 16: 1 })]]);
  api.face.presetAsking = { until: NOW + 6000 };
  api.face.view = "presetAsking";
  api.reset();
  api.receive([
    [
      "PRESETS",
      JSON.stringify([
        [
          ["p1", "Exercise", 0],
          ["p2", "Ill", 1],
        ],
        null,
      ]),
    ],
  ]);
  return snapshot(api);
});

scenario("helper-signed-bolus", "lupedhelper", (api) => {
  vm.runInContext(
    'SETTINGS.find((item) => item.id === "allowBolus").value = 1;',
    api.context
  );
  api.receive([["DATA", DATA({ 15: "Loop", 16: 1 })]]);
  api.receive([["COMMAND", "auth:v1:0123456789abcdef:" + "00".repeat(32)]]);
  api.face.confirmation = {
    action: "bolus",
    command: "signedbolus:1.5:30",
    lines: ["Bolus 1.5 U with", "30 g carbs?"],
  };
  api.reset();
  api.face.helperSend();
  return snapshot(api);
});

// Compare with the committed goldens.
golden("protocol-scenarios", scenarios);
assert.ok(
  scenarios.length >= 40,
  `expected broad protocol coverage, got ${scenarios.length}`
);

console.log(
  `Luped protocol goldens: ${scenarios.length} scenarios ` +
    `(${scenarios.filter((s) => s.result.vibes && s.result.vibes.length).length} with vibrations)`
);
