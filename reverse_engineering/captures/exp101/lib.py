import sys, time, numpy as np
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "scripts"))
from bench import JDS6600, Scope
from exp22_stability import fresh_frame, load_rates
from trig_pos_bench import own_design
FS = load_rates(); FS[5] = 62.5e6
def amp_at(v, f, fs):
    """Amplitude of a sine of known frequency (aliases included), residual, offset. Refines f by +-200 ppm."""
    v = np.asarray(v, float); t = np.arange(len(v)) / fs
    best = None
    for d in np.linspace(-2e-4, 2e-4, 9):
        w = 2*np.pi*f*(1+d)*t
        a = np.column_stack([np.sin(w), np.cos(w), np.ones(len(v))])
        c = np.linalg.lstsq(a, v, rcond=None)[0]; r = (v - a@c).std()
        if best is None or r < best[1]: best = (float(np.hypot(c[0], c[1])), r, c[2])
    return best
def selftest():
    rng = np.random.default_rng(0); t = np.arange(1024)
    for f, fs in ((1.03e6,125e6),(51.3e6,125e6),(12.03e6,12.5e6)):
        v = np.round(100 + 30*np.sin(2*np.pi*f/fs*t+.7) + rng.normal(0,.6,1024)); a = amp_at(v, f, fs)
        assert abs(a[0]-30) < .15, a
selftest()
