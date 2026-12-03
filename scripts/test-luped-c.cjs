"use strict";

// Parity of the plain-C port (variants/luped-c, C_PORT_IMPLEMENTATION.md) with
// the JavaScript watchface: builds tests/c/run_goldens.c against the C sources
// with the host's cc, runs every Luped render and protocol scenario, and
// compares the result with scripts/goldens/. Also runs the C module tests
// (SHA-256 vectors, number formatting, JSON parsing) when present.
// Skips (exit 0) when no C compiler is available, unless LUPED_REQUIRE_C=1.

const assert = require("node:assert/strict");
const { execFileSync, spawnSync } = require("node:child_process");
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");

const ROOT = path.resolve(__dirname, "..");
const SRC = path.join(ROOT, "variants/luped-c/src/c");
const TESTS = path.join(ROOT, "tests/c");
const CC = process.env.CC || "cc";

if (spawnSync(CC, ["--version"]).status !== 0) {
  if (process.env.LUPED_REQUIRE_C === "1") throw new Error(`no C compiler (${CC})`);
  console.log("Luped C port: skipped (no C compiler)");
  process.exit(0);
}

execFileSync(process.execPath, [path.join(__dirname, "gen-c-config.cjs"), "--check"], {
  stdio: "inherit",
});

const PORTABLE = [
  "face.c",
  "layout.c",
  "val.c",
  "strbuf.c",
  "jsnum.c",
  "jval.c",
  "sha256.c",
].map((file) => path.join(SRC, file));
const FLAGS = [
  "-std=c99",
  "-Wall",
  "-Wextra",
  "-Werror",
  "-O1",
  "-I",
  SRC,
  "-I",
  TESTS,
  "-I",
  path.join(TESTS, "pebble_stub"),
];
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "luped-c-"));

function build(name, sources) {
  const binary = path.join(tmp, name);
  execFileSync(CC, [...FLAGS, ...sources, "-lm", "-o", binary], { stdio: "inherit" });
  return binary;
}

// The module tests each read their fixtures relative to the repository root.
for (const [name, sources] of [
  ["test_sha256", ["sha256.c"]],
  ["test_jsnum", ["jsnum.c"]],
  ["test_jval", ["jval.c"]],
]) {
  const test = path.join(TESTS, `${name}.c`);
  if (!fs.existsSync(test)) continue;
  const binary = build(name, [...sources.map((file) => path.join(SRC, file)), test]);
  execFileSync(binary, { cwd: ROOT, stdio: ["ignore", "ignore", "inherit"] });
}

// The watch's display list and clip layers (ui_pebble.c) against a stub SDK.
{
  const binary = path.join(tmp, "test_ui_pebble");
  execFileSync(
    CC,
    [
      ...FLAGS,
      "-I",
      path.join(TESTS, "pebble_stub"),
      path.join(SRC, "ui_pebble.c"),
      path.join(TESTS, "pebble_stub", "pebble_stub.c"),
      path.join(TESTS, "test_ui_pebble.c"),
      "-o",
      binary,
    ],
    { stdio: "inherit" }
  );
  execFileSync(binary, { stdio: ["ignore", "ignore", "inherit"] });
}

// Every golden frame must fit the watch's display list twice over (a full and
// a minute draw can queue before one render pass), or it fails and retries.
{
  const source = fs.readFileSync(path.join(SRC, "ui_pebble.c"), "utf8");
  const limit = (name) => Number(source.match(new RegExp(`#define ${name} (\\d+)`))[1]);
  const drawing = new Set(["drawText", "drawLine", "drawCircle", "fillRectangle"]);
  let commands = 0;
  let text = 0;
  for (const scenario of JSON.parse(
    fs.readFileSync(path.join(__dirname, "goldens", "render-scenarios.json"), "utf8")
  )) {
    if (scenario.name.startsWith("helper-")) continue;
    const ops = scenario.log.filter((entry) => drawing.has(entry[0]));
    commands = Math.max(commands, ops.length);
    text = Math.max(
      text,
      ops
        .filter((entry) => entry[0] === "drawText")
        .reduce((total, entry) => total + Buffer.byteLength(entry[1]) + 1, 0)
    );
  }
  assert.ok(
    2 * commands <= limit("UI_COMMANDS"),
    `largest frame has ${commands} commands; UI_COMMANDS is ${limit("UI_COMMANDS")}`
  );
  assert.ok(
    2 * text <= limit("UI_TEXT_BYTES"),
    `largest frame has ${text} text bytes; UI_TEXT_BYTES is ${limit("UI_TEXT_BYTES")}`
  );
}

// The face with the watch's display list while a pop-up stops rendering.
execFileSync(
  build("test_face_covered", [
    ...PORTABLE.filter((file) => !file.endsWith("host.c")),
    path.join(SRC, "ui_pebble.c"),
    path.join(TESTS, "pebble_stub", "pebble_stub.c"),
    path.join(TESTS, "test_face_covered.c"),
  ]),
  { cwd: ROOT, stdio: ["ignore", "ignore", "inherit"] }
);

// The face's failure paths, against the recording host with injected failures.
execFileSync(
  build("test_face_failures", [
    ...PORTABLE,
    path.join(TESTS, "host.c"),
    path.join(TESTS, "test_face_failures.c"),
  ]),
  { cwd: ROOT, stdio: ["ignore", "ignore", "inherit"] }
);

const runner = build("run_goldens", [
  ...PORTABLE,
  path.join(TESTS, "host.c"),
  path.join(TESTS, "run_goldens.c"),
]);
const actual = JSON.parse(
  execFileSync(runner, { cwd: ROOT, maxBuffer: 64 * 1024 * 1024 }).toString()
);

const goldens = (name) =>
  JSON.parse(fs.readFileSync(path.join(__dirname, "goldens", `${name}.json`), "utf8"));
const expectedRender = goldens("render-scenarios").filter(
  (s) => !s.name.startsWith("helper-")
);
const expectedProtocol = goldens("protocol-scenarios").filter(
  (s) => s.variant === "luped"
);

function firstDifference(a, b) {
  for (let i = 0; i < Math.max(a.length, b.length); i++) {
    if (JSON.stringify(a[i]) !== JSON.stringify(b[i]))
      return `#${i}: C ${JSON.stringify(a[i])} vs JS ${JSON.stringify(b[i])}`;
  }
  return null;
}

const failures = [];
const byName = (list) => new Map(list.map((s) => [s.name, s]));
const renderC = byName(actual.render);
for (const expected of expectedRender) {
  const got = renderC.get(expected.name);
  if (!got) failures.push(`render ${expected.name}: missing`);
  else {
    const diff = firstDifference(got.log, expected.log);
    if (diff) failures.push(`render ${expected.name}: ${diff}`);
  }
}
const protocolC = byName(actual.protocol);
for (const expected of expectedProtocol) {
  const got = protocolC.get(expected.name);
  if (!got) failures.push(`protocol ${expected.name}: missing`);
  else {
    try {
      assert.deepStrictEqual(got.result, expected.result);
    } catch (_) {
      for (const key of Object.keys(expected.result)) {
        if (JSON.stringify(got.result[key]) !== JSON.stringify(expected.result[key]))
          failures.push(
            `protocol ${expected.name}.${key}: C ${JSON.stringify(got.result[key])} vs JS ${JSON.stringify(expected.result[key])}`
          );
      }
    }
  }
}
fs.rmSync(tmp, { recursive: true, force: true });
if (failures.length) {
  console.error(failures.slice(0, 40).join("\n"));
  throw new Error(
    `Luped C port: ${failures.length} scenario(s) differ from the goldens`
  );
}
console.log(
  `Luped C port matches the goldens: ${expectedRender.length} render, ${expectedProtocol.length} protocol scenarios`
);
