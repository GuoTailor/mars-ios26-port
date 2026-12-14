#!/usr/bin/env python3
"""Assemble the trimmed iOS 26 root tree that fits mars' RAM (<= ~6.9 GB,
compressed by mkapfs -z), from extracted OS/SystemOS volumes.

usage: mars-ios26-ramroot.py OS_TREE SYSOS_TREE OUT_TREE

- OS_TREE is the extracted OS volume (7zz x 094-54256-108.dmg ...),
  SYSOS_TREE the extracted SystemOS cryptex (dyld shared caches).
- Files are hard-linked where the filesystems allow, else copied.
- The dyld shared caches go to System/Library/Caches/com.apple.dyld,
  the DriverKit cache and the .symbols file are left out.
- Big ML models, asset catalogs, localizations and Applications are
  skipped; the rest of System/usr/bin/sbin/private/Library is kept.
"""
import os
import shutil
import sys

SKIP_DIR_MARKERS = (
    '/Assets/', '/MLModels/', '/Resources/Assets/', '/SystemSearch/',
    '/VisualLookUp.framework/', '/AppleDepth.framework/', '/MediaAnalysis.framework/',
    '/CoreSceneUnderstanding.framework/', '/SFSymbols.framework/',
)
SKIP_PREFIX = (
    'System/DriverKit/',
    'System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e.symbols',
    'System/Library/Fonts/',
    'System/Library/PreinstalledAssetsV2/',
)
SKIP_TOP = ('Applications', 'usr/standalone', 'usr/share')
BIG = 32 << 20
COPY_LIMIT = 24 << 20


def keep(rel, size):
    if any(rel.startswith(p) for p in SKIP_PREFIX):
        return False
    if any(m in '/' + rel for m in SKIP_DIR_MARKERS):
        return False
    if rel.startswith(SKIP_TOP):
        return False
    if size > BIG:
        return False
    if rel.endswith(('.dSYM', '.hwx', '.mlmodelc', '.bundle/Assets.car')):
        return False
    return True


def walk(src, dst, rel=''):
    for name in os.listdir(src):
        s = os.path.join(src, name)
        r = os.path.join(rel, name) if rel else name
        d = os.path.join(dst, name)
        st = os.lstat(s)
        if os.path.isdir(s):
            if keep(r + '/', 0):
                os.makedirs(d, exist_ok=True)
                walk(s, d, r)
        elif os.path.islink(s):
            if keep(r, 0):
                t = os.readlink(s)
                if not os.path.lexists(d):
                    os.symlink(t, d)
        elif os.path.isfile(s):
            if keep(r, st.st_size):
                if not os.path.exists(d):
                    try:
                        os.link(s, d)
                    except OSError:
                        shutil.copy2(s, d)


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    os_tree, sysos_tree, out = sys.argv[1:]
    os.makedirs(out, exist_ok=True)
    walk(os_tree, out)
    caches = os.path.join(out, 'System/Library/Caches/com.apple.dyld')
    os.makedirs(caches, exist_ok=True)
    src = os.path.join(sysos_tree, 'System/Library/Caches/com.apple.dyld')
    for name in os.listdir(src):
        if name.endswith('.symbols') or 'DriverKit' in name:
            continue
        s, d = os.path.join(src, name), os.path.join(caches, name)
        if not os.path.exists(d):
            try:
                os.link(s, d)
            except OSError:
                shutil.copy2(s, d)


if __name__ == '__main__':
    main()
