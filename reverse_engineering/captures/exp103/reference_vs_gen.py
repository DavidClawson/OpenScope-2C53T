import re,sys,time
sys.path.insert(0,'scripts')
from gen_bench import *
sc,j,R=Scope(),JDS6600("/dev/ttyUSB0"),load_rates()
def word(a): return int(re.search(r":\s+([0-9A-Fa-f]{8})",sc.cmd("mem read 0x%08X 1"%a)).group(1),16)
def mode(): return int(re.search(r"current=(\d+)",sc.cmd("mode")).group(1))
def keys(*n):
    t=time.time()
    while mode()!=2:
        w=mode(); sc.cmd("btn menu")
        while mode()==w:
            if time.time()-t>20: raise SystemExit("menu")
    for k in n: sc.cmd("btn "+k); time.sleep(.15)
    sc.cmd("mode scope")
def jumps(v,f,fs):
    """largest phase step (deg) between neighbouring pieces, sine only"""
    per=fs/f; k=int(max(64,per)); v=np.asarray(v,float); w=2*np.pi*f/fs*np.arange(N)
    a=np.column_stack([np.sin(w),np.cos(w),np.ones(N)]); p=[]
    for i in range(0,N-k+1,k):
        c=np.linalg.lstsq(a[i:i+k],v[i:i+k],rcond=None)[0]; p.append(np.arctan2(c[1],c[0]))
    d=np.degrees(np.abs(np.angle(np.exp(1j*np.diff(p))))); return d.max(), int(d.argmax()+1)*k
def run(tag,f,reps=8,codes=None):
    pr,div=word(0x4000142C)&0xffff,word(0x40001428)&0xffff; n=word(0x40020400+0x44+4) if 0 else None
    print("%s: TMR7 div %d pr %d -> %.1f updates/s"%(tag,div,pr,240e6/(div+1)/(pr+1)))
    for c in codes or (code_for(f,R),):
        fs=R[c]; ref=round(fs*12/N,2); j.freq(ref,1); sc.timebase(c); e1=[];e2=[];out=[]
        for k in range(reps):
            fr=fresh_frame(sc,commits=3 if k==0 else 1,timeout=20)
            a,b=(np.asarray(fr[x],float) for x in("ch1","ch2"))
            g1=measure(a,fs,ref)[0]/ref-1; g2=measure(b,fs,f)[0]/f-1
            q1=jumps(a,ref,fs); q2=jumps(b,f,fs)
            out.append("CH1 %+.3f%% j%3.0f@%d | GEN %+.3f%% j%3.0f@%d | src%s soft%s ord%s"%(100*g1,*q1,100*g2,*q2,fr['src'],fr['soft'],fr['ord']))
        print("  code 0x%02X %g S/s"%(c,fs)); print("\n".join("    "+o for o in out),flush=True)
try:
    j.waveform("sine",1); j.offset(0,1); j.amp(2.0,1); j.output(True,False)
    sc.cmd("mode scope"); sc.trigger_mode("auto")
    keys("up","up","up","ok")                # 0.5 -> 3.3 V, on
    run("1 kHz sine",1000,10)
    keys("prm"); run("10 kHz sine",10000,10,(0x0A,0x0B,0x09))
    sc.trigger_mode("normal"); run("10 kHz sine, NORMAL trigger",10000,10); sc.trigger_mode("auto")
    keys(*["prm"]*5); keys("ok")             # 1 kHz, off
finally:
    j.output(False,False); j.close(); sc.close()
