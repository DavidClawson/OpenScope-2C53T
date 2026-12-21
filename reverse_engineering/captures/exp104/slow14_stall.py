import sys,re,time
sys.path.insert(0,"scripts"); from bench import Scope,JDS6600
from exp22_stability import grab_frame
sc,j=Scope(),JDS6600("/dev/ttyUSB0")
def st():
    t=sc.cmd("status",timeout=8.0); g=lambda r:int(re.search(r,t).group(1))
    return dict(edges=g(r"PC0 edges: (\d+)"),ok=g(r"SPI3 OK: (\d+)"),kept=g(r"kept (\d+)"),dropped=g(r"dropped (\d+)  unc"),unk=g(r"unclassified (\d+)"))
try:
    for c in (1,2): j.waveform("sine",c); j.offset(0,c); j.amp(1.4,c); sc.vdiv(c,5); j.freq(round(500/37.3,2),c)
    j.output(True,True); sc.cmd("mode scope"); sc.cmd("fpga scope edge rising"); print(sc.timebase(0x14)); sc.trigger_level(-30)
    for mode,secs in (("normal",50),("auto",15)):
        sc.trigger_mode(mode); a=st(); t0=time.time()
        while time.time()-t0<secs:
            time.sleep(5); b=st(); print("%s %4.0f s"%(mode,time.time()-t0),{k:b[k]-a[k] for k in a},flush=True)
finally:
    sc.trigger_mode("auto")
    for c in (1,2): j.amp(1.0,c); j.freq(1000,c)
    j.output(False,False); sc.trigger_level(0); sc.timebase(0x10)
