"use strict";

// Differential test harness for Luped.
//
// Assembles src/embeddedjs/main.js.in for a variant (the same flags, colours and
// text the release build uses), runs it in a vm context whose host APIs (Poco,
// watch, Vibes, Natives, Message, timers, Date) are recording stubs, and exposes
// the resulting class plus a call log. Tests use it to freeze the exact sequence
// of drawing, messaging, vibration and timer operations, so a plain-C port can be
// checked against the same behaviour.
//
// Time is virtual (Clock): Date.now(), new Date() and setTimeout/setInterval all
// read the same clock and tests advance it explicitly, so runs are deterministic
// on any machine and in any order.

// The goldens hold local clock times (footer, reading time): pin the zone they
// were recorded in so they pass on any machine (tests/c/run_goldens.c does too).
process.env.TZ = "Europe/Oslo";

const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

const ROOT = path.resolve(__dirname, "..");
const TEMPLATE = path.join(ROOT, "src/embeddedjs/main.js.in");
const GOLDEN_DIR = process.env.LUPED_GOLDEN_DIR || path.join(__dirname, "goldens");
const VARIANTS = ["luped", "lupedhelper"];

const SCREENS = {
  emery: { width: 200, height: 228, round: false },
  gabbro: { width: 260, height: 260, round: true },
};

function loadConfig(variant) {
  return JSON.parse(
    fs.readFileSync(
      path.join(ROOT, `variants/${variant}/watchface-config.json`),
      "utf8"
    )
  );
}

// The exact assembler from scripts/build-release.sh: line-based @if/@else/@endif
// plus the colour and text tokens. Kept in step with the release build so the
// harness tests what ships.
function assemble(variant) {
  const config = loadConfig(variant);
  const template = fs.readFileSync(TEMPLATE, "utf8");
  const output = [];
  const stack = [];
  let active = true;

  for (const line of template.split("\n")) {
    const condition = line.match(/^\s*\/\/ @if ([A-Za-z][A-Za-z0-9]*)\s*$/);
    if (condition) {
      if (!(condition[1] in config))
        throw new Error(`Unknown variant condition: ${condition[1]}`);
      stack.push({
        parent: active,
        matched: Boolean(config[condition[1]]),
        sawElse: false,
      });
      active = active && Boolean(config[condition[1]]);
      continue;
    }
    if (/^\s*\/\/ @else\s*$/.test(line)) {
      const frame = stack[stack.length - 1];
      if (!frame || frame.sawElse) throw new Error("Unexpected variant @else");
      frame.sawElse = true;
      active = frame.parent && !frame.matched;
      continue;
    }
    if (/^\s*\/\/ @endif\s*$/.test(line)) {
      const frame = stack.pop();
      if (!frame) throw new Error("Unexpected variant @endif");
      active = frame.parent;
      continue;
    }
    if (active) output.push(line);
  }
  if (stack.length) throw new Error("Unclosed variant condition");

  const color = (name) => {
    const value = config.colors && config.colors[name];
    if (
      !Array.isArray(value) ||
      value.length !== 3 ||
      value.some((item) => !Number.isFinite(item))
    )
      throw new Error(`Invalid color: ${name}`);
    return value.join(", ");
  };
  const arrowScale =
    config.flatArrowScale == null
      ? String(config.fullArrowScale)
      : `(this.state.direction === "Flat" ? ${config.flatArrowScale} : ${config.fullArrowScale})`;
  const replacements = {
    COLOR_INK: color("ink"),
    COLOR_RING_BORDER: color("ringBorder"),
    COLOR_ACCENT: color("accent"),
    COLOR_GRAPH: color("graph"),
    COLOR_PANEL: color("panel"),
    COLOR_PALE: color("pale"),
    COLOR_LOW: color("low"),
    COLOR_HIGH: color("high"),
    SETUP_APP_TEXT: JSON.stringify(config.text.setupApp),
    SETTINGS_TEXT: JSON.stringify(config.text.settings),
    SETUP_ACTION_TEXT: JSON.stringify(config.text.setupAction),
    COMPACT_GLUCOSE_Y: `(cy - ${Number(config.compactGlucoseOffset)})`,
    FULL_ARROW_SCALE: arrowScale,
  };
  const assembled = output.join("\n").replace(/@([A-Z][A-Z0-9_]*)@/g, (_, name) => {
    if (!(name in replacements)) throw new Error(`Unknown variant token: ${name}`);
    return replacements[name];
  });
  if (/@[A-Z][A-Z0-9_]*@/.test(assembled)) throw new Error("Unresolved variant token");
  // The vm context provides the host globals directly, so drop the ES imports.
  return assembled.replace(/^import .*;\n/gm, "");
}

function colorString(rgb) {
  return `rgb(${rgb.join(",")})`;
}

function fontKey(font) {
  return font && typeof font === "object" && "family" in font
    ? `${font.family}-${font.size}`
    : String(font);
}

// The app writes a Map (cross-realm, so not `instanceof` our Map); normalise any
// iterable of [key, value] pairs to a plain array for the goldens.
function serializeWrite(map) {
  if (
    map &&
    typeof map[Symbol.iterator] === "function" &&
    typeof map.get === "function"
  )
    return [...map.entries()];
  if (Array.isArray(map)) return map;
  return String(map);
}

// A virtual clock shared by Date, setTimeout and setInterval. advance() fires due
// callbacks in (time, insertion) order, running any callbacks they schedule.
class Clock {
  constructor(start) {
    this.now = start;
    this.seq = 1;
    this.timers = new Map();
  }
  setTimeout(fn, delay = 0) {
    const id = this.seq++;
    this.timers.set(id, {
      id,
      time: this.now + Math.max(0, delay),
      fn,
      interval: null,
    });
    return id;
  }
  setInterval(fn, delay = 0) {
    const id = this.seq++;
    const interval = Math.max(1, delay);
    this.timers.set(id, { id, time: this.now + interval, fn, interval });
    return id;
  }
  clear(id) {
    this.timers.delete(id);
  }
  advance(ms) {
    const target = this.now + ms;
    let guard = 0;
    for (;;) {
      let next = null;
      for (const timer of this.timers.values()) {
        if (timer.time > target) continue;
        if (
          next === null ||
          timer.time < next.time ||
          (timer.time === next.time && timer.id < next.id)
        )
          next = timer;
      }
      if (next === null) break;
      if (++guard > 1000000) throw new Error("timer loop did not settle");
      this.now = next.time;
      if (next.interval == null) this.timers.delete(next.id);
      else next.time = this.now + next.interval;
      next.fn();
    }
    this.now = target;
  }
  pending() {
    return [...this.timers.values()].map((timer) => ({
      id: timer.id,
      time: timer.time,
      interval: timer.interval,
    }));
  }
}

function makeVirtualDate(clock) {
  const RealDate = Date;
  return class VirtualDate extends RealDate {
    constructor(...args) {
      if (args.length === 0) super(clock.now);
      else super(...args);
    }
    static now() {
      return clock.now;
    }
  };
}

// Records every render call the app makes. getTextWidth is a deterministic model
// of the font metrics (the exact numbers belong to the firmware; a plain-C port
// compares structure here and pixels by screenshot — see scripts/goldens/README).
class RecordingRender {
  constructor(log, options) {
    this.log = log;
    this.width = options.width;
    this.height = options.height;
    this.round = Boolean(options.round);
    this.metrics =
      options.metrics ||
      ((text, font) =>
        Math.round(text.length * (font && font.size ? font.size : 18) * 0.55));
    this.Font = class Font {
      constructor(family, size) {
        this.family = family;
        this.size = size;
      }
    };
  }
  makeColor(...args) {
    const rgb =
      args.length === 1 && Array.isArray(args[0]) ? args[0].slice() : args.slice();
    const value = colorString(rgb);
    this.log.push(["makeColor", value]);
    return value;
  }
  getTextWidth(text, font) {
    const value = this.metrics(String(text), font);
    this.log.push(["getTextWidth", String(text), fontKey(font), value]);
    return value;
  }
  drawText(text, font, color, x, y) {
    this.log.push(["drawText", String(text), fontKey(font), color, x, y]);
  }
  drawLine(x0, y0, x1, y1, color, width) {
    this.log.push(["drawLine", x0, y0, x1, y1, color, width]);
  }
  drawCircle(color, x, y, r, from, to) {
    this.log.push(["drawCircle", color, x, y, r, from, to]);
  }
  fillRectangle(color, x, y, w, h) {
    this.log.push(["fillRectangle", color, x, y, w, h]);
  }
  begin(...args) {
    this.log.push(["begin", ...args]);
  }
  end() {
    this.log.push(["end"]);
  }
}

// Builds a face and its recording host. Options:
//   screen:  "emery" | "gabbro" | {width,height,round}
//   now:     virtual clock start (ms)
//   metrics: custom getTextWidth(text, font)
//   battery: sample() return value, or null for a sensor that throws
function createFace(variant, options = {}) {
  if (!VARIANTS.includes(variant)) throw new Error(`Unknown variant: ${variant}`);
  const screenOptions =
    typeof options.screen === "string"
      ? SCREENS[options.screen]
      : options.screen || SCREENS.emery;
  if (!screenOptions) throw new Error(`Unknown screen: ${options.screen}`);

  const source = assemble(variant);
  const log = [];
  const clock = new Clock(options.now == null ? 1700000000000 : options.now);
  const render = new RecordingRender(log, {
    ...screenOptions,
    metrics: options.metrics,
  });

  const host = {
    vibes: [],
    light: [],
    exits: [],
    nativeCalls: [],
    storage: new Map(),
    listeners: [],
    writes: [], // [key, value] pairs per successful write
    writeCount: 0,
    failNextWrites: 0,
    inboxEntries: [],
    messageInstances: [],
    speaker: options.speaker !== false,
    quietTime: Boolean(options.quietTime),
    battery: options.battery === undefined ? { percent: 100 } : options.battery,
    connected: options.connected !== false,
  };

  function Poco() {
    return render;
  }

  function Message(messageOptions) {
    host.messageInstances.push(this);
    this.options = messageOptions;
    this.closed = false;
    this.close = () => {
      this.closed = true;
    };
    this.read = () => host.inboxEntries;
    this.write = (map) => {
      host.writeCount += 1;
      if (host.failNextWrites > 0) {
        host.failNextWrites -= 1;
        throw new Error("write failed");
      }
      host.writes.push(serializeWrite(map));
    };
  }

  // The app logs "Connected: …" on every checkConnection; keep test output clean
  // unless LUPED_DEBUG is set.
  const quietConsole = options.debug ? console : { ...console, log() {}, trace() {} };

  const context = {
    console: quietConsole,
    Poco,
    Message,
    Battery: class Battery {
      sample() {
        if (host.battery == null) throw new Error("no sensor");
        return host.battery;
      }
    },
    Accelerometer: class Accelerometer {
      constructor() {}
    },
    Button: class Button {
      constructor() {}
    },
    Pebble: {},
    Vibes: {
      pattern: (p) => host.vibes.push(["pattern", p]),
      cancel: () => host.vibes.push(["cancel"]),
      shortPulse: () => host.vibes.push(["shortPulse"]),
      longPulse: () => host.vibes.push(["longPulse"]),
      doublePulse: () => host.vibes.push(["doublePulse"]),
    },
    Natives: {
      findPebbleBeep: () => host.nativeCalls.push(["findPebbleBeep"]),
      findPebbleQuiet: () => host.nativeCalls.push(["findPebbleQuiet"]),
      speakerAvailable: () => host.speaker,
      alarmBeep: () => host.nativeCalls.push(["alarmBeep"]),
      quietTime: () => host.quietTime,
    },
    watch: {
      connected: { app: true },
      light: (on) => host.light.push(on),
      exit: (reason) => host.exits.push(reason),
      addEventListener: (event, callback) => host.listeners.push([event, callback]),
    },
    screen: {
      get round() {
        return render.round;
      },
      set round(value) {
        render.round = Boolean(value);
      },
    },
    localStorage: {
      getItem: (key) => (host.storage.has(key) ? host.storage.get(key) : null),
      setItem: (key, value) => host.storage.set(key, String(value)),
    },
    setTimeout: (fn, delay) => clock.setTimeout(fn, delay),
    setInterval: (fn, delay) => clock.setInterval(fn, delay),
    clearInterval: (id) => clock.clear(id),
  };
  context.Date = makeVirtualDate(clock);
  vm.createContext(context);

  const instrumented = source.replace(
    "new CrimsonBearWatchface().start();",
    "globalThis.Face = CrimsonBearWatchface;"
  );
  vm.runInContext(instrumented, context);

  const api = {
    variant,
    context,
    face: new context.Face(),
    log,
    render,
    clock,
    host,
    // Vibes / hardware convenience accessors.
    get vibes() {
      return host.vibes;
    },
    get light() {
      return host.light;
    },
    get exits() {
      return host.exits;
    },
    get nativeCalls() {
      return host.nativeCalls;
    },
    get writes() {
      return host.writes;
    },
    // Run start() and let any zero-delay renders run.
    start() {
      api.face.start();
      api.clock.advance(0);
    },
    // Invoke every recorded listener for an event (minutechange, secondchange,
    // connected, willFocus, resize), as global.js would.
    fire(event, arg) {
      for (const [name, callback] of host.listeners) if (name === event) callback(arg);
    },
    // Deliver phone messages: set the inbox and run the current Message's
    // onReadable, as Alloy would.
    receive(entries) {
      host.inboxEntries = entries;
      const message = host.messageInstances[host.messageInstances.length - 1];
      if (message && message.options.onReadable) message.options.onReadable();
    },
    onWritable() {
      const message = host.messageInstances[host.messageInstances.length - 1];
      if (message && message.options.onWritable) message.options.onWritable();
    },
    onSuspend() {
      const message = host.messageInstances[host.messageInstances.length - 1];
      if (message && message.options.onSuspend) message.options.onSuspend();
    },
    clearLog() {
      log.length = 0;
    },
    reset() {
      log.length = 0;
      host.vibes.length = 0;
      host.light.length = 0;
      host.exits.length = 0;
      host.nativeCalls.length = 0;
      host.writes.length = 0;
      host.writeCount = 0;
    },
  };
  return api;
}

// Freezes a value as a golden under scripts/goldens/<name>.json. Set
// UPDATE_GOLDENS=1 to rewrite; missing files are written and reported.
//
// The value is JSON round-tripped first: objects returned from the vm context
// carry that realm's Object.prototype, which deepStrictEqual would flag even when
// the data is identical.
function golden(name, value) {
  fs.mkdirSync(GOLDEN_DIR, { recursive: true });
  const file = path.join(GOLDEN_DIR, `${name}.json`);
  const actual = JSON.parse(JSON.stringify(value));
  const text = `${JSON.stringify(actual, null, 2)}\n`;
  if (process.env.UPDATE_GOLDENS === "1" || !fs.existsSync(file)) {
    fs.writeFileSync(file, text);
    return { created: true, file };
  }
  const expected = JSON.parse(fs.readFileSync(file, "utf8"));
  assert.deepStrictEqual(
    actual,
    expected,
    `${name}: behaviour changed; run UPDATE_GOLDENS=1 npm test to review and refresh ${file}`
  );
  return { created: false, file };
}

module.exports = {
  ROOT,
  TEMPLATE,
  GOLDEN_DIR,
  VARIANTS,
  SCREENS,
  assemble,
  loadConfig,
  createFace,
  golden,
  Clock,
  RecordingRender,
  colorString,
  fontKey,
};
