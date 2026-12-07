import os, sys
ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PATHS = os.path.join(ROOT, "tools", "campaign_builders", "paths")
os.chdir(ROOT)
# Holland vs the rest of 1320, and the inundation strips. Writes path_nl_*.txt.
import sys,io; sys.path.insert(0,"tools")
import generate_scenario as g, numpy as np
from PIL import Image
S=PATHS
base=g.load_base("data/STDmaps/map.odmap")
a=np.array(Image.open(io.BytesIO(base["_zip"].read("provinces.png"))).convert("RGB")).astype(np.uint32)
ids=(a[:,:,0]<<16)|(a[:,:,1]<<8)|a[:,:,2]
h,w=ids.shape
LON=lambda x:(x+.5)*360/w-180; LAT=lambda y:90-(y+.5)*180/h
def holland(lo,la): return (la>51.74 and (lo<4.98 or la>52.42)) or (lo<4.22 and la>51.2)
def flood(lo,la, stage):
    north = 4.98<=lo<=5.26 and 51.70<=la<=52.42
    south = (51.66<=la<=51.76 and 4.2<=lo<=5.26) or (4.22<=lo<=4.38 and 51.25<=la<=51.76)
    return north if stage==1 else south
def runs(pred):
    out=[]
    for y in range(int((90-53.7)/180*h), int((90-50.6)/180*h)):
        cur=None
        for x in range(int((2.5+180)/360*w), int((7.5+180)/360*w)):
            if pred(x,y):
                if cur and cur[1]==x-1: cur[1]=x
                else: cur=[x,x,y]; out.append(cur)
            else: cur=None
    lon=lambda x: round(x*360/w-180,4); lat=lambda y: round(90-y*180/h,4)
    return " ".join(f"M {lon(x0)} {lat(y)} L {lon(x1+1)} {lat(y)} L {lon(x1+1)} {lat(y+1)} L {lon(x0)} {lat(y+1)} Z" for x0,x1,y in out)
land=lambda x,y: int(ids[y,x]) in (1319,1320,1321)
rest = runs(lambda x,y: int(ids[y,x])==1320 and not holland(LON(x),LAT(y)))
open(S+"/path_nl_rest.txt","w").write(rest)
for st in (1,2):
    open(S+f"/path_nl_flood{st}.txt","w").write(runs(lambda x,y: land(x,y) and flood(LON(x),LAT(y),st)))
# preview
y0=int((90-53.0)/180*h); y1=int((90-51.0)/180*h)
for y in range(y0,y1,1):
    row=""
    for x in range(int((3.2+180)/360*w), int((6.6+180)/360*w)):
        v=int(ids[y,x]); lo,la=LON(x),LAT(y)
        if v in (1319,1320,1321) and (flood(lo,la,1) or flood(lo,la,2)): row+="1" if flood(lo,la,1) else "2"
        elif v==1320: row+= "H" if holland(lo,la) else "G"
        elif v==1321: row+="G"
        elif v==1319: row+="F"
        elif v==0: row+="."
        else: row+="x"
    print(row, round(LAT(y),2))
print([len(open(S+f).read()) for f in ("/path_nl_rest.txt","/path_nl_flood1.txt","/path_nl_flood2.txt")])
