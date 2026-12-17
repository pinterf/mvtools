# Makes the macOS "filesonly" package (.tar.xz) of the MVTools2 plugins, in the layout of the AviSynth+ macOS
# packages (usr/local/...), for build_release.bat. make_macos_pkg.py makes the installer (.pkg) from it.
#
#   python -I make_macos_package.py --source <repo root> --dylibs <folder of the universal dylibs>
#          --out <file.tar.xz> --top <folder name in the archive>
#
# Contents:
#   usr/local/lib/avisynth/libmvtools2.dylib, libdepan.dylib, libdepanestimate.dylib   (the AviSynth+ plugin folder)
#   usr/local/share/doc/mvtools2/...   CHANGELOG.md, README.md, README_depans.txt, the html documentation
#   gpl.txt                            (the installer shows it as the license)
# Python's tarfile writes it: mode 755 for the libraries, 644 for the rest, owner root (a 7z does not keep modes).
import argparse
import io
import os
import sys
import tarfile
import time

DYLIBS = ("libmvtools2.dylib", "libdepan.dylib", "libdepanestimate.dylib")
DOC_FILES = ("CHANGELOG.md", "README.md", "README_depans.txt")
DOC_DIRS = ("Documentation", "Doc_Depan", "Doc_DepanEstimate")


def add(tar, name, data, mode, mtime):
    info = tarfile.TarInfo(name)
    info.size = len(data)
    info.mode = mode
    info.mtime = mtime
    info.uid = info.gid = 0
    info.uname = info.gname = "root"
    tar.addfile(info, io.BytesIO(data))


def add_dir(tar, name, mtime):
    info = tarfile.TarInfo(name)
    info.type = tarfile.DIRTYPE
    info.mode = 0o755
    info.mtime = mtime
    info.uid = info.gid = 0
    info.uname = info.gname = "root"
    tar.addfile(info)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--source", required=True, help="repository root (documentation)")
    ap.add_argument("--dylibs", required=True, help="folder of the universal dylibs (out/macOS/universal)")
    ap.add_argument("--out", required=True)
    ap.add_argument("--top", required=True, help="top folder in the archive, e.g. mvtools-2.7.50-macOS")
    a = ap.parse_args()
    now = int(time.time())
    files = []  # (archive path, data, mode)
    for n in DYLIBS:
        p = os.path.join(a.dylibs, n)
        if not os.path.isfile(p):
            sys.exit("missing: " + p)
        files.append(("usr/local/lib/avisynth/" + n, open(p, "rb").read(), 0o755))
    doc = "usr/local/share/doc/mvtools2/"
    for n in DOC_FILES:
        files.append((doc + n, open(os.path.join(a.source, n), "rb").read(), 0o644))
    for d in DOC_DIRS:
        root = os.path.join(a.source, d)
        for dirpath, _, names in os.walk(root):
            for n in sorted(names):
                rel = os.path.relpath(os.path.join(dirpath, n), a.source).replace("\\", "/")
                files.append((doc + rel, open(os.path.join(dirpath, n), "rb").read(), 0o644))
    files.append(("gpl.txt", open(os.path.join(a.source, "Documentation", "gpl.txt"), "rb").read(), 0o644))
    # every folder, parents first
    dirs = set()
    for path, _, _ in files:
        parts = path.split("/")[:-1]
        for i in range(1, len(parts) + 1):
            dirs.add("/".join(parts[:i]))
    with tarfile.open(a.out, "w:xz", format=tarfile.PAX_FORMAT) as tar:
        add_dir(tar, a.top, now)
        for d in sorted(dirs):
            add_dir(tar, a.top + "/" + d, now)
        for path, data, mode in sorted(files):
            add(tar, a.top + "/" + path, data, mode, now)
    print("%s: %d files" % (a.out, len(files)))


if __name__ == "__main__":
    main()
