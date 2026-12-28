"""Create a read-only-source, side-by-side patch from known upstream builds and a clean Viewer+ ZIP."""
import argparse
import ctypes as ct
from ctypes import wintypes as win
import hashlib
import io
import json
import os
from pathlib import Path, PurePosixPath
import re
import zipfile

ROOT = Path(__file__).resolve().parent.parent
BUILD = ROOT / "build"
MAIN = "MoonlightViewerPlus.exe"
FOLDERS = {"EasyTier-Strict", "iconengines", "imageformats", "multimedia", "networkinformation",
           "platforms", "qml", "styles", "tls", "translations"}
CORE = {MAIN, "moonlight-clipboard-helper.exe", "LICENSE", "portable.dat", "gamecontrollerdb.txt"}


class DeltaInput(ct.Structure):
    _fields_ = [("data", ct.c_void_p), ("length", ct.c_size_t), ("editable", win.BOOL)]

    def __init__(self, data=b""):
        super().__init__()
        if data:
            self.keep = ct.create_string_buffer(data)
            self.data = ct.addressof(self.keep)
            self.length = len(data)


class DeltaOutput(ct.Structure):
    _fields_ = [("data", ct.c_void_p), ("length", ct.c_size_t)]


def create_delta(source, target):
    dll = ct.WinDLL(str(Path(os.environ["SystemRoot"]) / "System32" / "msdelta.dll"), use_last_error=True)
    dll.CreateDeltaB.argtypes = [ct.c_int64] * 3 + [DeltaInput] * 5 + [ct.c_void_p, win.DWORD, ct.POINTER(DeltaOutput)]
    dll.CreateDeltaB.restype = win.BOOL
    dll.ApplyDeltaB.argtypes = [ct.c_int64, DeltaInput, DeltaInput, ct.POINTER(DeltaOutput)]
    dll.ApplyDeltaB.restype = win.BOOL
    dll.DeltaFree.argtypes = [ct.c_void_p]
    dll.DeltaFree.restype = win.BOOL
    buf, out = DeltaOutput(), DeltaOutput()
    # File-type 1 is raw byte data. The released package also pins full SHA-256 values.
    if not dll.CreateDeltaB(1, 0, 0, DeltaInput(source), DeltaInput(target), DeltaInput(),
                            DeltaInput(), DeltaInput(), None, 0, ct.byref(buf)):
        raise ct.WinError(ct.get_last_error())
    try:
        delta = ct.string_at(buf.data, buf.length)
        if not dll.ApplyDeltaB(0, DeltaInput(source), DeltaInput(delta), ct.byref(out)):
            raise ct.WinError(ct.get_last_error())
        try:
            if ct.string_at(out.data, out.length) != target:
                raise RuntimeError("MSDelta round-trip mismatch")
        finally:
            dll.DeltaFree(out.data)
    finally:
        dll.DeltaFree(buf.data)
    return delta


def sha(data):
    return hashlib.sha256(data).hexdigest()


def clean(name):
    path = PurePosixPath(name)
    if not name or path.is_absolute() or "\\" in name or str(path) != name or ".." in path.parts or ":" in name:
        return False
    if len(path.parts) == 1:
        return name in CORE or path.suffix.lower() == ".dll"
    return path.parts[0] in FOLDERS and (path.suffix.lower() in {".dll", ".qmltypes", ".qml", ".png", ".qm", ".txt"}
                                          or path.name in {"qmldir", "easytier-core.exe"})


def add(archive, name, data):
    item = zipfile.ZipInfo(name, (2026, 1, 1, 0, 0, 0))
    item.compress_type = zipfile.ZIP_DEFLATED
    archive.writestr(item, data, compresslevel=8)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--stock", required=True, type=Path, action="append", help="Repeat for additional supported EXEs.")
    parser.add_argument("--target", required=True, type=Path, help="Clean Viewer+ release ZIP, never a live profile.")
    parser.add_argument("--version", required=True)
    parser.add_argument("--revision", type=int, default=1)
    parser.add_argument("--base", required=True)
    parser.add_argument("--viewer", required=True)
    args = parser.parse_args()
    if not re.fullmatch(r"\d+\.\d+\.\d+\.\d+", args.version) or not 1<=args.revision<=999:
        raise SystemExit("Version must have four numeric parts")
    if not all(re.fullmatch(r"[0-9a-f]{40}", h) for h in [args.base,args.viewer]):
        raise SystemExit("Use full Git commit IDs")
    BUILD.mkdir(exist_ok=True)
    stock = [p.resolve(strict=True) for p in args.stock]
    binaries = [p.read_bytes() for p in stock]
    if not all(b[:2] == b"MZ" for b in binaries) or len({sha(b) for b in binaries}) != len(binaries):
        raise SystemExit("Invalid or duplicate input executables")
    rows = []
    used = set()
    with zipfile.ZipFile(args.target) as viewer, zipfile.ZipFile(BUILD / "payload.zip", "w") as pack:
        prefix = viewer.namelist()[0].split("/", 1)[0] + "/"
        if not prefix.startswith("Moonlight-ViewerPlus-"):
            raise SystemExit("Expected the clean portable Viewer+ export")
        target = viewer.read(prefix + MAIN)
        if not target.startswith(b"MZ") or target in binaries:
            raise SystemExit("Invalid target")
        for idx, base in enumerate(binaries):
            delta = create_delta(base, target)
            add(pack, "delta/" + sha(base), delta)
            print("MSDelta", idx + 1, "round-trip OK", len(delta), "bytes", flush=True)
        for item in sorted(viewer.namelist()):
            name = item[len(prefix):]
            if not item.startswith(prefix) or not clean(name) or name.lower() in used:
                raise SystemExit("Unsupported entry in target archive")
            used.add(name.lower())
            data = viewer.read(item)
            if name == MAIN:
                mode = "D"
            # MSI installs use the system VC runtime. Include app-local copies
            # even when the stock portable archive happens to provide them.
            elif name not in {"portable.dat", "gamecontrollerdb.txt"} and not re.fullmatch(
                    r"(?:concrt|msvcp|vccorlib|vcruntime)140.*\.dll", name, re.I) and all(
                    (p.parent/name).is_file() and (p.parent/name).read_bytes() == data for p in stock):
                mode = "C"
            else:
                mode = "E"
                if name == "portable.dat" and data:
                    raise SystemExit("Portable marker must be empty")
                add(pack, "files/" + name, data)
            rows.append("\t".join((mode, str(len(data)), sha(data), name)))
        if not {s.lower() for s in CORE}.issubset(used):
            raise SystemExit("Missing runtime files")
        add(pack, "files.tsv", ("\n".join(rows) + "\n").encode("utf-8"))
    meta = {
        "version":args.version, "revision":args.revision, "base":args.base, "viewer":args.viewer,
        "targetHash":sha(target), "supported":[sha(b) for b in binaries],
        "payloadHash":sha((BUILD/"payload.zip").read_bytes()),
        "fileCount":len(rows), "copiedCount":sum(s.startswith("C\t") for s in rows)
    }
    (BUILD/"manifest.json").write_text(json.dumps(meta,indent=2)+"\n",encoding="ascii")
    lines=["namespace MoonlightPatch { internal static class Release {"]
    for key in ["version","base","viewer","targetHash","payloadHash"]:
        lines.append('internal const string %s = "%s";' % (key[0].upper()+key[1:],meta[key]))
    lines.append("internal const int Count = %d;" % len(rows))
    lines.append("internal const int Revision = %d;" % args.revision)
    lines.append("internal static readonly string[] Supported = {"+", ".join('"'+v+'"' for v in meta["supported"])+"};")
    (BUILD/"Release.cs").write_text("\n".join(lines+["}}"]),encoding="ascii")
    print(json.dumps(meta,indent=2))
    print("Payload bytes", (BUILD/"payload.zip").stat().st_size)


if __name__ == "__main__":
    main()
