"use strict";

// Committed test vectors and pure-function goldens (C_PORT_PLAN.md, M0).
//
// Two things the C port consumes directly:
//
// 1. signing-vectors.json — deterministic key/message/MAC triples (a seeded PRNG,
//    so the file is stable) covering the SHA-256 block boundaries and the phone's
//    key sizes. A C HMAC-SHA256 must produce the same MACs. Also checked here
//    against node:crypto, so the vectors are known-correct, not just frozen.
// 2. pure-functions.json — geometry and formatting results for the graph, trend
//    arrow, loop ring, value text and latency buckets, none of which need a
//    screen or the event loop, and all of which a C port reimplements.
//
// Set UPDATE_GOLDENS=1 to refresh scripts/goldens/*.json.

const assert = require("node:assert/strict");
const crypto = require("node:crypto");
const { createFace, golden } = require("./luped-harness.cjs");

// Deterministic PRNG so the committed vectors never change on their own.
function mulberry32(seed) {
  let state = seed >>> 0;
  return () => {
    state = (state + 0x6d2b79f5) >>> 0;
    let t = state;
    t = Math.imul(t ^ (t >>> 15), t | 1);
    t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}
const randomHex = (rng, bytes) =>
  Array.from({ length: bytes }, () =>
    Math.floor(rng() * 256)
      .toString(16)
      .padStart(2, "0")
  ).join("");
const randomLatin1 = (rng, length) =>
  Array.from({ length }, () => String.fromCharCode(Math.floor(rng() * 256))).join("");

// ---- Signing vectors ----------------------------------------------------------

const api = createFace("luped");
const { bolusMac, hmacKey, hexBytes } = api.context;
assert.equal(typeof bolusMac, "function", "bolusMac must be a context global");
assert.equal(typeof hmacKey, "function", "hmacKey must be a context global");

const nodeHmac = (keyHex, message) =>
  crypto
    .createHmac("sha256", Buffer.from(keyHex, "hex"))
    .update(message, "latin1")
    .digest("hex")
    .slice(0, 32);

// The worked example from PROTOCOL.md, then lengths around SHA-256's 64-byte
// block (message 0, 55, 56, 63, 64, 65, 127, 128 bytes after the 64-byte pad) and
// the phone's key sizes.
const vectors = [];
const push = (keyHex, message) => {
  const mac = bolusMac(hmacKey(hexBytes(keyHex)), message);
  assert.equal(
    mac,
    nodeHmac(keyHex, message),
    `vector mismatch for key ${keyHex.length / 2} B, message ${message.length} B`
  );
  vectors.push({ keyHex, message, mac });
};

push("00".repeat(32), "v1|0123456789abcdef|1|1798000000|signedforcedbolus|0.1|1");
for (const keyBytes of [32, 16, 64, 100]) {
  for (const length of [0, 1, 54, 55, 56, 63, 64, 65, 118, 119, 120, 127, 128, 200]) {
    const rng = mulberry32(keyBytes * 1000 + length);
    push(randomHex(rng, keyBytes), randomLatin1(rng, length));
  }
}
// A canonical request as the remote builds it, with each absorption.
for (const absorption of ["", "fast", "medium", "slow"]) {
  const tail = absorption ? `|${absorption}` : "";
  push(
    "000102030405060708090a0b0c0d0e0f",
    `v1|0123456789abcdef|1|1798000000|signedbolus|1.5|30${tail}`
  );
}

golden("signing-vectors", vectors);

// ---- Pure functions -----------------------------------------------------------

const screen = createFace("luped", { now: 1700000000000 });
const { face } = screen;

// Graph domain: scales to the readings with a margin, floored/capped at the
// sensor range, at least two margins tall.
const domains = [];
for (const [units, readings] of [
  ["mg/dL", [142, 145, 140]],
  ["mg/dL", [40]],
  ["mg/dL", [400]],
  ["mg/dL", [30, 450]],
  ["mmol/L", [7.8, 7.9]],
  ["mmol/L", [2.0]],
  ["mmol/L", [25.0]],
]) {
  face.state.units = units;
  face.state.readings = readings;
  domains.push({ units, readings, domain: face.graphDomain() });
}

// graphPoint: y mapping with clamping, x even spacing, and the round-screen clamp.
const points = [];
{
  face.state.units = "mg/dL";
  const bounds = { x: 8, y: 138, width: 244, height: 85 };
  for (const [index, count, value, minimum, maximum] of [
    [0, 12, 142, 40, 400],
    [11, 12, 142, 40, 400],
    [5, 1, 142, 40, 400],
    [0, 12, 450, 40, 400],
    [0, 12, 20, 40, 400],
    [6, 12, 142, 2.2, 22.2],
  ]) {
    points.push({
      index,
      count,
      value,
      minimum,
      maximum,
      point: face.graphPoint(value, index, count, bounds, minimum, maximum),
    });
  }
}

// loopFreshness thresholds (LoopCompletionFreshness): fresh ≤ 6 min, aging ≤ 16,
// else stale; a missing lastLoop is stale. Ages are relative to the virtual clock
// the face sees (screen.clock.now), not the test runner's real time.
const freshness = [];
for (const ageMs of [0, 60000, 360000, 360001, 960000, 960001, null]) {
  face.state.lastLoop = ageMs == null ? null : screen.clock.now - ageMs;
  freshness.push({ ageMs, freshness: face.loopFreshness() });
}

// Value formatting: mmol/L to one decimal, mg/dL as sent, stale as ERR/--.
const formatting = [];
for (const [units, glucose, delta, stale] of [
  ["mg/dL", 142, -3, false],
  ["mg/dL", 142, 0, false],
  ["mg/dL", 142, 5, false],
  ["mmol/L", 7.8, 0.2, false],
  ["mmol/L", 7.85, -0.25, false],
  ["mg/dL", null, null, false],
  ["mg/dL", 142, -3, true],
]) {
  face.state.units = units;
  face.state.glucose = glucose;
  face.state.delta = delta;
  face.stale = stale;
  formatting.push({
    units,
    glucose,
    delta,
    stale,
    glucoseText: face.glucoseText(),
    deltaText: face.deltaText(),
  });
}

// resultText: signed/forced bolus and presets map to their labels.
const results = [];
for (const result of [
  "signedbolus:ok",
  "signedforcedbolus:refused",
  "carbs:ok",
  "mute:no key",
  "override:failed",
  "temptarget:ignored",
]) {
  face.result = result;
  results.push({ result, text: face.resultText() });
}

// Latency buckets: ≤250, 500, 1000, 2000, 5000, 10000, 20000 ms, else last.
const latency = [];
{
  const buckets = [0, 0, 0, 0, 0, 0, 0, 0];
  for (const elapsed of [1, 250, 251, 500, 1000, 2000, 5000, 10000, 20000, 20001]) {
    face.recordLatency(buckets, elapsed);
    latency.push({ elapsed, buckets: buckets.slice() });
  }
}

golden("pure-functions", { domains, points, freshness, formatting, results, latency });

console.log(
  `Luped vectors: ${vectors.length} signing vectors (checked against node:crypto), ` +
    `${domains.length + points.length + freshness.length + formatting.length + results.length + latency.length} pure-function cases`
);
