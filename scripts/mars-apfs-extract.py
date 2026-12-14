#!/usr/bin/env python3
"""Extract selected paths from an APFS container image using hackios-mars'
pure-Python reader (tools/apfs/apfs.py), preserving mode/owner/symlinks.

usage: mars-apfs-extract.py APFS_PY IMAGE OUTDIR ROOT1 [ROOT2 ...]

Each ROOT is an absolute path inside the volume ("/System", "/usr", ...).
Skips the big things a RAM bring-up root does not need (ML models, asset
catalogs, localizations, Applications, fonts).
"""
import importlib.util
import os
import stat
import sys

SKIP_PREFIX = (
    '/System/DriverKit/',
    '/System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e.symbols',
    '/System/Library/Fonts/',
    '/System/Library/PreinstalledAssetsV2/',
    '/Applications/',
    '/usr/standalone/',
    '/usr/share/',
)
SKIP_MARKERS = (
    '/Assets/', '/MLModels/', '/Resources/Assets/', '/SystemSearch/',
    '/VisualLookUp.framework/', '/AppleDepth.framework/',
    '/MediaAnalysis.framework/', '/CoreSceneUnderstanding.framework/',
    '/SFSymbols.framework/',
)
BIG = 64 << 20


def keep(path, size, dt):
    if any(path.startswith(p) for p in SKIP_PREFIX):
        return False
    if any(m in path + '/' for m in SKIP_MARKERS):
        return False
    if path.endswith(('.hwx', '.dSYM')):
        return False
    if dt == 8 and size > BIG:          # regular file
        return False
    return True


def main():
    if len(sys.argv) < 5:
        sys.exit(__doc__)
    spec = importlib.util.spec_from_file_location('apfs', sys.argv[1])
    apfs = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(apfs)
    image, out = sys.argv[2], sys.argv[3]
    c = apfs.Container(image)
    v = apfs.pick_volume(c, None)
    seen = set()

    for root in sys.argv[4:]:
        hit = v.lookup(root.rstrip('/') or '/')
        if hit is None:
            print('missing:', root)
            continue
        first = True
        for p, name, fid, dt in apfs.walk(v, hit[0], root.rstrip('/')):
            ino = v.inode(fid)
            dest = os.path.join(out, p.lstrip('/'))
            if not keep(p, ino.size, dt):
                continue
            if p in seen:
                continue
            seen.add(p)
            try:
                if dt == 4:
                    os.makedirs(dest, exist_ok=True)
                elif dt == 10:          # symlink
                    os.makedirs(os.path.dirname(dest), exist_ok=True)
                    target = ino.contents().decode('utf-8', 'surrogateescape')
                    if os.path.lexists(dest):
                        os.unlink(dest)
                    os.symlink(target, dest)
                else:
                    os.makedirs(os.path.dirname(dest), exist_ok=True)
                    data = ino.contents()
                    with open(dest, 'wb') as f:
                        f.write(data)
                if dt != 10:
                    os.chmod(dest, stat.S_IMODE(ino.mode))
                    try:
                        os.chown(dest, ino.owner, ino.group)
                    except OSError:
                        pass
            except OSError as e:
                print('skip', p, e)
        print('done', root)
    c.close()


if __name__ == '__main__':
    main()
