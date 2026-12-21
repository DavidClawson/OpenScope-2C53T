import sys,subprocess,os,numpy as np
sys.path.insert(0,"scripts"); from auto_stock_check import look_at,CODES,CYCLE
from exp22_stability import load_rates
S=os.path.dirname(os.path.abspath(__file__)); d=np.load(S+"/run1.npz"); R=load_rates()
def find(a): return [tuple(map(int,l.split())) for l in subprocess.run([S+"/stockchk/seam"],input=a.tobytes(),capture_output=True).stdout.decode().split("\n") if l]
def true_seam(v,f,fs):
    """best rotation by least squares: the k that makes the whole record one sine"""
    t=np.arange(1024); a=np.column_stack([np.sin(2*np.pi*f/fs*t),np.cos(2*np.pi*f/fs*t),np.ones(1024)]); q,_=np.linalg.qr(a)
    v=v.astype(float); r=[((w:=np.roll(v,-k))@w-np.sum((q.T@w)**2)) for k in range(1024)]; k=int(np.argmin(r)); return k,(r[k]/1024)**.5
for code in (8,9,0xA,0xB,0xC,0xD,0xE,0xF,0x10,0x11,0x12,0x13):
    fs=R[code]; f=round(fs/CYCLE,2 if fs<1e6 else 0); out=[]
    A=[d["%02X_off_%s"%(code,c)] for c in("ch1","ch2")]
    own=[sum(look_at(np.roll(v,-k) if m else v,f,fs)[0]>0 for v,(m,k) in zip(a,find(a))) for a in A]
    T=[[true_seam(v,f,fs) for v in a] for a in A]
    ideal=[sum(look_at(np.roll(v,-k),f,fs)[0]>0 for v,(k,_) in zip(a,t)) for a,t in zip(A,T)]
    print("%02X %8g kS/s each by its own: CH1 %d CH2 %d broken of %d; ideal %s; CH2 seam - CH1 seam %s; leftover max %.1f; finder CH1 %s true %s"%(code,fs/1e3,*own,len(A[0]),ideal,[(b[0]-a[0]+512)%1024-512 for a,b in zip(*T)],max(x[1] for t in T for x in t),find(A[0]),[x[0] for x in T[0]]))
