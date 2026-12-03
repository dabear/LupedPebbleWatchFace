# Test goldens

Recorded expected behaviour for the Luped watchface, produced by the differential
harness (`scripts/luped-harness.cjs`) and its three test files. They exist to
freeze the watchface's exact behaviour — every drawing primitive, message
handling, vibration and timer — so a plain-C port (`C_PORT_PLAN.md`) can be
checked against the same corpus, and a C HMAC-SHA256 against the same vectors.

| File                      | Produced by                       | Contains                                                                                                                                                                                                                                                       |
| ------------------------- | --------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `render-scenarios.json`   | `scripts/test-luped-render.cjs`   | every draw path's primitive sequence (`begin`/`drawText`/`drawLine`/`drawCircle`/`fillRectangle`/`getTextWidth`/`end`) for both screens, both modes, both unit systems, all seven arrows, every cover screen, footers, minute redraws and the remote's screens |
| `protocol-scenarios.json` | `scripts/test-luped-protocol.cjs` | resulting state, vibrations, native calls and outbound writes for `DATA` (including malformed and edge-case JSON), `CONFIGURED`/`ERROR`/`RESULT`/`COMMAND`, host change, protocol version, alerts and stale                                                    |
| `signing-vectors.json`    | `scripts/test-luped-vectors.cjs`  | deterministic `{keyHex, message, mac}` triples for the signed-bolus HMAC-SHA256, covering SHA-256 block boundaries and the phone's key sizes                                                                                                                   |
| `pure-functions.json`     | `scripts/test-luped-vectors.cjs`  | graph domain, graph points, loop freshness, value formatting, `resultText` and latency buckets                                                                                                                                                                 |

## Refreshing

After an intended behaviour change, review the diff and refresh:

```sh
npm run test:update-goldens   # UPDATE_GOLDENS=1 npm test
```

A missing golden file is written on first run. `signing-vectors.json` is also
verified against Node's `crypto`, so it is known-correct, not merely frozen.

## What the C port checks

The scenario JSON drives both implementations, so parity is checked without an
emulator: the C build of the app runs against a stub `pebble.h` that records
`graphics_*`, `app_message` and `vibes_*`, and its log is compared with these
files. Exact glyph metrics belong to the firmware, so a C port compares primitive
_structure_ here and pixel output by emulator screenshot
(`pebble screenshot --no-correction`; emery/gabbro are 6-bit colour, so
screenshots do not match source RGB).
