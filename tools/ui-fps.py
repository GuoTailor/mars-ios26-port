#!/usr/bin/env python3
"""Measure 120 Hz UI gesture frame rates on a running mars iOS guest.

Adapted from hackios-redmi-k90-annibale tools/k90auto/ui-fps.py for the mars
port's control channel (iosctl.py + /private/var/tmp/anntouch).  The guest
must be running with touch_lat=1 (tl: p, tl: l, tl: s, tl: v, tl: Q lines in
the kernel log).

Usage:
  python3 tools/ui-fps.py [--out DIR] [--scenes desktop,applib,nc,cc]
                           [--swipe-rounds 3] [--pull-rounds 4] [--pages 2]
                           [--no-shots] [--json]
  python3 tools/ui-fps.py --analyze DIR [--json]

Scenes mirror the K90 baseline:
  desktop  0.85,0.55 <-> 0.15,0.55 in 400 ms, 3 rounds
  applib   two page swipes, then 0.5,0.78 <-> 0.5,0.25/0.75 450 ms, 3 rounds
  nc       pull 0.3,0.005 -> 0.3,0.75 450 ms, close 0.5,0.995 -> 0.5,0.45 250 ms
  cc       pull 0.9,0.005 -> 0.9,0.70 450 ms, close as nc
"""
import argparse
import bisect
import json
import math
import os
import re
import sys
import time
from collections import Counter

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

MAX_SH_BYTES = 118
ANTOUCH = "/private/var/tmp/anntouch"
ALL_SCENES = ("desktop", "applib", "nc", "cc")
SCENE_NAMES = {
    "desktop": "desktop page swipe",
    "applib": "App Library scroll",
    "nc": "notification centre",
    "cc": "control centre",
}

P_RE = re.compile(r"^tl: p (\d+) (\d+) (\d+) (\d+) at (\d+)", re.M)
LATCH_RE = re.compile(r"^tl: l (\d+) at (\d+) frame (\d+) source ctl_flush", re.M)
Q_RE = re.compile(r"^tl: Q (\d+) (\S+) at (\d+): (\d+) buffers, (\d+) big, (\d+) words", re.M)
QTOOK_RE = re.compile(r"^tl: q (\d+) took (\d+)", re.M)


def anntouch_cmd(args):
    cmd = f"exec {ANTOUCH} {args}"
    if len(cmd.encode()) > MAX_SH_BYTES:
        raise ValueError(f"anntouch command exceeds {MAX_SH_BYTES} bytes: {cmd!r}")
    return cmd


def build_scene(scene, swipe_rounds, pull_rounds, pages):
    """Return (setup, steps) where each step is (label, cmd_args, duration_ms, settle_ms)."""
    if scene == "desktop":
        left = "swipe 0.85 0.55 0.15 0.55 400"
        right = "swipe 0.15 0.55 0.85 0.55 400"
        steps = []
        for _ in range(swipe_rounds):
            steps.append(("left", left, 400, 800))
            steps.append(("right", right, 400, 800))
        return [], steps
    if scene == "applib":
        setup = [("page", "swipe 0.85 0.55 0.15 0.55 250", 250, 900) for _ in range(pages)]
        up = "swipe 0.5 0.78 0.5 0.25 450"
        down = "swipe 0.5 0.35 0.5 0.75 450"
        steps = []
        for _ in range(swipe_rounds):
            steps.append(("up", up, 450, 800))
            steps.append(("down", down, 450, 800))
        return setup, steps
    if scene == "nc":
        pull = "swipe 0.3 0.005 0.3 0.75 450"
        close = "swipe 0.5 0.995 0.5 0.45 250"
    elif scene == "cc":
        pull = "swipe 0.9 0.005 0.9 0.70 450"
        close = "swipe 0.5 0.995 0.5 0.45 250"
    else:
        raise ValueError(f"unknown scene: {scene}")
    steps = []
    for _ in range(pull_rounds):
        steps.append(("pull", pull, 450, 800))
        steps.append(("close", close, 250, 800))
    return [], steps


def ensure_awake(iosctl):
    """Wake and unlock with the same sequence as devctl.py when the log says the panel is blanked."""
    log = iosctl.fetch_log() or ""
    state = screen_state(log)
    if state == "on":
        return state
    iosctl._oem_sh("button 1")
    for _ in range(20):
        time.sleep(0.3)
        if screen_state(iosctl.fetch_log() or "") == "on":
            break
    time.sleep(0.5)
    iosctl._oem_sh("swipe 562 2350 562 600 12 8")
    time.sleep(2.5)
    return screen_state(iosctl.fetch_log() or "")


def screen_state(log):
    ev = []
    for line in log.splitlines():
        m = re.search(r"MiniIOMobileFramebuffer: swap #(\d+): surfaces in layers 0x([0-9a-f]+)", line)
        if m:
            ev.append((int(m.group(1)), "on" if int(m.group(2), 16) != 0 else "off"))
        m = re.search(r"P34: swap (\d+) took the bottom layer away", line)
        if m:
            ev.append((int(m.group(1)), "off"))
    if not ev:
        return None
    mx = max(n for n, _ in ev)
    states = {st for n, st in ev if n == mx}
    return "on" if "on" in states and "off" not in states else ("off" if "off" in states else None)


def run_live(iosctl, out_dir, scenes, args):
    os.makedirs(out_dir, exist_ok=True)
    results = {}
    for scene in scenes:
        state = ensure_awake(iosctl)
        print(f"[{scene}] screen {state}", flush=True)
        setup, steps = build_scene(scene, args.swipe_rounds, args.pull_rounds, args.pages)
        for _, cmd, ms, settle in setup:
            iosctl._oem_sh(anntouch_cmd(cmd))
            time.sleep((ms + settle) / 1000.0)
        pre = iosctl.fetch_log() or ""
        stamps = [int(x) for x in re.findall(
            r"^(?:tl: (?:l \d+ at|Q \d+ \S+ at|p \d+ \d+ \d+ \d+ at|s \d+ \d+ \d+ \S+ at)|tl: v \d+ ready) (\d{9,11})",
            pre, re.M)]
        since_us = max(stamps) if stamps else 0
        for label, cmd, ms, settle in steps:
            ok = iosctl._oem_sh(anntouch_cmd(cmd))
            if not ok:
                print(f"[{scene}] oem sh refused {cmd}", file=sys.stderr)
            time.sleep((ms + settle) / 1000.0)
        log = iosctl.fetch_log() or ""
        # keep the scene log and the tail before it for baseline context
        with open(os.path.join(out_dir, f"{scene}.log"), "w", encoding="utf-8") as f:
            f.write(log)
        with open(os.path.join(out_dir, f"{scene}.meta.json"), "w", encoding="utf-8") as f:
            json.dump({"steps": [s[0] for s in steps], "pre_len": len(pre), "log_len": len(log),
                       "since_us": since_us}, f)
        results[scene] = log
    return results


def summarize_beats(beats, beat_us):
    if not beats:
        return None
    ordered = sorted(beats)
    total = len(ordered)
    seconds = sum(ordered) * beat_us / 1e6
    q = lambda p: ordered[math.ceil(p * total) - 1] * beat_us / 1e3
    return {
        "intervals": total,
        "seconds": round(seconds, 3),
        "fps": round(total / seconds, 1),
        "one_beat_pct": round(100.0 * ordered.count(1) / total, 1),
        "two_beat_pct": round(100.0 * ordered.count(2) / total, 1),
        "three_plus_pct": round(100.0 * sum(1 for b in ordered if b >= 3) / total, 1),
        "p50_ms": round(q(0.50), 2),
        "p95_ms": round(q(0.95), 2),
        "max_ms": round(q(1.00), 2),
        "over_25ms": sum(b * beat_us >= 25000 for b in ordered),
        "over_50ms": sum(b * beat_us >= 50000 for b in ordered),
    }


def parse_periods(log):
    samples = sorted({(int(m.group(5)), int(m.group(1)), int(m.group(2)), int(m.group(3)), int(m.group(4)))
                      for m in P_RE.finditer(log)})
    periods, down = [], {}
    for at, typ, finger, x, y in samples:
        if typ == 1:
            down[finger] = (at, (x, y), [])
        elif typ == 2 and finger in down:
            start, pos, moved = down[finger]
            if pos != (x, y):
                moved.append(at)
                down[finger] = (start, (x, y), moved)
        elif typ == 3 and finger in down:
            start, _, moved = down.pop(finger)
            periods.append({"start": start, "end": at, "moved": moved})
    return sorted(periods, key=lambda p: p["start"]), samples


def analyze_log(log, hz=120.0, pause_ms=90.0, since_us=0):
    beat_us = 1e6 / hz
    pause_us = pause_ms * 1000.0
    periods, samples = parse_periods(log)
    periods = [p for p in periods if p["start"] >= since_us]
    samples = [s for s in samples if s[0] >= since_us]
    latch = {}
    for m in LATCH_RE.finditer(log):
        if int(m.group(2)) >= since_us:
            latch[int(m.group(1))] = (int(m.group(2)), int(m.group(3)))
    latches = sorted((t, n) for n, (t, frame) in latch.items())
    latch_t = [t for t, _ in latches]
    qtimes = {int(m.group(1)): int(m.group(2)) for m in QTOOK_RE.finditer(log)}
    gpu = sorted((int(m.group(3)), int(m.group(1)), m.group(2), int(m.group(4)), int(m.group(6)))
                 for m in Q_RE.finditer(log) if int(m.group(3)) >= since_us)

    def beats_between(t0, t1):
        i0 = bisect.bisect_left(latch_t, t0)
        i1 = bisect.bisect_right(latch_t, t1)
        out = []
        for i in range(max(1, i0), i1):
            ta, na = latches[i - 1]
            tb, nb = latches[i]
            if ta < t0 or tb > t1 or na not in latch or nb not in latch:
                continue
            df = (latch[nb][1] - latch[na][1]) & 0xffffffff
            obs = tb - ta
            if df == 0 or abs(df * beat_us - obs) > beat_us + obs * 0.01:
                continue
            out.append((ta, tb, df))
        return out

    periods_out = []
    for p in periods:
        st, en, moved = p["start"], p["end"], p["moved"]
        moving = []
        for ta, tb, df in beats_between(st, en):
            j = bisect.bisect_right(moved, ta)
            if j < len(moved) and moved[j] <= tb:
                moving.append(df)
        post = []
        prev = None
        for t, n in latches:
            if t <= en:
                continue
            if t - (prev[0] if prev else t) >= pause_us:
                break
            if prev is not None:
                df = (latch[n][1] - latch[prev[1]][1]) & 0xffffffff
                obs = t - prev[0]
                if df and abs(df * beat_us - obs) <= beat_us + obs * 0.01:
                    post.append(df)
            prev = (t, n)
        during = [t for t, _ in latches if st <= t <= en]
        first = (during[0] - st) / 1000.0 if during else None
        g = [(ts, who, nb, words, qtimes.get(fid)) for ts, fid, who, nb, words in gpu
             if st <= ts <= en]
        periods_out.append({
            "start_us": st,
            "end_us": en,
            "duration_ms": round((en - st) / 1000.0, 1),
            "moves": len(moved),
            "moving": summarize_beats(moving, beat_us),
            "post_release": summarize_beats(post, beat_us),
            "all": summarize_beats(moving + post, beat_us),
            "first_latch_ms": round(first, 2) if first is not None else None,
            "gpu_submits": len(g),
            "gpu_who": dict(Counter(x[1] for x in g)),
            "gpu_q_us_med": sorted(x[4] for x in g if x[4] is not None)[len(g) // 2] if g else None,
            "gpu_words_med": sorted(x[3] for x in g)[len(g) // 2] if g else None,
            "moving_list": moving,
            "post_list": post,
        })
    return {
        "touch_periods": len(periods),
        "samples": len(samples),
        "latches": len(latches),
        "periods": periods_out,
    }


def aggregate(periods):
    moving, post, allb = [], [], []
    firsts = []
    for p in periods:
        moving += p["moving_list"]
        post += p["post_list"]
        allb += p["moving_list"] + p["post_list"]
        if p["first_latch_ms"] is not None:
            firsts.append(p["first_latch_ms"])
    res = {
        "moving": summarize_beats(moving, 1e6 / 120.0),
        "post_release": summarize_beats(post, 1e6 / 120.0),
        "all": summarize_beats(allb, 1e6 / 120.0),
    }
    if firsts:
        fs = sorted(firsts)
        res["first_latch_ms_p50"] = round(fs[len(fs) // 2], 2)
    return res


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out")
    ap.add_argument("--analyze")
    ap.add_argument("--scenes", default=",".join(ALL_SCENES))
    ap.add_argument("--swipe-rounds", type=int, default=3)
    ap.add_argument("--pull-rounds", type=int, default=4)
    ap.add_argument("--pages", type=int, default=2)
    ap.add_argument("--hz", type=float, default=120.0)
    ap.add_argument("--pause-ms", type=float, default=90.0)
    ap.add_argument("--no-shots", action="store_true")
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args()
    if args.analyze:
        out_dir = args.analyze
        scenes = [s for s in ALL_SCENES if os.path.exists(os.path.join(out_dir, s + ".log"))]
    else:
        import iosctl
        out_dir = args.out or os.path.join(os.getcwd(), "ui-fps-out")
        scenes = [s for s in args.scenes.split(",") if s]
        run_live(iosctl, out_dir, scenes, args)
    report = {}
    for scene in scenes:
        path = os.path.join(out_dir, scene + ".log")
        with open(path, encoding="utf-8", errors="replace") as f:
            log = f.read()
        since_us = 0
        meta_path = os.path.join(out_dir, scene + ".meta.json")
        if os.path.exists(meta_path):
            with open(meta_path, encoding="utf-8") as f:
                since_us = int(json.load(f).get("since_us", 0))
        res = analyze_log(log, args.hz, args.pause_ms, since_us)
        agg = aggregate(res["periods"])
        report[scene] = {"name": SCENE_NAMES.get(scene, scene), **res, "summary": agg}
    if args.json:
        print(json.dumps(report, indent=2, ensure_ascii=False))
        return 0
    for scene, r in report.items():
        s = r["summary"]
        def fmt(st):
            if not st:
                return "   n/a"
            return (f"{st['fps']:6.1f} fps 1b={st['one_beat_pct']:5.1f}% 2b={st['two_beat_pct']:5.1f}% "
                    f"p50/p95/max={st['p50_ms']:.2f}/{st['p95_ms']:.2f}/{st['max_ms']:.2f}ms "
                    f"25+={st['over_25ms']} 50+={st['over_50ms']}")
        print(f"== {scene} ({r['name']}): {r['touch_periods']} touch periods, {r['latches']} latches")
        print(f"  moving:  {fmt(s['moving'])}")
        if s.get("first_latch_ms_p50") is not None:
            print(f"  first latch p50: {s['first_latch_ms_p50']} ms")
        print(f"  post:    {fmt(s['post_release'])}")
        print(f"  all:     {fmt(s['all'])}")
        for i, p in enumerate(r["periods"]):
            mv = p["moving"]
            print(f"    #{i} {p['duration_ms']}ms moves={p['moves']} first={p['first_latch_ms']}ms "
                  f"moving={mv['fps'] if mv else None}fps({mv['one_beat_pct'] if mv else '-'}%1b) "
                  f"gpu={p['gpu_submits']} words={p['gpu_words_med']} q={p['gpu_q_us_med']}us")
    return 0


if __name__ == "__main__":
    sys.exit(main())
