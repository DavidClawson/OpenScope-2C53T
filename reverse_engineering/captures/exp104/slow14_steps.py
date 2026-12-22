import sys,re,time
sys.path.insert(0,"scripts"); from bench import Scope,JDS6600
from exp22_stability import fresh_frame
sc,j=Scope(),JDS6600("/dev/ttyUSB0")
edges=lambda:int(re.search(r"PC0 edges: (\d+)",sc.cmd("status",timeout=8.0)).group(1))
def until(limit,want=2):
    a=edges(); t=time.time(); n=0
    while time.time()-t<limit and n<want: time.sleep(.3); n=edges()-a
    return "%d strobes in %4.1f s%s"%(n,time.time()-t,"" if n>=want else "  STUCK"), n>=want
def start(lev=90):
    sc.trigger_mode("auto"); sc.timebase(0x10); sc.trigger_level(lev); fresh_frame(sc,3,10)
def trial(name,steps,code,prior=90,limit=12):
    start(prior)
    for s in steps:
        if s=="tb": sc.timebase(code)
        elif s=="lev": sc.trigger_level(-30)
        elif s=="normal": sc.trigger_mode("normal")
        elif s=="wait": time.sleep(1.2*1024/{0x14:500,0x13:1250,0x12:2500}[code])   # more than one fill
    txt,ok=until(limit); print("%02X prior level %3d  %-28s %s"%(code,prior,name,txt),flush=True)
    return ok
try:
    for c in (1,2): j.waveform("sine",c); j.offset(0,c); j.amp(1.4,c); sc.vdiv(c,5); j.freq(33.51,c)
    j.output(True,True); sc.cmd("mode scope"); sc.cmd("fpga scope edge rising"); print(sc.cmd("fpga pollgap").strip())
    for rep in range(3):
        print("rep",rep+1)
        if not trial("tb, level, normal",("tb","lev","normal"),0x14):
            sc.trigger_level(-30); print("      level written again:",until(12)[0],flush=True)
        trial("tb, wait, level, normal",("tb","wait","lev","normal"),0x14)
        trial("level, tb, normal",("lev","tb","normal"),0x14)
        trial("tb, level (stays AUTO)",("tb","lev"),0x14)
        trial("tb, level, normal",("tb","lev","normal"),0x14,prior=-30)
        trial("tb, level, normal",("tb","lev","normal"),0x13); trial("tb, level, normal",("tb","lev","normal"),0x12)
finally:
    sc.trigger_mode("auto")
    for c in (1,2): j.amp(1.0,c); j.freq(1000,c)
    j.output(False,False); sc.trigger_level(0); sc.timebase(0x10)
