import sys, time, re
sys.path.insert(0, 'scripts')
from bench import Scope, JDS6600
from exp22_stability import grab_frame
sc = Scope('/dev/ttyACM0'); j = JDS6600('/dev/ttyUSB0')
def ui():
    t = sc.cmd('ui dump', 3)
    m = re.search(r'scope_menu=\S+ active_channel=\d+ scope_view=\d+ readout=(\S+) trig_state=(\S+) trig_src=(\d) trig_src_reg=(\d)', t)
    return m.groups() if m else ('?', '?', '?', '?')
def gen(): return grab_frame(sc)['gen']
def state(wait=2.5):
    time.sleep(wait); return ui()[1]
res = []
def rec(name, ok, detail):
    res.append(ok); print(('PASS' if ok else 'FAIL'), name, detail, flush=True)

j.output(False, False)
for ch in (1, 2):
    j.waveform(0, ch); j.freq(201.2, ch); j.amp(2.0, ch); j.offset(0.0, ch)
sc.cmd('mode scope', 4); sc.scope_main_bar()
sc.cmd('fpga scope source 1', 3)
# make sure both channels are on
for ch in (1, 2):
    sc.scope_channel_menu(ch); sc.scope_main_bar()
sc.trigger_mode('auto'); sc.trigger_level(0)
j.output(False, False); time.sleep(1)
s = state(); rec('AUTO, no signal -> auto', s == 'auto', s)
j.output(True, False)
s = state(); rec('AUTO, CH1 sine, level 0 -> trigd', s == 'trigd', s)
sc.trigger_mode('normal'); sc.trigger_level(100)
s = state(3.0); rec('NORMAL, level above -> wait', s == 'wait', s)
sc.cmd('btn trigger'); time.sleep(0.4); sc.cmd('btn trigger'); time.sleep(0.5)   # Trigger > , Level 50%
s = state(); rec('NORMAL, Level 50% -> trigd', s == 'trigd', s)
sc.scope_main_bar()
# STOP holds the capture generation (F06)
sc.cmd('btn ok'); time.sleep(1.0); g0 = gen(); time.sleep(3.0); g1 = gen()
st = state(0.2)
sc.cmd('btn ok'); time.sleep(1.5); g2 = gen(); time.sleep(2.0); g3 = gen()
rec('STOP freezes captures (F06)', g0 == g1 and g3 > g2, 'stopped %d->%d, running %d->%d' % (g0, g1, g2, g3))
# SINGLE: armed (no signal) -> ready; signal -> done, held; OK with no signal
# -> ready (a record held from before the arm is discarded); signal -> done
sc.trigger_mode('auto'); sc.trigger_level(0)   # Level 50% above sits on the no-signal baseline
j.output(False, False); time.sleep(1.0)
sc.trigger_mode('single'); time.sleep(2.0); a = ui()[1]; ga = gen()
j.output(True, False); time.sleep(2.0); b = ui()[1]; gb = gen(); time.sleep(2.0); gb2 = gen()
j.output(False, False); time.sleep(1.0)
sc.cmd('btn ok'); time.sleep(2.0); c = ui()[1]; gc = gen()
j.output(True, False); time.sleep(2.0); d = ui()[1]; gd = gen(); time.sleep(2.0); gd2 = gen()
rec('SINGLE: ready -> done, held; OK re-arms without the stale record',
    a == 'ready' and b == 'done' and gb > ga and gb2 == gb and c == 'ready' and gc == gb2 and d == 'done' and gd > gc and gd2 == gd,
    'armed %s %d | signal %s %d held %d | OK %s %d | signal %s %d held %d' % (a, ga, b, gb, gb2, c, gc, d, gd, gd2))
# Source CH2 (reg 0x06): only CH2 driven
sc.trigger_mode('normal'); sc.trigger_level(0)
r = sc.cmd('fpga scope source 2', 3); src = ui()
j.output(True, False); s_ch1only = state(3.0)
j.output(False, True); s_ch2only = state(3.0)
rec('source CH2: CH1-only waits, CH2-only triggers', s_ch1only == 'wait' and s_ch2only == 'trigd' and src[3] == '2',
    'reg src %s; CH1 only %s, CH2 only %s' % (src[3], s_ch1only, s_ch2only))
# control: source CH1 with CH2-only -> wait
sc.cmd('fpga scope source 1', 3)
s_ctl = state(3.0)
rec('control: source CH1 with only CH2 driven -> wait', s_ctl == 'wait', s_ctl)
# Level 50% on CH2 as source
sc.cmd('fpga scope source 2', 3); sc.trigger_level(100); s_hi = state(3.0)
sc.scope_main_bar(); sc.cmd('btn trigger'); time.sleep(0.4); sc.cmd('btn trigger'); time.sleep(0.6)
lv = sc.cmd('fpga scope level', 3); s_50 = state()
f = grab_frame(sc); mn, mx = int(f['ch2'].min()), int(f['ch2'].max())
code = re.search(r'code 0x([0-9A-F]{2})', lv)
code = int(code.group(1), 16) if code else -1
rec('Level 50% on CH2 source', s_hi == 'wait' and s_50 == 'trigd' and abs(code - ((mn + mx) // 2 + 28)) <= 2,
    'above %s; CH2 span %d..%d want ~%d got %d; then %s' % (s_hi, mn, mx, (mn + mx) // 2 + 28, code, s_50))
# restore
sc.scope_main_bar(); sc.cmd('fpga scope source 1', 3); sc.trigger_mode('auto'); sc.trigger_level(0)
sc.cmd('btn trigger'); time.sleep(2.6); sc.scope_main_bar()   # change, then a press after the 2 s settle saves it
j.output(False, False)
print('%d/%d' % (sum(res), len(res)))
