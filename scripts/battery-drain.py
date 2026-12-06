#!/usr/bin/env python3
"""Battery drain of the Luped watchface from Loop's device log.

The watchface sends hourly diagnostics (index 2 is the battery %), and Loop
logs each as a "Watch diagnostics" entry. This reads those entries from a copy
of Loop's Documents/DeviceLog/Storage.sqlite, splits them into discharge runs
(a new run starts whenever the battery rises, i.e. after charging) and fits a
straight line to each run, which is less sensitive to the 1 % steps than
first-minus-last.

  scripts/battery-drain.py <DeviceLog dir or Storage.sqlite> [--series] [--since YYYY-MM-DD]
  scripts/battery-drain.py --pull <dest dir> --device <devicectl id> --app <Loop bundle id>

--pull copies the log from the phone first (xcrun devicectl, phone unlocked
and on the same network or cable). Each run lists the watchface start IDs it
spans: a reinstall (JS <-> C) starts a new ID, so compare runs by build.
Only battery and timing are read; no glucose data is printed.
"""
import argparse
import datetime as dt
import os
import re
import sqlite3
import subprocess
import sys

FILES = ["Storage.sqlite", "Storage.sqlite-shm", "Storage.sqlite-wal"]
LINE = re.compile(r"^\s*(\d+):\s+(-?\d+)")


def pull(dest, device, app):
    os.makedirs(dest, exist_ok=True)
    for f in FILES:
        r = subprocess.run(
            ["xcrun", "devicectl", "device", "copy", "from", "--device", device,
             "--domain-type", "appDataContainer", "--domain-identifier", app,
             "--source", f"Documents/DeviceLog/{f}", "--destination", os.path.join(dest, f)],
            capture_output=True, text=True)
        if r.returncode != 0 and f == "Storage.sqlite":
            sys.exit(f"copy failed: {r.stderr.strip() or r.stdout.strip()}")


def samples(db):
    con = sqlite3.connect(db)
    out = {}
    for (msg,) in con.execute("select ZMESSAGE from ZENTRY where ZMESSAGE like 'Watch diagnostics%'"):
        fields = {}
        for line in msg.splitlines():
            m = LINE.match(line)
            if m:
                fields[int(m.group(1))] = int(m.group(2))
        if fields.get(0) == 2 and 1 in fields and 2 in fields:
            out[fields[1]] = (fields[2], fields.get(4))  # watch clock -> (battery, start id)
    con.close()
    return sorted((t, b, s) for t, (b, s) in out.items())


def runs(points):
    cur = []
    for p in points:
        if cur and p[1] > cur[-1][1]:
            yield cur
            cur = []
        cur.append(p)
    if cur:
        yield cur


def slope_per_day(run):
    xs = [(t - run[0][0]) / 86_400_000 for t, _, _ in run]
    ys = [b for _, b, _ in run]
    n = len(xs)
    mx, my = sum(xs) / n, sum(ys) / n
    sxx = sum((x - mx) ** 2 for x in xs)
    return None if sxx == 0 else -sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / sxx


def when(ms):
    return dt.datetime.fromtimestamp(ms / 1000).strftime("%Y-%m-%d %H:%M")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("log", nargs="?")
    ap.add_argument("--pull")
    ap.add_argument("--device")
    ap.add_argument("--app")
    ap.add_argument("--since")
    ap.add_argument("--series", action="store_true")
    ap.add_argument("--window", type=float, default=24,
                    help="also fit only the first N hours of each run, so runs of different length compare fairly (default 24)")
    a = ap.parse_args()
    if a.pull:
        if not (a.device and a.app):
            sys.exit("--pull needs --device and --app")
        pull(a.pull, a.device, a.app)
        a.log = a.pull
    if not a.log:
        ap.error("give the DeviceLog directory or --pull")
    db = os.path.join(a.log, "Storage.sqlite") if os.path.isdir(a.log) else a.log
    pts = samples(db)
    if a.since:
        cut = dt.datetime.fromisoformat(a.since).timestamp() * 1000
        pts = [p for p in pts if p[0] >= cut]
    if not pts:
        sys.exit("no watch diagnostics found")
    if a.series:
        for t, b, s in pts:
            print(f"{when(t)}  {b:3d} %  start {s}")
        print()
    w = a.window
    print(f"{'from':16}  {'to':16}  {'hours':>6}  {'battery':>9}  {'%/day':>6}  {'days/100%':>9}  {'first ' + format(w, 'g') + ' h':>10}  starts")
    for r in runs(pts):
        hours = (r[-1][0] - r[0][0]) / 3_600_000
        if hours < 6 or len(r) < 4:
            continue
        rate = slope_per_day(r)
        starts = len({s for _, _, s in r if s is not None})
        days = f"{100 / rate:9.1f}" if rate and rate > 0 else f"{'-':>9}"
        head = [p for p in r if p[0] - r[0][0] <= w * 3_600_000]
        early = slope_per_day(head) if hours >= w * 0.9 and len(head) >= 4 else None
        early = f"{early:10.2f}" if early is not None else f"{'-':>10}"
        flag = "" if hours >= 48 else "  (short: under 2 days)"
        print(f"{when(r[0][0])}  {when(r[-1][0])}  {hours:6.1f}  {r[0][1]:3d}→{r[-1][1]:3d} %  "
              f"{rate:6.2f}  {days}  {early}  {starts}{flag}")


if __name__ == "__main__":
    main()
