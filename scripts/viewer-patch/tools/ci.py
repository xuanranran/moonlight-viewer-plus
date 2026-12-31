"""Package and test artifacts exclusively on a GitHub-hosted Windows runner."""
from pathlib import Path
import hashlib
import json
import os
import shutil
import subprocess
import sys
import zipfile

if os.environ.get("GITHUB_ACTIONS") != "true" or os.environ.get("RUNNER_OS") != "Windows":
    raise SystemExit("Use the Viewer+ Windows x64 workflow")

root = Path(os.environ["GITHUB_WORKSPACE"])
temp = Path(os.environ["RUNNER_TEMP"])
kit = Path(__file__).resolve().parent.parent
out = root / "artifacts"
version = os.environ["CI_VERSION"]
revision = os.environ["VIEWER_REVISION"]
base = os.environ["VIEWER_BASE"]
stock = temp / "stock" / "Moonlight.exe"
manager = kit / "build" / "MoonlightPatchManager.exe"


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def python(script, *args):
    subprocess.run([sys.executable, "-I", str(kit / script), *map(str, args)], cwd=root, check=True)


def prepare():
    archive = temp / "stock.zip"
    url = f"https://github.com/qiin2333/moonlight-qt/releases/download/v{version}/Moonlight-VPlus-Portable-x64-{version}.zip"
    subprocess.run(["curl.exe", "-fsSL", "--retry", "3", "--retry-all-errors", "-o", str(archive), url], check=True)
    if digest(archive) != os.environ["STOCK_SHA256"]:
        raise SystemExit("Upstream archive checksum mismatch")
    with zipfile.ZipFile(archive) as z:
        for name in z.namelist():
            if not (stock.parent / name).resolve().is_relative_to(stock.parent.resolve()):
                raise SystemExit("Invalid input entry")
        z.extractall(stock.parent)
    if digest(stock) != os.environ["STOCK_EXE_SHA256"]:
        raise SystemExit("Upstream executable checksum mismatch")
    commit = subprocess.check_output(["git", "log", "-1", "--format=%H", "--", "app",
                                      "moonlight-common-c", "scripts/build-viewer.ps1"], cwd=root).decode().strip()
    python("tools/make_patch.py", "--stock", stock, "--target", out / f"Moonlight-VPlus-{version}-R{revision}-Windows-x64.zip",
           "--version", version + ".0", "--revision", revision, "--base", base, "--viewer", commit)
    python("tools/export_source.py", root)
    shutil.copyfile(root / "LICENSE", kit / "source" / "UPSTREAM-LICENSE.txt")
    python("source/adapt.py", "--repo", root, "--ref", base)


def verify():
    info = json.loads((kit / "build" / "manifest.json").read_text(encoding="utf-8"))
    # Test installation and reversible restoration on the pinned official
    # runtime. Neither the user's installed files nor their settings are inputs.
    trial = temp / "patch-verification"
    shutil.copytree(stock.parent,trial)
    exe = trial / "Moonlight.exe"
    original = digest(stock)
    def invoke(mode):
        subprocess.run([str(manager),mode,str(exe)],check=True,timeout=300)
    invoke("--apply")
    backup = trial / f"Moonlight.{version}.0.original.bak"
    if digest(backup) != original:
        raise SystemExit("Patch did not preserve a verified stock backup")
    if digest(exe) != info["targetHash"] or digest(stock) != original:
        raise SystemExit("Patch did not match expected program")
    invoke("--apply")
    if digest(exe) != info["targetHash"]:
        raise SystemExit("Repeated application changed the program")
    result = subprocess.run([str(exe), "--version"], cwd=trial, capture_output=True, timeout=45)
    result.check_returncode()
    print("Cloud-built Moonlight on original runtime",result.stdout.decode("utf-8","replace").strip())
    invoke("--restore")
    if digest(exe) != original or digest(stock) != original or digest(backup) != original:
        raise SystemExit("Original restore mismatch")
    print("PASS apply twice, start and restore the original program")
    info.update(buildCommit=os.environ["GITHUB_SHA"], runId=os.environ["GITHUB_RUN_ID"], managerSha256=digest(manager))
    (out / "build-info.json").write_text(json.dumps(info, indent=2) + "\n", encoding="utf-8")
    with zipfile.ZipFile(out / f"Moonlight-PatchManager-{version}-R{revision}-x64.zip","w",8) as z:
        for path in [manager, kit / "使用说明.md",root / "LICENSE"]:
            z.write(path, path.name)
    with zipfile.ZipFile(out / f"Moonlight-PatchSource-{version}-R{revision}.zip","w",8) as z:
        for path in sorted((kit / "source").iterdir()):
            if path.is_file() and path.suffix in {".cmd",".py",".ps1",".txt",".md",".patch",".json"}:
                z.write(path,path.name)
    sums = "".join(digest(path)+"  "+path.name+"\n" for path in sorted(out.iterdir()) if path.suffix in {".zip",".json"})
    (out/"SHA256SUMS.txt").write_text(sums,encoding="ascii")
    print(sums)


if __name__ == "__main__":
    {"prepare":prepare, "verify":verify}[sys.argv[1]]()
