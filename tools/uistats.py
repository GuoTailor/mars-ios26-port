#!/usr/bin/env python3
"""Summarize a ui-fps desktop run: periods, copy latency, stalls, slow turns, GPU averages."""
import importlib.util, json, os, re, statistics, sys

def load_uifps():
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'ui-fps.py')
    spec = importlib.util.spec_from_file_location('uifps', path)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m

def pct(arr, q):
    if not arr:
        return None
    return round(sorted(arr)[min(len(arr) - 1, int(len(arr) * q))] / 1000.0, 2)

def main(outdir):
    u = load_uifps()
    log = open(os.path.join(outdir, 'desktop.log'), encoding='utf-8', errors='replace').read()
    meta = json.load(open(os.path.join(outdir, 'desktop.meta.json')))
    since = meta.get('since_us', 0)
    res = u.analyze_log(log, 120.0, 90.0, since)
    agg = u.aggregate(res['periods'])
    for k in ('moving', 'post_release', 'all'):
        s = agg[k]
        if s:
            print(f'{k}: {s["fps"]:.1f}fps 1b={s["one_beat_pct"]:.1f}% 2b={s["two_beat_pct"]:.1f}% '
                  f'p50/p95/max={s["p50_ms"]:.2f}/{s["p95_ms"]:.2f}/{s["max_ms"]:.2f}ms '
                  f'25+={s["over_25ms"]} 50+={s["over_50ms"]}')
    print('first latch p50:', agg.get('first_latch_ms_p50'))
    for i, p in enumerate(res['periods']):
        mv = p['moving']
        print(f'  #{i} {p["duration_ms"]}ms moves={p["moves"]} first={p["first_latch_ms"]}ms '
              f'moving={mv["fps"] if mv else None}fps({mv["one_beat_pct"] if mv else "-"}%1b) '
              f'gpu={p["gpu_submits"]} words={p["gpu_words_med"]} q={p["gpu_q_us_med"]}us')
    tail = log[meta['pre_len']:]
    sv = [(int(m.group(1)), int(m.group(2)), int(m.group(4))) for m in re.finditer(
        r'tl: v (\d+) ready (\d+) shown (\d+) done (\d+)', tail)]
    st = {}
    for m in re.finditer(r'tl: s (\d+) (\d+) (\d+) (\w+) at (\d+)', tail):
        st[int(m.group(1))] = int(m.group(5))
    rows = [(st[n], r - st[n], d - r) for n, r, d in sv if n in st]
    print('swap n', len(rows), 's->ready', [pct([x[1] for x in rows], q) for q in (0.5, 0.9, 0.99)],
          'copy', [pct([x[2] for x in rows], q) for q in (0.5, 0.9, 0.99)])
    stalls = [int(x) for x in re.findall(r'tl: t (\d+)', tail)]
    aa = [int(m.group(4)) for m in re.finditer(r'tl: a (\d+) (\d+) (\d+) (\d+)', tail)]
    print('stalls', len(stalls), 'over25', sum(x >= 25 for x in stalls), 'max', max(stalls) if stalls else None,
          '| turns>10ms', sum(x > 10000 for x in aa), 'max', max(aa) if aa else None)
    for l in tail.splitlines():
        if re.search(r'AnnibaleGPU: .*worked|AnnibaleGPU: \d+ submissions', l):
            print(' ', l[:200])

if __name__ == '__main__':
    main(sys.argv[1])
