# SPDX-License-Identifier: Unlicense
"""selftest.py : проверка инструментов без железа. Выдуманный человек с шестью трекерами и трекером на контроллере, известная ошибка совмещения; joint.py и levels.py должны её найти"""
import sys,os,shutil,subprocess,tempfile,numpy as np
from scipy.spatial.transform import Rotation as R, Slerp
H=os.path.dirname(os.path.abspath(__file__)); W=tempfile.mkdtemp(); [shutil.copy(os.path.join(H,f),W) for f in os.listdir(H) if f.endswith('.py')]; os.makedirs(W+'/rec',exist_ok=True)
S=dict(CHEST='00000001',HIP='00000002',K1='00000003',K2='00000004',F1='00000005',F2='00000006'); open(W+'/ids.py','w',encoding='utf-8').write("CHEST='%(CHEST)s'; HIP='%(HIP)s'; KNEES=('%(K1)s','%(K2)s'); FEET=('%(F1)s','%(F2)s')\nHEADSET=''; STATIONS={}\n"%S)
rng=np.random.default_rng(4); PV=np.array([1.,1.4,-1.1]); w=np.radians([.25,0.,-.3]); d=np.array([.006,0.,-.012]); D=R.from_rotvec(w); fix=lambda p:D.apply(p-PV)+PV+d          # правда = fix(то, что рисует SteamVR сейчас)
unfix=lambda p:D.inv().apply(p-PV-d)+PV
def smooth(n,a,s): x=rng.normal(size=(n,3)); k=np.hanning(s); k/=k.sum(); y=np.stack([np.convolve(x[:,i],k,'same') for i in range(3)],1); return a*y/y.std(0)
def save(name,dev):
    out={}; names=[]
    for i,(c,sn,t,p,q) in enumerate(dev): M=np.concatenate([q.as_matrix(),p[:,:,None]],2).reshape(len(t),12); out['d%d'%i]=np.c_[t,M]; names.append('%d|%d|%s'%(i,c,sn))
    np.savez_compressed(W+'/rec/'+name+'.npz',names=np.array(names),**out)
# обороты: 4 за 80 с, качание осанки 2 см
t=np.arange(0,80,1/60); n=len(t); yaw=2*np.pi*t/20; B=R.from_rotvec(np.c_[0*yaw,yaw,0*yaw]); at=np.array([1.,0,-1.1]); dev=[(1,'HMD',t,at+B.apply([0,1.6+.65,-.08])+smooth(n,.012,90),B)]
for sn,o in ((S['CHEST'],[0,1.35+.65,.1]),(S['HIP'],[0,1.05+.65,.12]),(S['K1'],[-.12,.5+.65,-.06]),(S['K2'],[.12,.5+.65,-.06]),(S['F1'],[-.1,.1+.65,-.05]),(S['F2'],[.1,.1+.65,-.05])): p=at+B.apply(o)+smooth(n,.008,70); dev.append((3,'LHR-'+sn,t,unfix(p),D.inv()*B))
save('spin',dev)
# трекер на контроллере: 60 с плавных движений, сдвиг часов 30 мс, дрожь 3 мм и 0,5°
t=np.arange(0,60,1/100); n=len(t); p=at+[0,2.,-.35]+smooth(n,.3,260); q=R.from_rotvec(smooth(n,.7,260)); X=R.from_rotvec([.4,-.9,.2]); kp=p-(q*X.inv()).apply([.03,.19,.02]); kq=q*X.inv(); t2=t+.03
save('pair',[(1,'HMD',t,at+[0,2.25,0]+0*p,R.identity(n)),(2,'CTRL_Left',t,p+rng.normal(0,.003,p.shape),q*R.from_rotvec(rng.normal(0,.005,p.shape))),(3,'LHR-'+S['F1'],t2,unfix(kp),D.inv()*kq)]+[(3,'LHR-'+S[k],t,at+[0,.8,0]+0*p,R.identity(n)) for k in ('CHEST','HIP','K1','K2','F2')])
go=lambda *a: subprocess.run([sys.executable,'-X','utf8',*a],cwd=W,capture_output=True,text=True,encoding='utf-8')
print('правда: '+'; '.join('%s (%+.1f %+.1f %+.1f)'%(nm,*(1e3*(fix(np.array([1.,y,-1.1]))-[1.,y,-1.1]))) for nm,y in (('голова',2.15),('пояс',1.7),('колени',1.25),('ступни',.76))))
for a in (('levels.py','rec/spin.npz'),('joint.py','rec/pair.npz:CTRL_Left:'+S['F1'],'--spin','rec/spin.npz')): r=go(*a); print('==',' '.join(a[:1])); print(r.stdout.strip() or r.stderr[-800:])
z=np.load(W+'/rec/D.npy'); e=max(np.linalg.norm(R.from_rotvec(z[:3]).apply(q-PV)+PV+z[3:]-fix(q)) for q in (np.array([1.,y,-1.1]) for y in (.76,1.4,2.15))); print('ИТОГ: joint.py ошибся не больше чем на %.1f мм: %s'%(1e3*e,'всё верно' if e<.004 else 'СБОЙ')); shutil.rmtree(W); sys.exit(e>=.004)
