import sys, re, time, subprocess, json
sys.path.insert(0, 'scripts')
from bench import Scope, JDS6600
OUT = '/tmp/claude-1000/s/395259919307/scratchpad/exp96'
sc = Scope('/dev/ttyACM0'); sg = JDS6600('/dev/ttyUSB0')
print(sc.cmd('ui dump', 3).splitlines()[0][:80])
sc.scope_main_bar(); sc.trigger_mode('auto'); sc.cmd('fpga scope vdiv 1 6', 3)
for _ in range(6):
    if 'scope_view=0' in sc.cmd('ui dump', 3): break
    sc.cmd('btn prm', 3); time.sleep(0.8)
res = {}
def run(tag, wave, hz, code):
    sg.waveform(wave, 1); sg.freq(hz, 1); sg.amp(2.0, 1); sg.offset(0.0, 1); sg.output(True, False)
    sc.cmd('fpga scope timebase %02x' % code, 4); time.sleep(3.0)
    out = sc.cmd('fpga scope freq 12', 20)
    rows = re.findall(r'^\s*\d+\s+(\S+)\s+([\d.]+) Hz\s+bin\s+([\d.]+)', out, re.M)
    kinds = {}
    for k, _, _ in rows: kinds[k] = kinds.get(k, 0) + 1
    ans = [float(h) for k, h, _ in rows if k == 'ANSWER']
    bins = [float(b) for _, _, b in rows]
    time.sleep(1.5)
    sc.cmd('btn ok', 3); time.sleep(1.5)                       # STOP: hold the screen
    png = '%s/%s.png' % (OUT, tag)
    shot = subprocess.run(['python3', 'scripts/screenshot.py', '--scale', '2', png],
                          capture_output=True, text=True).stdout.strip().splitlines()[-1]
    sc.cmd('btn ok', 3); time.sleep(0.5)                       # RUN
    res[tag] = dict(code=code, wave=wave, hz=hz, kinds=kinds, answers=ans,
                    bin_min=min(bins) if bins else None, bin_max=max(bins) if bins else None, shot=shot)
    print('%-14s code 0x%02X %-6s %6.0f Hz  %s  answers %s  bins %s-%s  %s' % (
        tag, code, wave, hz, kinds, ['%.1f' % a for a in ans[:4]], res[tag]['bin_min'], res[tag]['bin_max'], shot[-14:]))
# positive controls first
run('ctl_sine_0E', 'sine', 1000, 0x0E)
run('ctl_sine600_11', 'sine', 600, 0x11)
# the report's rows
run('sq_0E', 'square', 1000, 0x0E)
run('sq_11', 'square', 1000, 0x11)
run('sq_12', 'square', 1000, 0x12)
run('sq_13', 'square', 1000, 0x13)
sc.cmd('fpga scope timebase 10', 4)
json.dump(res, open(OUT + '/results.json', 'w'), indent=1)
