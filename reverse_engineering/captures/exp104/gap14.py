import sys,time,re
sys.path.insert(0,"scripts"); from bench import Scope,JDS6600
from exp22_stability import load_rates
from auto_stock_check import CYCLE
sc,j=Scope(),JDS6600("/dev/ttyUSB0"); fs=load_rates()[0x14]; f=round(fs/CYCLE,2)
try:
    for c in (1,2): j.waveform("sine",c); j.offset(0,c); j.amp(1.4,c); j.freq(f,c); sc.vdiv(c,5)
    j.output(True,True); sc.cmd("mode scope"); sc.timebase(0x14); time.sleep(2.5); sc.trigger_level(-30)
    for mode,seek in (("normal","on"),("auto","on"),("auto","off"),("auto","on"),("auto","off"),("auto","on")):
        sc.cmd("fpga autoseek "+seek); sc.trigger_mode(mode); time.sleep(4); sc.cmd("fpga holdlog on"); time.sleep(20)
        t=sc.cmd("fpga holdlog off",timeout=8); g=[int(x) for x in re.findall(r"hl (\d+) ",t)]
        print("%-6s seek %-3s 20 s: %2d handovers, gaps ms %s"%(mode,seek,len(g),g),flush=True)
finally:
    sc.cmd("fpga autoseek on"); sc.trigger_mode("auto")
    for c in (1,2): j.amp(1.0,c); j.freq(1000,c)
    j.output(False,False); sc.trigger_level(0); sc.timebase(0x10)
