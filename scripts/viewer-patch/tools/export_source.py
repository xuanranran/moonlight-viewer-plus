"""Export a reproducible full patch plus a code-only patch for future upstream versions."""
from pathlib import Path
from xml.etree import ElementTree as ET
import argparse
import subprocess
import json
import hashlib

root=Path(__file__).resolve().parent.parent
parser=argparse.ArgumentParser()
parser.add_argument("repo",type=Path)
args=parser.parse_args()
info=json.loads((root/"build"/"manifest.json").read_text(encoding="utf-8"))
base,viewer=info["base"],info["viewer"]
source=root/"source"
source.mkdir(exist_ok=True)
def git(*argv):
    return subprocess.check_output(["git","-C",str(args.repo.resolve()),*argv])

def translations(data):
    return {(ctx.findtext("name"), msg.findtext("source")):msg.findtext("translation")
            for ctx in ET.fromstring(data).findall("context") for msg in ctx.findall("message")}

def diff(*paths):
    return git("diff","--no-ext-diff","--no-renames","--full-index","--binary",base,viewer,"--",*paths)

candidates=git("diff","--name-only",base,viewer).decode().splitlines()
if any(not p.startswith(("app/","moonlight-common-c/","docs/viewer","README","scripts/build-viewer.ps1"))
       or p.endswith((".ini",".pem",".key",".exe",".log",".dll")) or "/tests/" in p for p in candidates):
    raise SystemExit("Unreviewed paths in the requested patch range")
(source/"ViewerPlus.full.patch").write_bytes(diff())
(source/"ViewerPlus.code.patch").write_bytes(diff("app","moonlight-common-c","scripts/build-viewer.ps1",":(exclude)app/languages/*"))
messages={}
for lang in ["zh_CN","zh_TW"]:
    path="app/languages/qml_"+lang+".ts"
    before=translations(git("show",base+":"+path))
    after=translations(git("show",viewer+":"+path))
    if not set(before.items()).issubset(set(after.items())):
        raise SystemExit("An existing upstream translation changed. Review the language diff before exporting.")
    messages[lang]=[{"context":c,"source":s,"translation":t} for (c,s),t in after.items() if (c,s) not in before]
    print(lang, len(messages[lang]),"new strings")
(source/"translations.json").write_text(json.dumps(messages,indent=2,ensure_ascii=False)+"\n",encoding="utf-8")
gitlinks={row.split("\t")[1]:row.split()[2] for row in git("ls-tree","-r",base).decode().splitlines()
          if row.startswith("160000 ")}
manifest={"base":base,"viewer":viewer,"tree":git("rev-parse",viewer+"^{tree}").decode().strip(),
          "version":info["version"],"modules":gitlinks,"files":{name:hashlib.sha256((source/name).read_bytes()).hexdigest()
          for name in ["ViewerPlus.full.patch","ViewerPlus.code.patch","translations.json"]}}
(source/"source.json").write_text(json.dumps(manifest,indent=2)+"\n",encoding="utf-8")
print("Full patch",len(candidates),"files")
