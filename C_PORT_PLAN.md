# Feasibility: porting Luped CGM to plain C

Analysis of transforming `LupedPebbleWatchFace` from Alloy embedded JavaScript to
plain C — directly or by transpilation — to make it more performant and better
optimized for battery and rendering. Rendering, alarms and every behaviour must
stay identical.

## Verdict

**Highly feasible, and a direct C rewrite is strongly preferred over
transpilation.** The app is already written against a _C immediate-mode graphics
API_: every `Poco` call is a one-line wrapper over `graphics_draw_text` /
`graphics_draw_line` / `graphics_fill_radial`. "Identical rendering" is therefore
achievable by calling the _same firmware primitives Poco calls_, with coordinates
and font metrics copied verbatim. Transpilation buys nothing here and adds risk.

## 1. What the project actually is

| Piece           | Detail                                                                                                                                                                                       |
| --------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Source of truth | one file, `src/embeddedjs/main.js.in`, 3128 lines, one class `CrimsonBearWatchface` (~60 methods)                                                                                            |
| Variants        | `luped` (watchface) + `lupedhelper` (watchapp) assembled from the same file via `// @if <flag>` / `// @else`, plus `watchface-config.json` (colors, text, `screen.round`, flags)             |
| Runtime         | Moddable/XS ("Alloy") bytecode, `main.xsb` ≈ 32.5 KB; XS machine = 4 KB stack + 32 KB slots + 16 KB chunks = **52 KB taken from a ~122 KB app heap**, ~28.7 KB left                          |
| Host APIs       | `Poco` (render), `Message` (AppMessage), `Vibes`, `Battery`, `Accelerometer`, `Button`, `localStorage`, global `screen`/`watch`, and `Natives` (C FFI, already plain C in `src/c/natives.c`) |
| Protocol        | `DATA` 16/17-element JSON, `COMMAND`/`RESULT`/`RECOMMEND`/`PRESETS`/`DIAGNOSTICS`/`ERROR`/`CONFIGURED`, `auth:v1:` + HMAC-SHA256 signed boluses                                              |
| Measured cost   | pixel budget 15.17 M px/day (emery) / 21.0 M px/day (gabbro)                                                                                                                                 |

Runtime API surface actually used (from the source):

- `render.*`: `fillRectangle` ×42, `getTextWidth` ×22, `drawCircle` ×17,
  `makeColor` ×15, `drawLine` ×13, `width` ×12, `end` ×12, `Font` ×10,
  `height` ×8, `begin` ×8, `drawText` ×1
- `screen.round` ×24; `watch.*`: `addEventListener`, `connected`, `exit`, `light`

All 9 fonts are system fonts, already mapped in the SDK's `gFonts` table
(`Gothic-Bold/Regular`, `Bitham-Medium/Bold/Black`, `Roboto-Bold`,
`Gothic-Regular` sizes 9–36).

## 2. Why C wins (and where the win is)

1. **The 52 KB XS machine and the interpreter disappear.** The machine is
   heap-allocated (needs PebbleOS 4.21+, see `mdbl.c`) and the 32.5 KB archive is
   loaded as a module. A native app keeps only its `.bin`.
2. **Per-frame native-boundary cost vanishes.** Each Poco call is a JS→native
   transition that saves/restores the GContext state and marshals arguments
   (`poco-pebble.c`). A dense frame issues dozens–hundreds of these; in C they are
   direct calls.
3. **No GC pressure / no instrumentation risk.** The 0.1.11–0.1.20 battery
   regression from XS instrumentation goes away entirely.
4. **Startup** drops the machine construction and module load.
5. Minute-tick CPU is already cheap (footer-only), so the marginal battery win is
   mostly on the CGM content frame (288/day) and press-driven redraws — still
   meaningful, and the memory/startup wins are unambiguous.

## 3. The three options

| Option                                 | Assessment                                                                                                                                                                                                                                                                                                                        |
| -------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| **A. Direct C rewrite**                | **Recommended.** Mechanical translation: the geometry code is already imperative pixel math. `Poco` → a ~200-line `ui.c` shim; `screen`/`watch` → `Layer`/`tick_timer_service`/`window_raw_click_subscribe`; `Message` → `app_message`; `Vibes` → `vibes_*`; `localStorage` → `persist_*`; fonts map to the SDK's `gFonts` table. |
| **B. Transpilation (JS→C, automated)** | **Not advised.** No off-the-shelf transpiler handles Alloy idioms (`native()` classes, `Poco` transactions, `watch.addEventListener`). A bespoke transpiler is _more_ work than a rewrite and still needs every host shim written in C — with worse readability and higher risk to exact rendering.                               |
| **C. Hybrid (C hot path + JS logic)**  | Frees the per-frame cost but **keeps the 52 KB machine**, so it forfeits the memory/startup wins. A stopgap only; it does not match "plain C / everything same."                                                                                                                                                                  |

**Rendering is the key risk and it is low.** Poco on Pebble is immediate-mode with
`render.begin(x,y,w,h)/end()` dirty-rect transactions, mapping to
`graphics_context` bounds + the compositor. In C, a `Layer`'s `update_proc` is
clipped to the dirty rect automatically — the partial-redraw architecture (footer
clock/date/battery independent, arrow-box clear, ring-over-strip) ports 1:1. Exact
text metrics are reproducible: `getTextWidth` is
`graphics_text_layout_get_max_used_size(..., TrailingEllipsis, Left)` and
`drawText` uses `y = arg + yOrigin - capOffset + 1`.

## 4. Test strategy — differential harness first

Build a **differential harness on the JS side** _before_ writing any C, and commit
the goldens. The C port is then checked against the same scenario corpus.

1. **Draw-log golden tests (the linchpin).** Inject a recording
   `render`/`screen` object and record every primitive call — `drawText`,
   `getTextWidth`, `drawLine`, `drawCircle`, `fillRectangle`, plus every
   `begin()/end()` transaction rect — for a matrix of scenarios: graph mode,
   full-screen, mmol/mg/dL, stale, ERR/--, all 7 arrows, every
   warning/setup/connecting/find screen, round vs rect, `closedLoop` open/closed,
   alert colours, IOB/COB/statusLine variants. Serialize to JSON. **The C port
   must reproduce this log byte-for-byte.**
2. **Protocol scenario tests.** Scripted
   `DATA`/`COMMAND`/`RESULT`/`RECOMMEND`/`PRESETS`/`ERROR`/`CONFIGURED`
   sequences; assert resulting state, exact outbound writes (incl. `flushOutbound`
   priority and the reopen-on-failure path), and the exact `Vibes` calls.
3. **MAC vectors.** Extend `test-luped-signing.cjs` to emit a committed fixture;
   the C HMAC-SHA256 asserts the same vectors.
4. **Vibration/speaker golden.** Assert the exact
   `Vibes.pattern([300,100,50,100,300,…])` array and the `SpeakerNote` sequences.
5. **Pixel-budget test.** Assert `invalidatedPixels`/day matches the documented
   table.
6. **Emulator screenshot diff.** Acceptance per mode × platform via
   `pebble screenshot --no-correction` (6-bit colour caveat).

For the C side, add a **host test harness**: compile the app's modules against a
stub `pebble.h` (recording `graphics_*`, `app_message`, `vibes_*`,
`tick_timer_service`) under a plain C test runner. The _same_ scenario JSON drives
both implementations, so parity is checked automatically in CI.

## 5. Work breakdown

- **M0 — Freeze behaviour (JS only).** Build the draw-log + protocol + vector
  harness; commit goldens. _Prerequisite — the "add lots of tests" step._
- **M1 — C skeleton.** New `projectType: native` variant tree; empty face builds
  for emery+gabbro; host test harness compiles the same sources.
- **M2 — `ui.c` shim.** `drawText/getTextWidth/drawLine/drawCircle/fillRectangle/begin/end`
  - `screen` + colours + the `gFonts` static table (9 entries from `xsHost.c`).
- **M3 — Layout engine.** `face/graph/fullScreenFace/round*`/`drawGlucose/arrow/footer/drawCgmStatus/drawVariantRing/drawLoopRing`/BT indicator. Gate on draw-log parity.
- **M4 — Scheduler.** Dirty/priority flags, coalescing, retry in `finally` →
  `layer_mark_dirty` + `tick_timer_service(MINUTE_UNIT)`.
- **M5 — Protocol.** `app_message` in/out with the exact outbound priority;
  tolerant mini-JSON parser for `DATA`; host-change, protocol version, alerts,
  stale.
- **M6 — Alarms.** `vibes_*` patterns, alarm sound (reuse `natives.c`),
  Quiet Time, Find my Pebble, backlight.
- **M7 — Luped Remote.** Buttons (`window_raw_click_subscribe` for the Up+Down
  chord), pickers, all 10 views, `persist_*` for settings.
- **M8 — Signed bolus.** HMAC-SHA256 in C, checked against the JS vectors.
- **M9 — Verification.** Screenshot diffs per mode × platform, memory report,
  pixel budget, battery soak.

**Sizing:** ~3.5–4.5k lines of C (from 3.1k JS) + harness. M0 ~1 wk, M1–M4 ~2–3
wks, M5–M8 ~2–3 wks, M9 ~1 wk → **6–8 focused weeks**, with M0–M3 de-risking
early.

## 6. Risks / open questions

- **Exact text metrics** (`+1` leading, cap offset, ellipsis) — low risk; caught by
  draw-log + screenshot diff.
- **`localStorage` → `persist_*`**: key namespacing and `pebble wipe` behaviour
  differ — test.
- **Alloy's Monkey-reopen quirk** (`Message` unwritable after a non-system session
  event; the 30 s reopen) is XS-specific. Plain `app_message` may behave
  differently — **must be re-validated on-device**; it is load-bearing for signed
  boluses.
- **JSON tolerance**: a too-strict parser could reject valid phone data — reuse
  fixtures, fuzz with the shapes in `PROTOCOL.md`.
- **Round vs rect / obstructed**: `screen.round` (build-time) → `PBL_ROUND`.
- **Build tooling**: `wscript` → native; release script minify/size reporting
  changes; keep the `// @if` flag + colour/text-token system (generate `config.h`
  from `watchface-config.json`).
- **Minimum firmware**: a native app drops the 4.21+ XS-machine requirement —
  confirm the target floor.

## 7. Open decisions

1. **Scope of "plain C"** — full rewrite of _both_ variants, or the watchface
   first with the remote following? The remote is ~40% of the code and carries the
   trickiest state machines.
2. **Where the plan lives** — this gist, and/or `C_PORT_PLAN.md` in the repo
   (precedent: `CrimsonBearPebbleWatchFace/OPTIMIZATION_NOTES.md`).
