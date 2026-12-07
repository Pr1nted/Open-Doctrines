import os, sys
ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PATHS = os.path.join(ROOT, "tools", "campaign_builders", "paths")
os.chdir(ROOT)
# Prints morph paths that carve the walled city out of base province 1566.
import sys,io; sys.path.insert(0,"tools")
import generate_scenario as g, numpy as np
from PIL import Image
base=g.load_base("data/STDmaps/map.odmap")
a=np.array(Image.open(io.BytesIO(base["_zip"].read("provinces.png"))).convert("RGB")).astype(np.uint32)
ids=(a[:,:,0]<<16)|(a[:,:,1]<<8)|a[:,:,2]
h,w=ids.shape
lon=lambda x: round(x*360/w-180,4); lat=lambda y: round(90-y*180/h,4)
ys,xs=np.where(ids==1566)
CITY=(28.62,29.03,40.97,41.2)   # lon0 lon1 lat0 lat1 of the pixel CENTRES kept
def cls(x,y):
    lo=(x+.5)*360/w-180; la=90-(y+.5)*180/h
    if CITY[0]<=lo<=CITY[1] and CITY[2]<=la<=CITY[3]: return "city"
    if lo<29.03 and la>40.93: return "eu"
    return "as"
runs={"eu":[], "as":[]}; n={"city":0,"eu":0,"as":0}
for y in sorted(set(ys)):
    row=[x for x in xs[ys==y]]; row.sort()
    cur=None
    for x in row:
        c=cls(x,y); n[c]+=1
        if c=="city": cur=None; continue
        if cur and cur[0]==c and cur[2]==x-1: cur[2]=x; continue
        cur=[c,x,x,y]; runs[c].append(cur)
print("#",n, file=sys.stderr)
for k in ("eu","as"):
    p=" ".join(f"M {lon(x0)} {lat(y)} L {lon(x1+1)} {lat(y)} L {lon(x1+1)} {lat(y+1)} L {lon(x0)} {lat(y+1)} Z" for c,x0,x1,y in runs[k])
    print(k, len(runs[k]), len(p), file=sys.stderr)
    open(f"{PATHS}/path_{k}.txt","w").write(p)
