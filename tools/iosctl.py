#!/usr/bin/env python3
"""iosctl.py: host control of the running iOS guest through the loader USB link.

While the kernel runs on the phone's other cores, the xnuloader core keeps the
fastboot channel alive.  Commands go in through the loader's "oem sh TEXT"
(kernel mail box, kern.annibale.cmd, run by /usr/libexec/annagent); output
comes back as "AGENT <seq> ..." lines in the kernel log ("oem log"), and live
screenshots come from "oem screenshot" (the kernel publishes its panel frame
through loader_live.screen).

Usage:
  iosctl.py sh "ls /"        run a command in the guest and print its output
  iosctl.py push local rem   push a file (<= 16 MB) into the guest at path rem
  iosctl.py shot out.png     take a screenshot (live panel frame) -> PNG
  iosctl.py log [pattern]    fetch the kernel log snapshot (optionally grep)
  iosctl.py stop             ask the kernel to return to the loader (oem stop)

Environment: FASTBOOT (path to fastboot), FASTBOOT_SERIAL (optional -s serial).
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

FASTBOOT = os.environ.get('FASTBOOT') or shutil.which('fastboot') or 'fastboot'
SERIAL = os.environ.get('FASTBOOT_SERIAL')
AGENT_RE = re.compile(r'^AGENT (\d+) ([SOER])(?: (.*))?$', re.M)


def fb(args, timeout=30):
    cmd = [FASTBOOT]
    if SERIAL:
        cmd += ['-s', SERIAL]
    cmd += args
    try:
        p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout)
        return p.returncode, p.stdout.decode('utf-8', 'replace')
    except subprocess.TimeoutExpired as exc:
        out = exc.stdout.decode('utf-8', 'replace') if exc.stdout else ''
        return 124, out + '\n(timeout)'


def fetch_log(tempdir=None):
    """fastboot oem log -> get_staged -> text.  Returns '' when the log is unreachable."""
    fd, path = tempfile.mkstemp(prefix='ioslog-', suffix='.txt')
    os.close(fd)
    try:
        rc, out = fb(['oem', 'log'], timeout=20)
        if rc != 0:
            return ''
        rc, out = fb(['get_staged', path], timeout=60)
        if rc != 0:
            return ''
        with open(path, 'rb') as f:
            return f.read().decode('utf-8', 'replace')
    finally:
        try:
            os.unlink(path)
        except OSError:
            pass


def parse_agent(log):
    """{seq: {'S':bool, 'E':str|None, 'O':[lines]}} plus max_seq and ready.
    The loader's log ring keeps older runs, so only lines from the last annagent
    startup ('AGENT 0 R annagent ready') onward belong to the current run."""
    marker = 'AGENT 0 R annagent ready'
    at = log.rfind(marker)
    if at >= 0:
        log = log[at:]
    seqs = {}
    ready = False
    for m in AGENT_RE.finditer(log):
        seq = int(m.group(1))
        tag = m.group(2)
        text = m.group(3) or ''
        if tag == 'R':
            ready = True
            continue
        d = seqs.setdefault(seq, {'S': False, 'E': None, 'O': []})
        if tag == 'S':
            d['S'] = True
        elif tag == 'O':
            d['O'].append(text.rstrip('\r'))
        elif tag == 'E':
            d['E'] = text.strip()
    return seqs, ready


def cmd_sh(command, timeout=30.0):
    if len(command.encode()) > 118:
        print('command too long for the 120-byte loader mailbox (max 118 bytes)', file=sys.stderr)
        return 2
    log = fetch_log()
    seqs, _ = parse_agent(log)
    before = max(seqs) if seqs else 0
    rc, out = fb(['oem', 'sh', command], timeout=15)
    if rc != 0 or 'FAILED' in out or 'FAIL' in out:
        print('oem sh failed: ' + out.strip(), file=sys.stderr)
        return 1
    deadline = time.time() + timeout
    seen = {}
    while time.time() < deadline:
        log = fetch_log()
        seqs, _ = parse_agent(log)
        candidates = [s for s, d in seqs.items() if s > before and d['S']]
        if candidates:
            seq = max(candidates)
            seen = seqs[seq]
            if seen['E'] is not None:
                for line in seen['O']:
                    print(line)
                status = seen['E']
                if status != 'rc=0':
                    print('(%s)' % status, file=sys.stderr)
                m = re.match(r'rc=(\d+)', status)
                return int(m.group(1)) if m else 0
        time.sleep(0.5)
    print('timeout waiting for annagent', file=sys.stderr)
    return 1


def _oem_sh(command):
    rc, out = fb(['oem', 'sh', command], timeout=15)
    return rc == 0 and 'FAIL' not in out


def wake_screen():
    """Wake a sleeping phone with the side button, then swipe up to unlock."""
    _oem_sh('button 1')
    time.sleep(0.8)
    _oem_sh('swipe 562 2350 562 600 12 8')
    time.sleep(1.5)


def _fetch_raw_screen():
    rc, out = fb(['oem', 'screenshot'], timeout=20)
    if rc != 0 or 'OKAY' not in out:
        return None, 'oem screenshot failed: ' + out.strip()
    rc, out = fb(['getvar', 'screen'], timeout=15)
    m = re.search(r'screen:\s*(\d+)\s+(\d+)\s+(\d+)', out)
    if not m:
        return None, 'no screen geometry: ' + out.strip()
    width, height, stride = int(m.group(1)), int(m.group(2)), int(m.group(3))
    fd, raw = tempfile.mkstemp(prefix='iosscreen-', suffix='.raw')
    os.close(fd)
    rc, out = fb(['get_staged', raw], timeout=60)
    if rc != 0:
        try:
            os.unlink(raw)
        except OSError:
            pass
        return None, 'get_staged failed: ' + out.strip()
    return (raw, width, height, stride), ''


def cmd_shot(path):
    for attempt in (0, 1):
        res, err = _fetch_raw_screen()
        if res is None:
            print(err, file=sys.stderr)
            return 1
        raw, width, height, stride = res
        try:
            with open(raw, 'rb') as f:
                data = f.read()
            black = len(data) > 0 and data.count(0) == len(data)
            if black and attempt == 0:
                wake_screen()
                continue
            if black:
                print('screen is off (black frame)', file=sys.stderr)
            fb2png = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'fb2png.py')
            subprocess.run([sys.executable, fb2png, raw, path, str(width), str(height), str(stride)], check=True)
        finally:
            try:
                os.unlink(raw)
            except OSError:
                pass
        return 0
    return 1


def cmd_push(local, remote, timeout=120.0):
    """Send a file to the guest: "oem push" arms the loader's inbox, fastboot stage
    downloads into it, then annagent's "pull REMOTE" writes it to disk."""
    if not os.path.isfile(local):
        print('no such file: ' + local, file=sys.stderr)
        return 1
    size = os.path.getsize(local)
    if size == 0 or size > (16 << 20):
        print('file size %d: the loader inbox holds 1..16777216 bytes' % size, file=sys.stderr)
        return 2
    if len(('pull ' + remote).encode()) > 118:
        print('remote path too long for the 120-byte loader mailbox', file=sys.stderr)
        return 2
    rc, out = fb(['oem', 'push'], timeout=15)
    if rc != 0 or 'OKAY' not in out:
        print('oem push failed: ' + out.strip(), file=sys.stderr)
        return 1
    rc, out = fb(['stage', local], timeout=600)
    if rc != 0 or 'FAILED' in out or 'OKAY' not in out:
        print('stage failed: ' + out.strip(), file=sys.stderr)
        return 1
    return cmd_sh('pull ' + remote, timeout=timeout)


def cmd_log(pattern=None):
    log = fetch_log()
    if not log:
        print('no log (is the loader up?)', file=sys.stderr)
        return 1
    if pattern:
        rx = re.compile(pattern)
        for line in log.splitlines():
            if rx.search(line):
                print(line)
    else:
        sys.stdout.write(log)
    return 0


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    cmd = sys.argv[1]
    if cmd == 'sh' and len(sys.argv) >= 3:
        return cmd_sh(' '.join(sys.argv[2:]))
    if cmd == 'push' and len(sys.argv) == 4:
        return cmd_push(sys.argv[2], sys.argv[3])
    if cmd == 'shot' and len(sys.argv) == 3:
        return cmd_shot(sys.argv[2])
    if cmd == 'log':
        return cmd_log(sys.argv[2] if len(sys.argv) > 2 else None)
    if cmd == 'stop':
        rc, out = fb(['oem', 'stop'], timeout=15)
        sys.stdout.write(out)
        return rc
    print(__doc__)
    return 2


if __name__ == '__main__':
    sys.exit(main())
