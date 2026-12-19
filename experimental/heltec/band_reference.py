# SPDX-License-Identifier: AGPL-3.0-only
"""Independent offline reference. No device or production grid dependencies."""
from collections import deque
from functools import lru_cache
import cmath
import math
from run_com16 import require

CENTERS=(2409500000,2422000000,2437000000,2452000000,2462000000,2474500000)
LOS=(2412,2422,2437,2452,2462,2472)
MARKERS=(*range(2412,2473,5),2484,2402,2426,2480)
ROOTS=[cmath.exp(-2j*math.pi*i/1024) for i in range(1024)]


def transform(x):
    if len(x)==1:
        return x
    a,b=transform(x[::2]),transform(x[1::2])
    w=[v*ROOTS[j*(1024//len(x))] for j,v in enumerate(b)]
    return [u+v for u,v in zip(a,w)]+[u-v for u,v in zip(a,w)]


@lru_cache(maxsize=48)
def reference(scene,tile):
    state=0x5a17+257*tile+8191*scene
    modulus=256 if scene in (7,tile+1) else 16
    first=(CENTERS[tile]-LOS[tile]*1000000-10000000)*1024//40000000
    power=[0.0]*128
    for _ in range(4):
        x=[]
        for j in range(1024):
            state=(1664525*state+1013904223)%2**32
            # Constant offsets cancel when the window mean is removed.
            x.append(complex((state//2**24)%modulus,(state//4096)%modulus))
        mean=sum(x)/1024
        y=transform([(v-mean)*math.sin(math.pi*j/1024)**2 for j,v in enumerate(x)])
        for k in range(512):
            power[k//4]+=abs(y[(first+k)%1024])**2
    return tuple(round(64*math.sqrt(p/(4*1024*384))) for p in power)


def prepare():
    for scene in range(8):
        for tile in range(6):
            reference(scene,tile)


def grid():
    # Resolve by nearest local oscillator independently of the production cuts.
    for j in range(535):
        a=2399968750+156250*j
        center=a+78125
        t=min(range(6),key=lambda i:abs(center-LOS[i]*1000000))
        slot,rem=divmod(a-CENTERS[t]+10000000,156250)
        require(not rem and 0<=slot<128,"reference grid")
        yield t,slot,max(a,2400000000),min(a+156250,2483500000)


CELLS=list(grid())
INTERVALS=[(2400000000,2483500000)]
for j,m in enumerate(MARKERS):
    half=10 if j<14 else 1
    INTERVALS.append(((m-half)*1000000,(m+half)*1000000))
WEIGHTS=[[(j,min(b,hi)-max(a,lo)) for j,(_,_,a,b) in enumerate(CELLS)
          if b>lo and a<hi] for lo,hi in INTERVALS]


class Verify:
    def __init__(self):
        self.base=None
        self.window=deque(maxlen=8)
        self.seams=set()
        self.edges=set()

    def compare(self,index,tiles,line):
        fields=line.split()
        require(len(fields)==591 and fields[:2]==["ROW",str(index)],"P4 response layout/order")
        cost=float(fields[2])
        require(0<cost<5000000,"P4 timer")
        values=list(map(int,fields[3:]))
        db=values[53:]
        for j,(tile,slot,a,b) in enumerate(CELLS):
            q=tiles[tile][slot]
            target=round(200*math.log10(q/32768)) if q else -1400
            require(abs(db[j]-target)<=1,f"P4 sweep {index} column {j}")
            if j in (0,534):
                require(b-a==(125000 if not j else 93750),"partial edge")
                self.edges.add(j)
            if j and CELLS[j-1][0]!=tile:
                self.seams.add(a)
        if index==1:
            self.window.clear()  # First snapshot activates comparison.
        base=self.base
        floor=sorted(base or db)[106]
        hot=[v>=-1050 and v-max(floor,base[j] if base else floor,-903)>=80
             for j,v in enumerate(db)]
        self.window.append([sum(width for j,width in weights if hot[j]) for weights in WEIGHTS])
        for k,weights in enumerate(WEIGHTS):
            n=sum(w for _,w in weights)*len(self.window)
            pct=(1000*sum(row[k] for row in self.window)+n//2)//n
            low=sorted(db[j] for j,_ in weights)[(len(weights)-1)//5]
            if k:
                require(values[3*k-1:3*k+2]==[pct,low,len(weights)],f"marker {k} sweep {index}")
            else:
                require(values[:2]==[pct,low],"overall occupancy/floor")
        if not index:
            self.base=db
        return cost
