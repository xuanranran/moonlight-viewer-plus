"""Check Viewer+ against a local upstream revision. Only optional new workspaces receive edits."""
from pathlib import Path
import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from xml.etree import ElementTree as ET
from xml.sax.saxutils import escape

KIT = Path(__file__).resolve().parent
META = json.loads((KIT/"source.json").read_text(encoding="utf-8"))
LANG = json.loads((KIT/"translations.json").read_text(encoding="utf-8"))
ENV = {k:v for k,v in os.environ.items() if k not in {
    "GIT_DIR","GIT_INDEX_FILE","GIT_WORK_TREE","GIT_OBJECT_DIRECTORY","GIT_COMMON_DIR","GIT_ALTERNATE_OBJECT_DIRECTORIES"}}
ENV.update({"GIT_TERMINAL_PROMPT":"0","LC_ALL":"C","GIT_OPTIONAL_LOCKS":"0"})

def git(repo,*args,env=None,check=True):
    return subprocess.run(["git","-C",str(repo),"-c","core.autocrlf=false","-c","core.hooksPath=NUL",
                           "-c","advice.detachedHead=false",*map(str,args)],capture_output=True,check=check,env=env or ENV)

def output(repo,*args,env=None):
    return git(repo,*args,env=env).stdout.decode("utf-8").strip()

def merge_language(data, add):
    text=data.decode("utf-8")
    tree=ET.fromstring(data)
    table={(ct.findtext("name"),m.findtext("source")):m.findtext("translation")
           for ct in tree.findall("context") for m in ct.findall("message")}
    groups={}
    for m in add:
        key=m["context"],m["source"]
        if key in table:
            if table[key] != m["translation"]: raise ValueError("translation-differs")
            continue
        groups.setdefault(m["context"],[]).append(m)
    nl="\r\n" if "\r\n" in text else "\n"
    for context,messages in groups.items():
        existing=re.search(r"<name>\s*"+re.escape(context)+r"\s*</name>",text)
        if not existing:
            end=text.rindex("</TS>")
            text=text[:end]+"    <context>"+nl+"        <name>"+context+"</name>"+nl+"    </context>"+nl+text[end:]
            existing=re.search(r"<name>\s*"+re.escape(context)+r"\s*</name>",text)
        end=text.index("</context>",existing.end())
        if not text[text.rfind("\n",0,end)+1:end].strip():
            end=text.rfind("\n",0,end)+1
        lines=[]
        for msg in messages:
            lines.extend(("        <message>","            <source>"+escape(msg["source"])+"</source>",
                          "            <translation>"+escape(msg["translation"])+"</translation>","        </message>"))
        text=text[:end]+nl.join(lines)+nl+text[end:]
    ET.fromstring(text)
    return text.encode("utf-8")

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repo",type=Path,required=True,help="Local Moonlight V+ git checkout")
    parser.add_argument("--ref",required=True,help="Local upstream ref, tag or full commit")
    parser.add_argument("--report",type=Path,help="New local diagnostic JSON. Never includes paths to your computer.")
    parser.add_argument("--prepare",type=Path,help="Prepare an isolated copy in a new directory")
    parser.add_argument("--lrelease",type=Path,help="Qt lrelease.exe for regenerating the two translation resources")
    parser.add_argument("--full",action="store_true",help="Reproduce the exact Viewer+ source commit on its original base")
    a=parser.parse_args()
    for name,expected in META["files"].items():
        if Path(name).name!=name or hashlib.sha256((KIT/name).read_bytes()).hexdigest()!=expected:
            raise SystemExit("A source patch input changed. Re-export the patch set.")
    repo=a.repo.resolve(strict=True)
    sha=output(repo,"rev-parse","--verify","--end-of-options",a.ref+"^{commit}")
    if a.full and sha!=META["base"]:
        raise SystemExit("The exact patch is restricted to its original base. Use the code patch for other versions.")
    if a.report and (a.report.exists() or a.report.suffix.lower()!=".json"):
        raise SystemExit("Choose a new .json report file")
    if a.prepare:
        dest=a.prepare.resolve()
        if dest.exists() or dest.is_relative_to(repo):
            raise SystemExit("Use a new directory outside your upstream checkout")
    patch=KIT/("ViewerPlus.full.patch" if a.full else "ViewerPlus.code.patch")
    raw=patch.read_bytes().decode("utf-8")
    files=re.findall(r"^diff --git a/(\S+) b/\S+$",raw,re.M)
    result={"tool":"Moonlight Viewer+ source check","target":sha,"base":META["base"],"fork":META["viewer"],
            "patch":patch.name,"source_file_count":len(files),"conflicting_files":[],"module_changes":[],"language_count":{},
            "prepared":False,"compiled":False}
    with tempfile.TemporaryDirectory(prefix="mlv-index-") as tmp:
        env=dict(ENV,GIT_INDEX_FILE=str(Path(tmp)/"index"))
        git(repo,"read-tree",sha,env=env)
        check=git(repo,"apply","--cached","--check","--whitespace=nowarn",patch,env=env,check=False)
        if check.returncode:
            errors=check.stderr.decode("utf-8","replace").replace("\\","/")
            result["conflicting_files"]=[name for name in files if name in errors] or ["patch-context"]
        modules=output(repo,"ls-tree","-r",sha).splitlines()
        current={row.split("\t")[1]:row.split()[2] for row in modules if row.startswith("160000 ")}
        result["module_changes"]=[name for name,oid in META["modules"].items() if current.get(name)!=oid]
    merged={}
    if not a.full:
        for lang,entries in LANG.items():
            name="app/languages/qml_"+lang+".ts"
            try:
                merged[name]=merge_language(git(repo,"show",sha+":"+name).stdout,entries)
                result["language_count"][lang]=len(entries)
            except (ET.ParseError,ValueError,subprocess.CalledProcessError):
                result["conflicting_files"].append(name)
    result["status"]="conflict" if result["conflicting_files"] else ("review-modules" if result["module_changes"] else "applicable")
    if a.prepare and result["status"]=="applicable":
        tool=None
        if not a.full:
            tool=str(a.lrelease.resolve(strict=True)) if a.lrelease else shutil.which("lrelease")
            if not tool:raise SystemExit("Pass --lrelease for a prepared build")
        # A new, detached git checkout. The source checkout and index stay untouched.
        dest.mkdir(parents=True,exist_ok=False)
        git(dest,"init","-q")
        git(dest,"config","core.autocrlf","false")
        git(dest,"fetch","--quiet","--no-tags","--no-recurse-submodules","--depth=1",repo.as_uri(),sha)
        git(dest,"checkout","-q","--detach",sha)
        git(dest,"apply","--index","--check","--whitespace=nowarn",patch)
        git(dest,"apply","--index","--whitespace=nowarn",patch)
        for name,data in merged.items():
            path=dest/name
            if not path.resolve().is_relative_to(dest):raise ValueError("translation path")
            path.write_bytes(data)
            subprocess.run([tool,str(path)],cwd=dest,check=True,capture_output=True)
            git(dest,"add","--",name,str(Path(name).with_suffix(".qm")).replace("\\","/"))
        result["tree"]=output(dest,"write-tree")
        if a.full and result["tree"]!=META["tree"]:
            raise ValueError("unexpected tree")
        result["prepared"]=True
    data=json.dumps(result,ensure_ascii=False,indent=2)+"\n"
    if a.report:
        with a.report.open("x",encoding="utf-8") as f:f.write(data)
    print(data,end="")
    return {"applicable":0,"conflict":2,"review-modules":3}[result["status"]]

if __name__=="__main__":
    try: sys.exit(main())
    except subprocess.CalledProcessError as exc:
        sys.exit("Git or Qt operation failed (exit %s). Verify the local ref, toolchain and clean destination."%exc.returncode)
