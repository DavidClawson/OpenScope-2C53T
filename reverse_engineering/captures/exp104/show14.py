import sys,time,re,os,numpy as np
sys.path.insert(0,"scripts"); from bench import Scope,JDS6600
from exp22_stability import load_rates,grab_frame
from auto_stock_check import CYCLE,look_at
sc,j=Scope(),JDS6600("/dev/ttyUSB0"); R=load_rates(); sav={}
def cnt():
    t=sc.cmd("status",timeout=8.0); return [int(re.search(x,t).group(1)) for x in (r"PC0 edges: (\d+)",r"SPI3 OK: (\d+)")]
try:
    for c in (1,2): j.waveform("sine",c); j.offset(0,c); j.amp(1.4,c); sc.vdiv(c,5)
    j.output(True,True); sc.cmd("mode scope"); sc.trigger_mode("auto")
    for code in (0x14,0x12):
        fs=R[code]; f=round(fs/CYCLE,2)
        for c in (1,2): j.freq(f,c)
        sc.timebase(code); time.sleep(2.5); sc.trigger_level(-30)
        for seek in ("on","off","on","off"):
            sc.cmd("fpga autoseek "+seek); time.sleep(4); a=cnt(); t=time.time(); gens={}
            while time.time()-t<20:
                fr=grab_frame(sc)
                if fr["gen"] not in gens: gens[fr["gen"]]=fr
                time.sleep(0.2)
            b=cnt(); bad=[i for i,fr in enumerate(gens.values()) if look_at(fr["ch1"],f,fs)[0] or look_at(fr["ch2"],f,fs)[0]]
            sav["%02X_%s_%d"%(code,seek,len(sav))]=np.array([fr["ch1"] for fr in gens.values()],np.uint8)
            print("%02X seek %-3s 20 s: %2d records shown, %2d broken %s; strobes %d"%(code,seek,len(gens),len(bad),bad,b[0]-a[0]),flush=True)
finally:
    np.savez_compressed(os.path.dirname(os.path.abspath(__file__))+"/show14.npz",**sav)
    sc.cmd("fpga autoseek on")
    for c in (1,2): j.amp(1.0,c); j.freq(1000,c)
    j.output(False,False); sc.trigger_level(0); sc.timebase(0x10)
