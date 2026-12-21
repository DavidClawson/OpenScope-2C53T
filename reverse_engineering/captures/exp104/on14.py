import sys,time,re,os,numpy as np
sys.path.insert(0,"scripts"); from bench import Scope,JDS6600
from exp22_stability import fresh_frame,load_rates
from auto_stock_check import look_at,CYCLE
sc,j=Scope(),JDS6600("/dev/ttyUSB0"); fs=load_rates()[0x14]; f=round(fs/CYCLE,2); sav={}
K=(r"PC0 edges: (\d+)",r"no trigger\): (\d+)",r"unclassified (\d+)",r"kept (\d+)")
def cnt():
    t=sc.cmd("status",timeout=8.0); return [int(re.search(x,t).group(1)) for x in K]
try:
    for c in (1,2): j.waveform("sine",c); j.offset(0,c); j.amp(1.4,c); j.freq(f,c); sc.vdiv(c,5)
    j.output(True,True); sc.cmd("mode scope"); sc.cmd("fpga scope edge rising"); sc.cmd("fpga scope hpos 160")
    sc.timebase(0x14); time.sleep(2.5); sc.trigger_level(-30)
    wait=12+8*1024/fs
    for mode,seek in (("normal","on"),("auto","on"),("auto","off"),("auto","on")):
        sc.cmd("fpga autoseek "+seek); sc.trigger_mode(mode); fresh_frame(sc,2,wait); a=cnt()
        r=[fresh_frame(sc,1,wait) for _ in range(12)]; b=cnt()
        bad=[(i,c,int(np.argmax(abs(np.diff(np.asarray(x[c],float)))))) for i,x in enumerate(r) for c in ("ch1","ch2") if look_at(x[c],f,fs)[0]]
        sav[mode+seek+str(len(sav))]=np.array([x["ch1"] for x in r],np.uint8)
        print("%-6s seek %-3s: broken %s; strobes, aimed, unclassified, kept %s"%(mode,seek,bad,[q-p for p,q in zip(a,b)]),flush=True)
finally:
    np.savez_compressed(os.path.dirname(os.path.abspath(__file__))+"/on14.npz",**sav)
    sc.cmd("fpga autoseek on"); sc.trigger_mode("auto")
    for c in (1,2): j.amp(1.0,c); j.freq(1000,c)
    j.output(False,False); sc.trigger_level(0); sc.timebase(0x10)
