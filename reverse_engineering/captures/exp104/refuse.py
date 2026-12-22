import sys,time
sys.path.insert(0,"scripts"); from bench import Scope
sc=Scope(); last=lambda t:[l for l in t.splitlines() if l.strip(" >")][-1]
try:
    sc.cmd("mode scope"); sc.trigger_mode("auto")
    for code in (0x13,0x14,0x14):
        sc.timebase(0x10); sc.trigger_level(90); time.sleep(.5)
        print("--- %02X:"%code,last(sc.timebase(code)))
        t=time.time(); a=sc.cmd("fpga scope level -30",timeout=6); print("   level straight after (%.2f s): %s"%(time.time()-t,last(a)))
        t=time.time(); a=sc.cmd("fpga scope timebase 04",timeout=6); print("   timebase 04 straight after (%.2f s): %s"%(time.time()-t,last(a)))
        time.sleep(3); print("   level 3 s later:",last(sc.cmd("fpga scope level -30",timeout=6)))
finally: sc.timebase(0x10); time.sleep(3); sc.timebase(0x10); sc.trigger_level(0)
