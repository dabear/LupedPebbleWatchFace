# Luped → plain C: implementation plan (agent handoff)

This is an execution plan for porting the Luped CGM watchface and Luped Remote
watchapp from Alloy embedded JavaScript to plain C, with **identical rendering,
alarms and behaviour**. It is written to be executed by an agent with no prior
context. Read `C_PORT_PLAN.md` for the feasibility analysis behind it;
this file is the "do this next" companion.

Status legend: **[x] done**, **[~] watchface done, remote to do**, **[ ] todo**.

## Status (2026-12-03)

The **Luped watchface** is ported (`variants/luped-c`); **Luped Remote (M7) is
not** and stays JavaScript. What exists and how it was checked:

- `variants/luped-c/src/c/`: `face.c` (state, messaging, scheduler, alarms,
  diagnostics), `layout.c` (every draw path), `val.c` (owned JS values with
  `Number()`/`String()`/`===`/truthiness), `jval.c` (strict `JSON.parse`),
  `jsnum.c` (exact `toFixed`, `String(number)`, `Number(string)`), `sha256.c`,
  `strbuf.c`; watch-only `pebble_main.c` and `ui_pebble.c`. `config.h` is
  generated from `variants/luped/watchface-config.json` by
  `scripts/gen-c-config.cjs`.
- `npm test` runs `scripts/test-luped-c.cjs`: it builds `tests/c/run_goldens.c`
  with the host `cc` and requires all 45 Luped render and 50 Luped protocol
  goldens to match exactly (helper scenarios are M7), plus the SHA-256 vector
  test. A deliberate 1 px change fails it.
- Emulator (fixture data injected the same way in both builds): Pebble Round 2
  graph and Large Glucose are pixel-identical to the JavaScript build; Pebble
  Time 2 differs only in the clock and loop age, which ticked between the two
  screenshots. Minute redraws (Time 2 footer, Round 2 strip with the ring
  redrawn clipped to it) leave no artifacts.
- Memory: 51.5 KB app heap free at runtime on both platforms (JavaScript build:
  ~28.7 KB); app image well under the 64 KB virtual-size cap.
- Battery, first measurement (2026-12-06, Pebble Time 2, build `0eea88e`
  with Loop): about 4 % per day, against 12.5–14 % per day for the JavaScript
  build (7–8 days per charge), so about 25 days if it holds. One day only:
  confirm over a full charge cycle (down to ~20 %), as the percentage isn't
  linear and phone traffic varies by day.
- Not yet done: M7 (remote), the full-cycle battery confirmation, a real
  phone link with Loop/Trio (the native `app_message` path, including the 15025
  handshake, is untested against elbbepTransport), the pixel-budget table, and
  the release script's native path.

Deviations from the plan, and why:

- No stub `pebble.h`: the portable modules call `ui.h` and `platform.h`, which
  `tests/c/host.c` implements by recording (same coverage, less to fake).
- Poco draws immediately, clipped to `begin()`, into a framebuffer that keeps
  everything else. The port records each `begin()…end()` as a display list and
  replays it in one of eight child layers whose frame is the transaction's
  rectangle (the clip); the window has no background fill, so untouched pixels
  persist as under Poco.
- `fonts_get_font_cap_offset` is not in the SDK. PebbleOS computes it as
  `max_height * 22 / 100`; the port takes `max_height` as a one-line
  `graphics_text_layout_get_content_size` height. The pixel-identical Round 2
  screenshots confirm it for the fonts on screen there.
- Review follow-ups (2026-12-03): `plat_msg_reopen` re-opens the write gate
  (writable once the phone has spoken and its session is up), so a lost
  sent/failed callback blocks writes for at most 30 s; transactions are
  clipped to the screen and empty ones dropped, so none stays pending and
  stalls the layer pool; an overflowing frame is logged and rolled back.
  `tests/c/test_ui_pebble.c` runs `ui_pebble.c` against a stub SDK
  (`tests/c/pebble_stub/pebble.h`), and `npm test` checks that the largest
  golden frame (101 commands) fits the display list twice. `pebble_main.c`
  is still covered only by the emulator.
- Audit follow-ups (2026-12-03, independent read-only audit):
  - Writes now follow the phone app's own session (Loop's or Trio's, the SDK's
    PebbleKit connection), not the Pebble app's: a JS-free face's messages
    travel only there (PebbleOS `comm_session_get_current_app_session`). Its
    connect and disconnect events make the link writable or suspend it, so
    requests stay pending while it is down.
  - `plat_msg_write` checks the size against the outbox before
    `app_message_outbox_begin` (a failed dictionary write would leave the
    outbox begun for good) and checks `app_message_outbox_send`.
  - A `begin()` full frame supersedes queued frames not yet drawn, so bursts
    (resize animation, launch) can't overflow the layer pool.
  - An empty or numeric-0 `ERROR` draws "Waiting for CGM" as in JS; strings are
    cut on UTF-8 boundaries; a one-element trend array names its arrow;
    `toFixed` above 2^53 prints exact digits; no undefined casts at the ends
    of the double range. New goldens: `error-empty` (render and protocol),
    `direction-array`.
  - `time_ms` can step back within a second on the watch (its millisecond part
    isn't in step with its seconds), which drew "1m" for a 120 s old loop:
    `plat_now_ms` no longer goes backwards by less than a second.
  - Emulator A/B after these: graph and Large Glucose on both platforms are
    pixel-identical to JS (one Time 2 pair differed only in the footer clock,
    which ticked between shots).
- Second review round (code-review at medium effort, plus a Haiku review):
  - `read_data` used about 2.9 KB of the 4 KB app stack: its large locals are
    now static (`-fstack-usage`: 2,936 → 544 bytes), and so are `graph`'s
    points.
  - The JSON node pool, parser scratch and diagnostics text moved to the heap,
    allocated once, to keep the image at 52 KB of the 64 KB cap. The pool
    takes DATA with a 64-reading history (new golden `data-64-readings`).
  - The Pebble app reconnecting re-checks writability.
  - A failed transaction rolls back its text bytes, and a failed minute patch
    stops the redraw before later patches and cached widths.
  - Two smaller fixes: `outbox_send` failures are logged and close the gate,
    and `Number([null])` / `String([null])` match JS.
  - Emulator after these: three of four comparisons are pixel-identical. The
    fourth differs in clock and loop age, which ticked between shots; there
    the JS build showed "1m" for a 2-minute-old loop, so Alloy has the same
    clock quirk.
  - Rejected: `event.date` for minute time (Alloy's tick also uses the
    handler's `new Date()`), and the layer-bounds sign (confirmed by the
    emulator and `test_ui_pebble`).
  - Known limits: readings beyond 64 are dropped (PROTOCOL.md allows 12), and
    strings compare and keep their first 63 bytes.
- Third review round:
  - While a pop-up covers the face, PebbleOS doesn't render the window
    (`window_render` returns when `!on_screen`), so frames queued until the
    display list overflowed and an old glucose could come back when the
    pop-up closed. Undrawn frames are now dropped and the face repaints fully
    (`test_face_covered.c` runs this with the real `ui_pebble.c`).
  - The PebbleKit connection turned out to be one debounced flag for every
    third-party session, not Loop's own session, so the write gate now learns
    from sends (STATE_MACHINES.md §10). A failed send's requests are put back
    (`face_on_send_failed`).
  - Smaller fixes: NULL checks for the inbox copy and layers, no write while a
    send is in flight, unsigned tuples printed unsigned and odd tuple lengths
    skipped, and timestamps beyond `Date`'s range read "NaN:NaN" as in JS.
- Watch crash on diagonal trend arrows (Dec 3–5): the C face crashed on a
  real Pebble Time 2 whenever the trend was ↘ or ↗. Loop's device log tied
  each crash to the first diagonal reading. The cause is an SDK bug, not the
  face: `arrow()` computes √242 (the only inexact root on the rectangular
  face), and newlib's `__ieee754_sqrt` reads its constants through absolute
  pointers in `.text`. SDK 4.33.1's `inject_metadata.py` doesn't copy
  `.rel.text` into the app's relocation table, so those pointers weren't
  relocated and the `ldrd` faulted on the SF32LB52. QEMU maps flash at 0, so
  the emulator never faults. Known upstream (coredevices/PebbleOS#1828, fixed
  by #2178, SDK 4.44: "affected apps need to be rebuilt").
  - Fix: `js_sqrt`, fdlibm's integer algorithm with no static data, matching
    libm bit for bit (`tests/c/test_jsnum.c`). An SDK 4.33.1 build with it has
    no code relocations and survived the forced diagonal on the watch.
  - Guard: `scripts/check-elf-relocs.py` fails `pebble build` on any absolute
    pointer in `.text`.
  - Red herrings along the way: per-line pauses and antialiasing off seemed to
    help only because those builds used SDK 4.44.
- `resize` stays on `.change` (every frame of the unobstructed-area
  animation), as Alloy subscribes it; `.did_change` would redraw once, a
  battery saving to decide on deliberately.
- `fullDrawMs`/`minuteDrawMs` in DIAGNOSTICS now time building the display
  list; the pixels are drawn afterwards in the layers' update procs.
- Writes: `plat_msg_write` fails while the outbox is busy or before the phone's
  first message, where Alloy's `write` throws; the reopen path only retries.

---

## 0. How to use this document

- Work milestones **in order**. M0 is done; start at M1.
- Every behaviour change is driven by the goldens (section 4). A port task is
  "done" only when the new implementation reproduces the committed goldens.
- Before touching anything, run `npm test`, `npm run lint`, `npm run format:check`
  and confirm they pass on a clean checkout. They are the safety net.
- Keep the JS implementation working at all times. The C port lives beside it
  until it reaches parity; do not delete JS until M9 passes.

---

## 1. The goal (and non-goals)

**Goal.** A native C implementation of both variants that, on emery (Pebble Time
2, 200×228, non-round) and gabbro (Pebble Round 2, 260×260, round):

1. renders pixel-identically to the current watchface in every mode (graph,
   full-screen, round, both unit systems, every alert colour, every cover screen),
2. speaks the same phone protocol byte-for-byte (`DATA`, `COMMAND`, `RESULT`,
   `RECOMMEND`, `PRESETS`, `DIAGNOSTICS`, `ERROR`, `CONFIGURED`, signed boluses),
3. reacts identically (vibrations, alarm sound, Find my Pebble, Quiet Time,
   stale buzz, auto-close, the Up+Down chord),
4. keeps the same user-visible settings and storage semantics,
5. is smaller in RAM and faster than the Alloy build (the 52 KB XS machine and
   interpreter go away).

**Non-goals.** Do not redesign the UI, change the protocol, rename message keys,
alter colours/text, or "improve" the state machines. Exact behaviour is the spec.

**Two variants, one source.** `luped` (watchface) and `lupedhelper` (Luped
Remote watchapp) are today assembled from one file. Preserve that: one C source
with compile-time flags, or two thin wrappers over shared modules — but the
observable behaviour of each variant must match its golden corpus.

---

## 2. Repository orientation

```
src/embeddedjs/main.js.in           # THE app: one class, ~3128 lines, both variants
src/c/natives.c                     # speaker/quiet-time FFI (Find my Pebble, alarm sound)
variants/luped/                     # watchface: package.json (UUID, resources), wscript,
                                    #   src/c/mdbl.c (XS machine size), src/embeddedjs/manifest.json,
                                    #   watchface-config.json (colours, text, flags), PROTOCOL.md
variants/lupedhelper/               # Luped Remote, same layout (watchapp, uuid 738255f4-…)
scripts/build-release.sh            # assembler (@if/@else + tokens), build, install, publish
scripts/luped-harness.cjs           # [M0] differential harness (see section 4)
scripts/test-luped-*.cjs            # tests, run by `npm test`
scripts/goldens/                    # [M0] committed expected behaviour (the spec)
STATE_MACHINES.md                   # every state machine, invariants, historical issues
AGENTS.md                           # build/memory/emulator/protocol gotchas — READ THIS
C_PORT_PLAN.md                      # feasibility analysis
```

The watchface's own Pebble package is `variants/<v>/package.json`
(`projectType: "moddable"`). The root `package.json` is only build tooling.

---

## 3. Ground rules and invariants (do not break)

Extracted from `AGENTS.md`, `STATE_MACHINES.md` and the source. These are the
traps that will cost days if forgotten.

- **Determinism / ordering.** XS runs one callback at a time; phone messages can
  arrive late, twice, or from a second app. The state machines (STATE_MACHINES.md
  §1–§9) encode the required handling. Port the _behaviour_, not the callbacks.
- **Luped Remote must not change Luped.** Helper-only code stays behind `helper`.
  After any change to shared code, rebuild `--variant luped` and confirm the
  assembled output and PBW are unchanged (`scripts/pbw-hash.py`).
- **`// @if` at line level, no nesting.** The assembler is line-based and
  non-nesting. Keep constants used only by gated code inside the gate (lint is on).
- **Message keys** (index order in `package.json` → key = `10000 + index`):
  `COMMAND=10000, DATA=10001, ERROR=10002, CONFIGURED=10003, DIAGNOSTICS=10004,
RESULT=10005`, helper adds `RECOMMEND=10006, PRESETS=10007`. Alloy also sends
  `kPKJSReadyMessage = 15025` at startup and keeps writes closed until the phone
  answers — the transport relies on this (see `PROTOCOL.md`).
- **One `COMMAND` per write**, priority: bolus command → refresh → speaker report;
  telemetry rides along. A failed write never loses the slot; reopen the link on
  failure, but at most every 30 s (STATE_MACHINES.md §3).
- **Footers redraw per-field** (clock/date/battery/connection independently);
  clear width is `max(previous, current) + 2`. Only `minutechange` compares.
- **Fonts** are system fonts; the app's family+size map exactly to `FONT_KEY_*`
  (appendix A). `largeGlucoseFont()` falls back for non-digits (ERR/--).
- **Colours** come from `watchface-config.json` (appendix B) — generate a
  `config.h` from it; do not hardcode.
- **`screen.round`** is a build-time constant (`PBL_ROUND`); everything else is
  runtime. Round displays hide outside a 260 px circle — the round-specific
  layout code and tests depend on this.
- **Never ship `LUPED_XS_INSTRUMENTATION` or the shake/demo test flags.** A
  native port has no XS machine, but keep the same rule for any debug counters.
- **Medical-safety copy.** The store description and disclaimers must not change.

---

## 4. The test corpus is the specification

M0 produced a differential harness and goldens. **These are the contract.**

Run: `npm test` (runs `test-luped-signing`, `-warnings`, `-states`, `-vectors`,
`-render`, `-protocol`). Refresh goldens only after an intended change, then
review the diff: `npm run test:update-goldens`.

Files (`scripts/goldens/`, see its README):

| Golden                    | Drives                                                 |
| ------------------------- | ------------------------------------------------------ |
| `render-scenarios.json`   | 47 draw scenarios → primitive sequences                |
| `protocol-scenarios.json` | 54 message/state scenarios → state, vibes, writes      |
| `signing-vectors.json`    | 61 HMAC-SHA256 vectors (also checked vs `node:crypto`) |
| `pure-functions.json`     | graph domain/points, freshness, formatting, latency    |

Harness API (`require("./scripts/luped-harness.cjs")`):

```js
const { createFace, golden, assemble, SCREENS } = require("./luped-harness.cjs");
const api = createFace("luped" | "lupedhelper", { screen: "emery"|"gabbro", now, metrics, ... });
api.start();               // run start(), flush zero-delay renders
api.receive([["DATA", json]]);   // phone → watch (runs onReadable)
api.onWritable(); api.onSuspend();  // link events
api.fire("minutechange", { date: new Date(t) }); // watch events
api.face;                  // the CrimsonBearWatchface instance
api.log;                   // render primitives (begin/drawText/.../end)
api.vibes; api.writes; api.nativeCalls; api.exits; api.light; api.clock;
api.reset();               // clear recorded output
```

### The C-side runner (build in M1)

Compile the app's C modules against a **stub `pebble.h`** that records the same
things (`graphics_*` → `begin/drawText/drawLine/drawCircle/fillRectangle/end`;
`app_message_*` → writes; `vibes_*` → vibes) under a plain C `main()` driven by
the same scenario JSON. Success = the C log equals the JS log for every scenario.
Share one scenario driver: emit the corpus from JS (`node` script) and read it in
C, or generate a C harness per scenario.

**Font metrics caveat.** The JS `getTextWidth` in the harness is a deterministic
_model_; real glyph widths come from the firmware. So compare primitive
_structure_ (call order, text, colour, x/y arithmetic) here, and compare _pixels_
by emulator screenshot (M9). When a scenario depends on measured width, mark it
so the C runner can substitute the same model.

---

## 5. Environment and toolchain

- Python 3.10 + `pebble-tool`: `uv tool install --python 3.10 pebble-tool`.
  Fallback binary: `/private/tmp/cgm-pebble-venv/bin/pebble` (5.0.40, SDK 4.33.1).
- SDK at `~/Library/Application Support/Pebble SDK/SDKs/4.33.1/`. The Moddable
  runtime sources are useful references (appendix A/C cite exact paths).
- macOS emulator needs Homebrew `libpng`.
- Node + `npm ci` for tests/lint/format.
- Build: `PEBBLE_BIN="$(command -v pebble)" ./scripts/build-release.sh --build`.
  `npx pebble build` inside a stage dir works for quick iteration; `--skip-deps`
  is for local builds only (after `npm ci`).
- Emulator: `pebble kill`, `pebble wipe` (no `--emulator`, never `--everything`),
  install one PBW, wait for the coalesced render, then
  `pebble screenshot --emulator emery --no-open <path>`. Emery/gabbro are 6-bit
  colour, so screenshots do not match source RGB.

---

## 6. Milestones

### [x] M0 — Freeze behaviour (done)

Harness + goldens + `npm test` wiring + `scripts/goldens/README.md`.

---

### [x] M1 — C skeleton and the C-side test runner

**Goal.** An empty native app builds for emery and gabbro, and the stub-`pebble.h`
host runner can execute a scenario and emit a log.

Steps:

1. Add a native variant tree (e.g. `variants/luped-c/`) with
   `projectType: "native"`, `targetPlatforms: ["emery","gabbro"]`, the same UUID
   and resources as `variants/luped/package.json`. Keep the JS variants intact.
2. `wscript`: native build (compile `src/c/**/*.c`, no Moddable stage). Start from
   `~/code/NumberBlocksWatchFace/wscript` (a working native watchface) as the
   reference for a plain-C Pebble project.
3. `src/c/main.c`: window + `Layer` + `tick_timer_service_subscribe(MINUTE_UNIT)`,
   draw nothing yet.
4. **Stub `pebble.h`** under `tests/c/`: minimal types (`GRect`, `GColor`,
   `GFont`, `Layer`, `Window`, `DictionaryIterator`, `VibePattern`, …) and
   recording implementations of the APIs the app uses. Provide a small
   `main()` that reads a scenario JSON (vendored, e.g. cJSON from cdn/`deps/`),
   drives the app, and prints `{name, log}`.
5. Generate the scenario corpus from JS into `tests/c/scenarios/` (a `node`
   script in `scripts/` reusing `luped-harness.cjs`), so C and JS share it.

**Acceptance.** `pebble build` produces a PBW for both platforms; the C runner
builds and emits an (empty) log for every scenario; `npm test` still passes.

---

### [x] M2 — `ui.c`: the graphics shim

**Goal.** Faithful, behaviour-matching drawing primitives, mapped 1:1 to the
firmware calls Poco makes.

Implement (matching `poco-pebble.c` exactly — appendix C):

- `drawText(text, font, color, x, y)`: `graphics_draw_text` with
  `box = GRect(x, y - cap_offset(font) + 1, 10000, 127)`,
  `GTextOverflowModeTrailingEllipsis`, `GTextAlignmentLeft`.
- `getTextWidth(text, font)`:
  `graphics_text_layout_get_max_used_size(..., GRect(0,0,10000,100),
TrailingEllipsis, Left, NULL).w`.
- `drawLine(x0,y0,x1,y1,color,width)`: `graphics_draw_line` with stroke width.
- `drawCircle(color,x,y,r,from,to)`: `graphics_fill_radial` with
  `GOvalScaleModeFillCircle`, `inset_thickness = 2*r`, angles `DEG_TO_TRIGANGLE`.
- `fillRectangle(color,x,y,w,h)`: `graphics_fill_rect` (confirm against
  `xs_poco_fillRectangle`/`commodetto` — see appendix C note).
- `begin(x,y,w,h)`/`end()`: set the draw bounds / clip for a transaction. In C,
  use the `Layer`'s `update_proc` dirty rect (`layer_get_bounds` + the marked
  dirty region) rather than an explicit begin/end; provide `ui_begin/ui_end` that
  no-op or push a clip so ported code reads the same.
- `makeColor(r,g,b)` and `Font(family,size)` → the `fonts_get_system_font` table
  (appendix A), including the `ascent/descent/leading` values Poco computes.
- Globals: `screen.round`, `screen.width/height` (from the layer bounds).

**Acceptance.** A unit test (`tests/c/test_ui.c`) draws each primitive and
matches the recorded `graphics_*` calls for a fixed set of inputs.

---

### [x] M3 — Layout engine (the face)

**Goal.** Reproduce `face()`, `fullScreenFace()`, `roundFullScreenFace()`,
`graph()`, `drawGlucose()`, `arrow()`, `drawVariantRing()`, `drawCgmStatus()`,
`drawLoopRing()`, `footer()`, `drawBluetoothDisconnectedIndicator()`,
`setupScreen()`/`connectingScreen()`/`warningScreen()`/`findScreen()` and the
remote's screens, plus `drawMinuteNow()`'s per-field partial redraws.

Notes: port the geometry arithmetic verbatim; watch the round-vs-rect branches
and the `@FULL_ARROW_SCALE@` token expansion (appendix B). The trend arrow's
per-segment trapezoid loop and the round-screen point clamping are pixel-exact.

**Acceptance.** For every `render-scenarios.json` entry, the C runner's log
equals the JS log (structure). Add a `tests/c/test_render.c` that iterates the
corpus and reports the first differing primitive.

---

### [x] M4 — Scheduler and events

**Goal.** Match STATE_MACHINES.md §4 (single-flight render with dirty/priority
flags and coalescing) and the event wiring from `global.js`.

- Replace `requestRender`/`drawNow`/`recoverRender` with a state machine that
  marks the layer dirty; keep the coalescing, the 1 s retry-once-on-error, and
  the "full draw then minute draw" ordering when both are pending.
- `tick_timer_service_subscribe`: second tick for the remote's countdown; minute
  tick for the watchface (with `event.date`). Register `connected`/`willFocus`/
  `resize`/`secondchange` equivalents.
- Track `invalidatedPixels` per transaction so the pixel-budget test (M9) works.

**Acceptance.** `protocol-scenarios.json` events (`minutechange`, `connected`,
suspend/resume, write-failure retry) reproduce; a scheduler test asserts render
coalescing and the retry.

---

### [x] M5 — Phone protocol

**Goal.** `app_message` in/out matching PROTOCOL.md and STATE_MACHINES.md §3, §6.

- Open `app_message_open`; register inbox received/dropped, outbox sent/failed.
- Keys as in section 3. Implement the outbound queue priority and the
  reopen-on-failure (≤ every 30 s) semantics.
- **`DATA` parsing.** A tolerant mini-parser for the JSON array: missing tail
  fields, `null`s, negative numbers, numbers-as-strings, floats, extra fields,
  and the malformed/truncated → `"Bad response"` path. Follow
  `protocol-scenarios.json` exactly; fuzz with PROTOCOL.md shapes.
- Host-change, protocol-version warnings, alert event/level logic, stale state,
  `diagnostics` snapshot/reset, `speaker` report.

**Acceptance.** All of `protocol-scenarios.json` matches (state, writes, vibes,
native calls). The `data-*` scenarios are the JSON-parser acceptance tests.

---

### [x] M6 — Alarms, sound and Find my Pebble

**Goal.** Match vibration and audio exactly.

- `Vibes.shortPulse/longPulse/doublePulse/cancel` → `vibes_*`; `Vibes.pattern`
  → `vibes_enqueue_custom_pattern`. The **glucose-alarm pattern** is the exact
  array `[300,100,50,100,300,100,50,100,…]` (see the `minute-during-warning`
  golden and `vibe()` in the source) — copy it, do not approximate.
- Speaker/alarm via `src/c/natives.c` (`speaker_play_notes`, `quiet_time_is_active`,
  `speaker_stop`) — port as-is; the `s_alarm`/`s_beeps`/`s_probe` note tables
  are the audio spec.
- Find my Pebble: timer loop, backlight, screen, `Vibes.cancel` + speaker stop;
  an alarm ends the search first (STATE_MACHINES.md §2, Issue 4).

**Acceptance.** Golden vibes/native-call sequences match; on-device the patterns
and beeps sound the same.

---

### [ ] M7 — Luped Remote

**Goal.** The watchapp: buttons, the 10 views, the chord, settings storage.

- Buttons via `window_raw_click_subscribe` (chord needs raw up/down) and single
  click subscribers; `back` overrides system Back, so call `window_stack_remove`
  / exit to the watchface.
- Views and transitions: STATE_MACHINES.md §9 (main, settings, amount,
  absorption, asking, presetAsking, presets, confirm, sending, result) with the
  Issue-1/2/5/6 fixes preserved.
- The Up+Down chord: both down within 500 ms, held 2 s, `HOLD_MS`; the 300 ms
  post-release click ignore.
- Settings in `persist_*` (keys `setting.<id>`); document that `pebble wipe`
  resets them.
- Auto-close countdown; pause while a request waits.

**Acceptance.** The helper scenarios in `protocol-scenarios.json` and a new
`render` set for each view match; chord and press logic covered by a
`tests/c/test_chord.c`.

---

### [~] M8 — Signed boluses

**Goal.** The HMAC-SHA256 path matches `signing-vectors.json`.

Port `sha256`/`hmacKey`/`hmacSha256`/`bolusMac` from the source to C (the JS is
already a plain 32-bit implementation; keep signed-32-bit semantics but the C is
free to use unsigned — the bits are identical). `seq` per key, canonical string
`v1|<sid>|<seq>|<confirmedAt>|<action>|<units>|<grams>[|<absorption>]`, first 16
bytes as 32 lowercase hex.

**Acceptance.** A C test reads `signing-vectors.json` and asserts every MAC;
`git blame`-level confidence that a resend keeps the same seq/time/MAC.

---

### [ ] M9 — Verification and cutover

1. **Parity run.** The C runner passes every golden scenario.
2. **Pixel parity.** For each mode × platform (graph, full-screen; emery,
   gabbro; and the remote's screens), screenshot both builds with
   `--no-correction` and diff. Accept only intentional, explained differences.
3. **Memory.** Report `.bin` size and free app heap; confirm the 52 KB XS machine
   is gone. Use `pebble install --logs` / `pebble repl` for heap checks.
4. **Pixel budget.** Recompute the fixed daily table (AGENTS.md "Pixel-budget
   reporting": 1 full frame + 288 CGM updates + 1,440 clock redraws + 1 date
   redraw) and update the table in `AGENTS.md` with the new numbers, date, commit.
5. **On-device soak.** Battery over ≥ 24 h vs the Alloy build (first day:
   ~4 %/day vs 12.5–14 %; confirm over a full cycle); find a phone
   (Loop/Trio via elbbepTransport) and exercise: readings, alert buzz+sound,
   Find my Pebble, stale, and a signed bolus.
6. **Cutover.** Decide with the user whether the C variants replace the JS ones
   in the store/build path. Keep the JS source until then.

**Acceptance.** A written verification report (PR description) with screenshots,
memory numbers, the recomputed pixel budget, and the soak result.

---

## 7. Suggested task order (checklist)

- [x] M1 skeleton + C runner + shared corpus
- [x] M2 `ui_pebble.c` (checked by emulator screenshots, not a `test_ui.c`)
- [x] M3 layout (all Luped render-scenarios pass)
- [x] M4 scheduler/events
- [x] M5 protocol + JSON parser (all Luped protocol-scenarios pass; real phone untested)
- [x] M6 alarms/sound/Find (goldens; on-device sound untested)
- [ ] M7 remote (views + chord)
- [~] M8 signing in C passes signing-vectors; only the remote sends boluses (M7)
- [ ] M9 verification, pixel budget, soak, cutover decision

---

## 8. Risk register (watch these)

| Risk                                                    | Mitigation                                                |
| ------------------------------------------------------- | --------------------------------------------------------- |
| Exact text metrics (`+1` leading, cap offset, ellipsis) | appendix C; M2 unit tests; M9 screenshots                 |
| Alloy's `Message` reopen quirk is XS-specific           | Re-validate on device (M5); it gates signed boluses       |
| Round-display clipping regressions                      | round scenarios in the corpus + M9 gabbro screenshots     |
| JSON parser too strict/lenient                          | `data-*` goldens + PROTOCOL.md fuzz                       |
| `localStorage`→`persist_*` key/wipe differences         | M7 test; document `pebble wipe`                           |
| Build-tool assumptions (minify, size reporting)         | Keep `build-release.sh` working; add a native path        |
| Scope creep (two variants)                              | Ship the watchface first; remote follows, sharing modules |

---

## 9. Definition of done

- Both variants build for emery + gabbro as native C apps.
- `npm test` (JS) and the C runner suite both pass; every golden reproduced.
- Pixel parity demonstrated by screenshots for every mode × platform.
- Memory and pixel-budget numbers reported and the AGENTS.md table updated.
- On-device soak passes; protocol (including a signed bolus) verified with a
  real phone app.
- User has signed off on cutover; JS kept until then.

---

## Appendix A — Host API → C mapping

| JS (Alloy)                            | C (Pebble SDK)                                                                        |
| ------------------------------------- | ------------------------------------------------------------------------------------- |
| `Poco.drawText/getTextWidth`          | `graphics_draw_text` / `graphics_text_layout_get_max_used_size`                       |
| `Poco.drawLine`                       | `graphics_draw_line` (+ stroke width)                                                 |
| `Poco.drawCircle`                     | `graphics_fill_radial` (GOvalScaleModeFillCircle)                                     |
| `Poco.fillRectangle`                  | `graphics_fill_rect`                                                                  |
| `Poco.Font(family,size)`              | `fonts_get_system_font(FONT_KEY_*)` via the `gFonts` table                            |
| `Message` (keys `10000+i`)            | `app_message_open` + `DictionaryIterator`                                             |
| `Vibes.*`                             | `vibes_short/long/double_pulse`, `vibes_enqueue_custom_pattern`, `vibes_cancel`       |
| `watch.addEventListener(...)`         | `tick_timer_service_subscribe`, `connection_service_subscribe`, window/focus handlers |
| `watch.light(enable)`                 | `light_enable`                                                                        |
| `watch.exit(reason)`                  | `window_stack_remove` / `exit`                                                        |
| `Battery.sample()`                    | `battery_state_service_peek`                                                          |
| `Accelerometer({onTap})`              | `accel_tap_service_subscribe`                                                         |
| `Button`                              | `window_raw_click_subscribe` / `window_single_click_subscribe`                        |
| `localStorage`                        | `persist_*`                                                                           |
| `screen.round`, `screen.width/height` | `PBL_ROUND`, `layer_get_bounds`                                                       |

**Font table** (SDK `xsHost.c`, `gFonts`): Gothic-Bold/Regular 09–36;
Bitham-Black 30, Bold 42, Light 42/34/18, Medium 42/34; Roboto-Condensed 21,
Roboto-Bold 49; DroidSerif-Bold 28; Leco-* 20–42. Map the app's nine fonts
(`glucose` Bitham-Medium 42, `delta` Gothic-Bold 24, `label` Gothic-Regular 18,
`status` Gothic-Regular 14, `footer` Bitham-Black 30, `fullGlucose` Bitham-Bold 42,
`largeGlucose` Roboto-Bold 49, `fullDelta` Bitham-Black 30, `fullLabel`
Gothic-Bold 24, `bold` Gothic-Bold 18).

## Appendix B — `watchface-config.json` tokens

Generate `config.h` from the variant's config (do not hardcode). Colours are
`[r,g,b]`: ink `5,26,36`; ringBorder `28,112,64`; accent `76,217,100`; graph
`79,173,248`; panel `170,255,170`; pale `234,247,237`; low `220,45,65`; high
`235,190,35`. Text tokens: `setupApp`, `settings`, `setupAction`. Numerics:
`compactGlucoseOffset` (35), `fullArrowScale` (1.25), `flatArrowScale` (0.9 →
expands to `(direction === "Flat" ? 0.9 : 1.25)`). Flags: `helper`, `demoTestOnly`,
`allowShakeDebugActionTestOnly` (the last two are test-only; never ship).

## Appendix C — Rendering exactness (from `poco-pebble.c`)

- `drawText` box y = `arg + yOrigin - fonts_get_font_cap_offset(font) + 1`
  (the `+1` is the leading `modFindPebbleFont` adds); box is `10000×127`,
  trailing-ellipsis, left-aligned; it saves/restores `text_color`.
- `getTextWidth` uses `graphics_text_layout_get_max_used_size` with
  `GRect(0,0,10000,100)`, trailing-ellipsis, left.
- `drawCircle` = `graphics_fill_radial` with `inset_thickness = max(w,h)` of the
  bounding box (i.e. a filled disc/annulus sector), angles via `DEG_TO_TRIGANGLE`.
- `drawLine` sets `stroke_color` and `stroke_width`, restores after.
- `begin/end` are Poco display-list transactions; in C, clip to the `Layer`
  dirty rect. `graphics_context_set_antialiased` matters — match Poco's setting
  so edges look identical.
- Verify `fillRectangle`'s exact call against the Commodetto Poco source
  (`toolchain/moddable/modules/commodetto/**` and `pocoblit/commodettoPocoBlit-pebble.c`).

## Appendix D — Key source locations

- The app: `src/embeddedjs/main.js.in` (one class; grep for method names).
- Protocol contract: `variants/luped/PROTOCOL.md`.
- State machines + historical bugs: `STATE_MACHINES.md`.
- Build/memory/emulator gotchas: `AGENTS.md`.
- Runtime references (read-only):
  `~/Library/Application Support/Pebble SDK/SDKs/4.33.1/toolchain/moddable/build/devices/pebble/modules/{poco,message,vibes,button,global,display}/`
  and `.../xs/platforms/pebble/xsHost.c` (the font table).
- Prior art: `~/code/NumberBlocksWatchFace/src/c/main.c` (native watchface) and
  `~/code/CrimsonBearPebbleWatchFace/OPTIMIZATION_NOTES.md` (JS perf notes).
