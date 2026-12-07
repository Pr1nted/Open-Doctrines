import os, sys
ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PATHS = os.path.join(ROOT, "tools", "campaign_builders", "paths")
os.chdir(ROOT)
# Morph paths for the 1938 front, and the flood of the Yellow River breach.
import sys,io; sys.path.insert(0,"tools")
import generate_scenario as g, numpy as np
from PIL import Image
S=PATHS
base=g.load_base("data/STDmaps/map.odmap")
a=np.array(Image.open(io.BytesIO(base["_zip"].read("provinces.png"))).convert("RGB")).astype(np.uint32)
ids=(a[:,:,0]<<16)|(a[:,:,1]<<8)|a[:,:,2]
h,w=ids.shape
LON=lambda x:(x+.5)*360/w-180; LAT=lambda y:90-(y+.5)*180/h
X0,X1,Y0,Y1=int((110+180)/360*w),int((122+180)/360*w),int((90-37)/180*h),int((90-28)/180*h)
def runs(pred):
    out=[]
    for y in range(Y0,Y1):
        cur=None
        for x in range(X0,X1):
            if pred(x,y):
                if cur and cur[1]==x-1: cur[1]=x
                else: cur=[x,x,y]; out.append(cur)
            else: cur=None
    lon=lambda x: round(x*360/w-180,4); lat=lambda y: round(90-y*180/h,4)
    return " ".join(f"M {lon(x0)} {lat(y)} L {lon(x1+1)} {lat(y)} L {lon(x1+1)} {lat(y+1)} L {lon(x0)} {lat(y+1)} Z" for x0,x1,y in out), len(out)
plain=lambda lo,la: la>33.6 and lo>114.3
lower=lambda lo,la: lo>116.9 and la>30.4 and not plain(lo,la)
def flood(lo,la):
    return (113.75<=lo<=114.4 and 33.45<=la<=35.0) or (33.3<=la<=33.65 and 114.0<=lo<=118.0)
W=1329
for name,pred in (("plain",lambda x,y: int(ids[y,x])==W and plain(LON(x),LAT(y))),
                  ("lower",lambda x,y: int(ids[y,x])==W and lower(LON(x),LAT(y))),
                  ("flood",lambda x,y: int(ids[y,x]) in (1327,1329,1348) and flood(LON(x),LAT(y)))):
    p,n=runs(pred); open(f"{S}/path_yr_{name}.txt","w").write(p); print(name,n,len(p))
