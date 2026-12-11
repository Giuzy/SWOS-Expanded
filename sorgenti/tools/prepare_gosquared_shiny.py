#!/usr/bin/env python3
"""Offline verification and candidate atlas. No network; no source overwrite."""
import argparse, hashlib, json
from pathlib import Path
from PIL import Image

def git_blob(data):
    return hashlib.sha1(b"blob "+str(len(data)).encode()+b"\0"+data).hexdigest()

def load_tile(path):
    with Image.open(path) as src:
        if src.format!="PNG" or src.size!=(64,64):
            raise ValueError(f"{path}: expected 64x64 PNG")
        tile=src.convert("RGBA")
    if not tile.getchannel("A").getbbox():
        raise ValueError(f"{path}: transparent tile")
    return tile

def main():
    p=argparse.ArgumentParser()
    p.add_argument("source",type=Path)
    p.add_argument("--custom",type=Path,required=True)
    p.add_argument("--audit",action="store_true")
    p.add_argument("--output",type=Path)
    a=p.parse_args()
    m=json.loads(Path(__file__).with_name("gosquared_shiny64_manifest.json").read_text(encoding="utf-8"))
    tiles={}; missing=[]; invalid=[]
    for name in list(m["source"]["files"])+m["customRequired"]:
        custom=name.startswith("custom/")
        path=(a.custom if custom else a.source)/Path(name).name
        if not path.is_file():
            missing.append(name); continue
        try:
            if not custom:
                info=m["source"]["files"][name]; data=path.read_bytes()
                if len(data)!=info["size"] or git_blob(data)!=info["gitBlob"]:
                    raise ValueError(f"{name}: source hash mismatch")
            tiles[name]=load_tile(path)
        except (OSError,ValueError) as e:
            invalid.append(str(e))
    print(json.dumps({"originalsVerified":sum(not n.startswith("custom/") for n in tiles),
        "customPresent":sum(n.startswith("custom/") for n in tiles),
        "missing":missing,"invalid":invalid},indent=2))
    if missing or invalid: raise SystemExit(2)
    if a.audit: return
    if not a.output: p.error("--output required unless --audit")
    names=sorted(tiles); slots={name:i for i,name in enumerate(names)}
    atlas=Image.new("RGBA",(1024,64*((len(names)+15)//16)))
    rects=[]
    for i,name in enumerate(names):
        im=tiles[name]; x=i%16*64; y=i//16*64
        atlas.paste(im,(x,y))
        l,t,r,b=im.getchannel("A").getbbox()
        rects.append([x+l,y+t,r-l,b-t])
    h=2166136261
    for v in atlas.tobytes(): h=((h^v)*16777619)&0xffffffff
    idx={"size":list(atlas.size),"rgbaFNV32":f"{h:08x}","cells":names,"rects":rects}
    for era in ("modern","legacy"):
        idx[era]={k:slots[v] for k,v in m[era].items()}
    a.output.mkdir(parents=True,exist_ok=False)
    atlas.save(a.output/"shiny64_atlas.png",compress_level=9)
    (a.output/"shiny64_index.json").write_text(json.dumps(idx,indent=2)+"\n",encoding="utf-8")
    print("CANDIDATE ONLY: inspect custom artwork and bind renderer before publication.")
if __name__=="__main__": main()
