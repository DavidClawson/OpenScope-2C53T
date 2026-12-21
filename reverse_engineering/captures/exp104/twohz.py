import sys,time,re
sys.path.insert(0,"scripts"); from bench import Scope,JDS6600
from exp22_stability import fresh_frame
sc,j=Scope(),JDS6600("/dev/ttyUSB0")
K=(r"PC0 edges: (\d+)",r"no trigger\): (\d+)",r"kept (\d+)",r"dropped (\d+)  unc",r"unclassified (\d+)",r"shown-in-AUTO (\d+)")
def cnt():
    t=sc.cmd("status",timeout=8.0); return [int(re.search(x,t).group(1)) for x in K]
try:
    for c in (1,2): j.waveform("sine",c); j.offset(0,c); j.amp(1.4,c); j.freq(2.0,c); sc.vdiv(c,5)
    j.output(True,True); sc.cmd("mode scope"); sc.cmd("fpga scope edge rising"); sc.trigger_mode("auto")
    for rnd in range(5):
        for code in (0x04,0x0D,0x10):
            sc.timebase(code); sc.trigger_level(-30); fresh_frame(sc,3,12); time.sleep(1.0)
            if code==0x10: sc.cmd("fpga holdlog on")
            a=cnt(); t=time.time(); time.sleep(6.0); b=cnt(); d=[q-p for p,q in zip(a,b)]
            if code==0x10: print(sc.cmd("fpga holdlog off",timeout=8).strip().replace("\r","")[-900:])
            print("round %d %02X 6 s: strobes %2d aimed %2d kept %2d dropped %2d unclassified %2d shown-in-AUTO %2d"%(rnd,code,*d),flush=True)
finally:
    sc.cmd("fpga autoseek on"); j.freq(1000,1); j.freq(1000,2); j.amp(1.0,1); j.amp(1.0,2); j.output(False,False); sc.trigger_level(0); sc.timebase(0x10)
