import sys,time,os,re,numpy as np
sys.path.insert(0,"scripts"); from bench import Scope,JDS6600
from exp22_stability import grab_frame,fresh_frame,load_rates
from auto_stock_check import look_at,CYCLE
sc,j,R=Scope(),JDS6600("/dev/ttyUSB0"),load_rates(); sav={}
def cnt():
    t=sc.cmd("status",timeout=8.0); return [int(re.search(x,t).group(1)) for x in (r"PC0 edges: (\d+)",r"no trigger\): (\d+)",r"unclassified (\d+)",r"dropped (\d+)  unc",r"shown-in-AUTO (\d+)")]
try:
    for c in (1,2): j.waveform("sine",c); j.offset(0,c); j.amp(1.4,c); sc.vdiv(c,5)
    j.output(True,True); sc.cmd("mode scope"); sc.cmd("fpga scope edge rising")
    for code in (5,6,4):
        fs=R[code]; f=round(fs/CYCLE)
        for c in (1,2): j.freq(f,c)
        sc.timebase(code); sc.trigger_level(-30)
        for mode,seek in (("normal","on"),("auto","on"),("auto","off")):
            sc.cmd("fpga autoseek "+seek); sc.trigger_mode(mode); fresh_frame(sc,3,10); a=cnt(); recs=[]; g=None
            while len(recs)<40:
                fr=grab_frame(sc)
                if fr["gen"]!=g: g=fr["gen"]; recs.append(fr)
            b=cnt(); x=[look_at(r["ch1"],f,fs) for r in recs]; bad=[i for i,q in enumerate(x) if q[0]]
            at=[]
            for i in bad:
                v=np.asarray(recs[i]["ch1"],float); p=[]
                t=np.arange(1024); A=np.column_stack([np.sin(2*np.pi*f/fs*t),np.cos(2*np.pi*f/fs*t),np.ones(1024)])
                c=np.linalg.lstsq(A[200:800],v[200:800],rcond=None)[0]; off=np.where(abs(v-A@c)>6)[0]; at.append((int(off[0]),int(off[-1]),len(off),recs[i]["ord"]))
            sav["%02X_%s_%s"%(code,mode,seek)]=np.array([r["ch1"] for r in recs],np.uint8)
            print("%02X %-6s seek %-3s: %2d of 40 broken; first/last bad sample, count, sorted: %s; strobes, aimed, unclassified, dropped, starved %s"%(code,mode,seek,len(bad),at[:6],[q-p for p,q in zip(a,b)]),flush=True)
finally:
    np.savez_compressed(os.path.dirname(os.path.abspath(__file__))+"/tail05.npz",**sav)
    sc.cmd("fpga autoseek on"); sc.trigger_mode("auto")
    for c in (1,2): j.amp(1.0,c); j.freq(1000,c)
    j.output(False,False); sc.trigger_level(0); sc.timebase(0x10)
