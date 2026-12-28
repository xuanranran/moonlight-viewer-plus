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
    commit = subprocess.check_output(["git", "log", "-1", "--format=%H", "--", "app",
                                      "moonlight-common-c", "scripts/build-viewer.ps1"], cwd=root).decode().strip()
    python("tools/make_patch.py", "--stock", stock, "--target", out / f"Moonlight-ViewerPlus-{version}-Windows-x64.zip",
           "--version", version + ".0", "--revision", revision, "--base", base, "--viewer", commit)
    python("tools/export_source.py", root)
    shutil.copyfile(root / "LICENSE", kit / "source" / "UPSTREAM-LICENSE.txt")
    python("source/adapt.py", "--repo", root, "--ref", base)


def verify():
    trial = temp / "patch-verification"
    report = temp / "verification.txt"
    result = subprocess.run([str(manager), "--generate", str(stock), str(trial), str(report)], timeout=300)
    if report.exists():
        print(report.read_text(encoding="utf-8"))
    result.check_returncode()
    info = json.loads((kit / "build" / "manifest.json").read_text(encoding="utf-8"))
    if digest(trial / "MoonlightViewerPlus.exe") != info["targetHash"] or digest(stock) != info["supported"][0]:
        raise SystemExit("Round-trip validation failed")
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
