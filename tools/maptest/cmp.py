import subprocess,sys,glob,os
worst=0;bad=0
for f in sorted(glob.glob('par/*.json')):
    n=f[:-5]
    out=subprocess.run(['./maptest',f,n+'.sched','600'],capture_output=True,text=True).stdout.strip().split('\n')
    ed=open(n+'.editor').read().strip().split('\n')
    if out[0].startswith('LOADERR'): print(n,out[0]); bad+=1; continue
    w=0; at=None
    for i,(a,b) in enumerate(zip(out,ed)):
        for k,(x,y) in enumerate(zip(a.split(),b.split())):
            if (x=='-')!=(y=='-'): w=9;at=(i,k);break
            if x!='-':
                d=abs(float(x)-float(y))
                if d>w: w=d;at=(i,k)
    print(f"{os.path.basename(n):8s} frames={len(out)}/{len(ed)} max|diff|={w:.2e} at frame/ch {at}")
    worst=max(worst,w)
print('WORST',worst)
