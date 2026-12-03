"use strict";

// Rendering parity goldens (C_PORT_PLAN.md, M0).
//
// Drives every watchface draw path (graph and full-screen modes, both screens,
// both unit systems, every trend arrow, every cover screen, footer and minute
// redraws) through the recording host in scripts/luped-harness.cjs and freezes
// the exact sequence of primitives. A plain-C port must reproduce these logs.
//
// Set UPDATE_GOLDENS=1 to refresh scripts/goldens/render-scenarios.json after an
// intended change; review the diff before committing it.

const assert = require("node:assert/strict");
const { createFace, golden } = require("./luped-harness.cjs");

const DIRECTIONS = [
  "DoubleDown",
  "SingleDown",
  "FortyFiveDown",
  "Flat",
  "FortyFiveUp",
  "SingleUp",
  "DoubleUp",
];

// A configured, connected watchface with a full set of data. `overrides` replace
// individual state fields; `faceOverrides` replace top-level face fields.
function configuredFace(variant, screen, overrides = {}, faceOverrides = {}) {
  const api = createFace(variant, { screen, now: 1700000000000 });
  Object.assign(api.face, {
    configurationKnown: true,
    isConnected: true,
    stale: false,
    result: null,
    findUntil: 0,
    hostChange: undefined,
    newProtocol: 0,
    ...faceOverrides,
  });
  Object.assign(api.face.state, {
    glucose: 142,
    delta: -3,
    direction: "SingleDown",
    readings: [150, 148, 147, 146, 145, 144, 143, 143, 142, 142, 142, 142],
    units: "mg/dL",
    low: 70,
    high: 180,
    updated: 1700000000000,
    configured: true,
    fullScreen: false,
    hostAlertState: 0,
    error: null,
    battery: 85,
    iob: 1.25,
    cob: 12,
    lastLoop: 1699999700000,
    closedLoop: 1,
    statusLine: null,
    ...overrides,
  });
  const buffer = api.log;
  api.capture = () => buffer.slice();
  return api;
}

const scenarios = [];
function record(name, api, draw) {
  api.log.length = 0;
  draw();
  scenarios.push({
    name,
    screen: api.render.round ? "gabbro" : "emery",
    log: api.capture(),
  });
}

// Graph mode and full screen, both screens, both unit systems.
for (const screen of ["emery", "gabbro"]) {
  for (const fullScreen of [false, true]) {
    for (const mmol of [false, true]) {
      const api = configuredFace(
        "luped",
        screen,
        mmol
          ? {
              glucose: 7.8,
              delta: 0.2,
              units: "mmol/L",
              readings: [6.8, 6.9, 7.1, 7.3, 7.4, 7.6, 7.7, 7.8],
            }
          : {}
      );
      api.face.state.fullScreen = fullScreen;
      record(
        `luped-${screen}-${fullScreen ? "full" : "graph"}-${mmol ? "mmol" : "mgdl"}`,
        api,
        () => api.face.drawNow()
      );
    }
  }
}

// Every trend arrow, in graph mode on both screens.
for (const direction of DIRECTIONS) {
  for (const screen of ["emery", "gabbro"]) {
    const api = configuredFace("luped", screen, { direction });
    record(`arrow-${direction}-${screen}`, api, () => api.face.drawNow());
  }
}

// Alert colours: low (1), urgent low (2), high (3), and negative while Watch
// Alarms is off (still coloured by absolute value).
for (const hostAlertState of [0, 1, 2, 3, 4, -2, -3]) {
  const api = configuredFace("luped", "emery", { hostAlertState });
  record(`alert-${hostAlertState}`, api, () => api.face.drawNow());
}

// Stale reading (ERR) and a bad response.
{
  const api = configuredFace("luped", "emery", {}, { stale: true });
  record("stale", api, () => api.face.drawNow());
}
{
  const api = configuredFace("luped", "emery", {
    glucose: null,
    delta: null,
    error: "Bad response",
  });
  record("error", api, () => api.face.drawNow());
}
{
  const api = configuredFace("luped", "emery", {
    glucose: null,
    delta: null,
    readings: [],
  });
  record("no-data", api, () => api.face.drawNow());
}

// An empty ERROR is falsy: the graph says "Waiting for CGM", as with none.
{
  const api = configuredFace("luped", "emery", {
    glucose: null,
    delta: null,
    readings: [],
    error: "",
  });
  record("error-empty", api, () => api.face.drawNow());
}

// Status strip variants: IOB/COB, a phone-formatted line with a tab, and none.
{
  const api = configuredFace("luped", "emery", { statusLine: "ISF\t3.0" });
  record("statusline-tab", api, () => api.face.drawNow());
}
{
  const api = configuredFace("luped", "emery", {
    iob: null,
    cob: null,
    lastLoop: null,
    closedLoop: null,
    statusLine: null,
  });
  record("loop-status-none", api, () => api.face.drawNow());
}

// Cover screens, by precedence.
{
  const api = configuredFace("luped", "emery", {}, { findUntil: 1700000060000 });
  record("find-my-pebble", api, () => api.face.drawNow());
}
{
  const api = configuredFace("luped", "emery", {}, { configurationKnown: false });
  record("connecting", api, () => api.face.drawNow());
}
{
  const api = configuredFace("luped", "emery", { configured: false });
  record("setup", api, () => api.face.drawNow());
}
{
  const api = configuredFace("luped", "emery", {}, { newProtocol: 2 });
  record("warning-protocol", api, () => api.face.drawNow());
}
{
  const api = configuredFace("luped", "emery", {}, { hostChange: ["Loop", "Trio"] });
  record("warning-app-changed", api, () => api.face.drawNow());
}

// Disconnected footer shows the Bluetooth indicator.
{
  const api = configuredFace("luped", "emery", {}, { isConnected: false });
  record("disconnected", api, () => api.face.drawNow());
}

// A request answer on screen (resultText), done and not done.
{
  const api = configuredFace(
    "luped",
    "emery",
    {},
    { result: "signedbolus:ok", resultUntil: 1700000060000 }
  );
  record("result-ok", api, () => api.face.drawNow());
}
{
  const api = configuredFace(
    "luped",
    "emery",
    {},
    { result: "carbs:refused:too soon", resultUntil: 1700000060000 }
  );
  record("result-refused", api, () => api.face.drawNow());
}

// Footers and minute redraws.
{
  const api = configuredFace("luped", "emery");
  api.face.drawNow();
  record("minute-redraw-emery", api, () =>
    api.face.drawMinuteNow(new Date(1700000060000))
  );
}
{
  const api = configuredFace("luped", "gabbro");
  api.face.drawNow();
  record("minute-redraw-gabbro-graph", api, () =>
    api.face.drawMinuteNow(new Date(1700000060000))
  );
}
{
  const api = configuredFace("luped", "gabbro", { fullScreen: true, battery: 85 });
  api.face.drawNow();
  record("minute-redraw-gabbro-full", api, () =>
    api.face.drawMinuteNow(new Date(1700000060000))
  );
}

// Luped Remote screens (the helper variant draws one whole screen at a time).
{
  const api = configuredFace(
    "lupedhelper",
    "emery",
    {},
    { view: "main", menuIndex: 0, secondsLeft: 60 }
  );
  record("helper-main", api, () => api.face.drawNow());
}
{
  const api = configuredFace(
    "lupedhelper",
    "gabbro",
    {},
    {
      view: "presets",
      presetPick: {
        items: [
          { kind: "override", presetID: "p1", name: "Exercise", running: false },
          { kind: "temptarget", presetID: "t1", name: "Temp: sleep", running: true },
          { kind: "override", end: true, name: "End preset" },
        ],
        index: 0,
      },
      secondsLeft: 60,
    }
  );
  record("helper-presets", api, () => api.face.drawNow());
}

// Compare with the committed goldens.
golden("render-scenarios", scenarios);
assert.ok(
  scenarios.length >= 40,
  `expected a broad scenario matrix, got ${scenarios.length}`
);

// A terse summary so a run shows what was covered.
const primitives = scenarios.reduce(
  (total, scenario) => total + scenario.log.length,
  0
);
console.log(
  `Luped render goldens: ${scenarios.length} scenarios (${primitives} primitives)`
);
