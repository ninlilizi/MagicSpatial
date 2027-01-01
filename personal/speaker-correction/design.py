# PERSONAL: derives the owner's speaker profile from microphone sweeps. Not part of MagicSpatial.
#
# design.py <folder>
#
# The folder holds p1_ref.txt, p2_ref.txt and p3_ref.txt, one per microphone position, each the output of
#   wideresp.exe p1_fl_a.wav  pN_fl_a.wav pN_fl_b.wav  pN_fr_a.wav pN_fr_b.wav  pN_c_a.wav pN_c_b.wav
#                pN_sl_a.wav pN_sl_b.wav  pN_sr_a.wav pN_sr_b.wav  pN_hl_a.wav pN_hl_b.wav  pN_hr_a.wav pN_hr_b.wav
# (the first file sets the common reference level; then two takes of each of the seven speakers), recorded with
# every dial of the correction plugin off. See ../README.md, "Measuring again".
#
# It prints, per speaker, a suggested set of filters, the change wanted and the change the filters make in each
# third octave, and the departure from the target before and after; then the level trims. The suggestion is a
# starting point: the profile in SpeakerCorrection.cpp is this output tidied by hand (gains rounded, the top
# shelves held to 4 dB, the heights kept to one bass cut and one shelf, and a boost beside surround right's
# cancellation dropped).
import sys, re, math, cmath

NAMES=['FL','FR','C','SL','SR','HL','HR']
def load(p):
    rows={}
    for line in open(p):
        m=re.match(r'\s*(\d+)\s+(.*)',line)
        if not m: continue
        vals=re.findall(r'([+-]\d+\.\d)\s*\(\s*(\d+)\)',m.group(2))
        if len(vals)==15: rows[int(m.group(1))]=[float(a) for a,n in vals[1:]]
    return rows
def data(d):
    pos=[load(d+'/p%d_ref.txt'%i) for i in (1,2,3)]
    F=sorted(pos[0])
    # R[pos][speaker][band] = mean of the two takes, dB re p1_fl_a's 300 Hz-3 kHz level
    R=[[[ (P[f][2*k]+P[f][2*k+1])/2 for f in F] for k in range(7)] for P in pos]
    return F,R

D=sys.argv[1] if len(sys.argv)>1 else '.'
F,R=data(D)
NB=len(F); RATE=48000.0
mean=[[sum(R[p][k][b] for p in range(3))/3 for b in range(NB)] for k in range(7)]
sd=[[(sum((R[p][k][b]-mean[k][b])**2 for p in range(3))/2)**0.5 for b in range(NB)] for k in range(7)]
mid=[i for i,f in enumerate(F) if 300<=f<=3200]
lev=[sum(mean[k][b] for b in mid)/len(mid) for k in range(7)]
FLOOR={'FL':80,'FR':80,'C':160,'SL':160,'SR':160,'HL':120,'HR':120}
# target tone, dB re the speaker's own 300 Hz-3 kHz level: the two surrounds' mean, drawn smooth
TGT={50:4,63:4,79:4,100:4,126:4,159:4,200:4,252:3.5,317:2.5,400:1.5,504:0.7,635:0,800:0,1008:0,1270:0,1600:0,2016:-1.0,2540:-1.3,
     3200:-1.7,4032:-2.3,5080:-3.0,6400:-3.8,8063:-4.3,10159:-5.0,12800:-5.8,16127:-6.5}
def bandpts(fc): return [fc*2**((i-3)/6/3.0) for i in range(7)]
def peak(f0,q,g):
    A=10**(g/40); w=2*math.pi*f0/RATE; al=math.sin(w)/(2*q); cs=math.cos(w)
    return (1+al*A,-2*cs,1-al*A,1+al/A,-2*cs,1-al/A)
def hshelf(f0,g):
    A=10**(g/40); w=2*math.pi*f0/RATE; cs=math.cos(w); root=2*math.sqrt(A)*math.sin(w)/2*math.sqrt(2)
    return (A*((A+1)+(A-1)*cs+root),-2*A*((A-1)+(A+1)*cs),A*((A+1)+(A-1)*cs-root),(A+1)-(A-1)*cs+root,2*((A-1)-(A+1)*cs),(A+1)-(A-1)*cs-root)
def mag2(c,f):
    z=cmath.exp(-2j*math.pi*f/RATE); return abs((c[0]+c[1]*z+c[2]*z*z)/(c[3]+c[4]*z+c[5]*z*z))**2
def coef(flt): return hshelf(flt[1],flt[3]) if flt[0]=='HS' else peak(flt[1],flt[2],flt[3])
def resp(filters):
    cs=[coef(x) for x in filters]; out=[]
    for fc in F:
        p=0
        for f in bandpts(fc):
            m=1.0
            for c in cs: m*=mag2(c,f)
            p+=m
        out.append(10*math.log10(p/7))
    return out
FILL=resp([('PK',110.0,2.5,4.0)])          # the bass fill that stays on everything
def wanted(k):
    n=NAMES[k]; C=[]
    raw=[TGT[f]-(mean[k][b]-lev[k]+(FILL[b] if f<400 else 0.0)) for b,f in enumerate(F)]
    for b,f in enumerate(F):
        if f<FLOOR[n]*0.99: C.append(None); continue
        d=raw[b]
        # above the bass, a wiggle one band wide is a reflection, not the speaker: take it with its neighbours
        if f>300 and 0<b<NB-1: d=(raw[b-1]+2*raw[b]+raw[b+1])/4
        # a hole far deeper than the bands beside it is a cancellation, and boosting into one only wastes headroom
        if 0<b<NB-1 and raw[b]>6 and raw[b]-max(raw[b-1],raw[b+1])>5: d=0.0
        w=1.0/(1.0+(sd[k][b]/max(abs(d),0.5))**2)     # a deviation the positions disagree on is trusted less
        c=d*w
        hi=4.0 if f>=8000 else 5.0
        c=max(-7.0,min(hi,c))
        if n in('HL','HR'):
            # heights: the bass peak they share with the fronts, and their tilt; nothing in between
            if 250<f<6000: c=0.0
            c=max(min(c,0.0),-6.0 if f<300 else -5.0)
        C.append(c)
    return C
def err(filters,C):
    r=resp(filters); return sum((C[b]-r[b])**2 for b in range(NB) if C[b] is not None)
def fit(C,maxpk=4):
    fl=[]; e=err(fl,C)
    # a high shelf first, if the top of the band wants one
    best=None
    for fc in (5000,6500,8000,10000,12000):
        for g in [x*0.5 for x in range(-18,9)]:
            if g==0: continue
            e2=err([('HS',fc,0,g)],C)
            if best is None or e2<best[0]: best=(e2,('HS',fc,0,g))
    if best[0]<e-6: fl.append(best[1]); e=best[0]
    for _ in range(maxpk):
        r=resp(fl); res=[(abs(C[b]-r[b]),b) for b in range(NB) if C[b] is not None]
        m,b=max(res)
        if m<1.0: break
        best=None
        for fm in (0.89,1.0,1.12):
            for q in ((0.7,1.0,1.4,2.0,3.0) if F[b]<300 else (0.7,1.0,1.4,2.0)):
                for gm in (0.7,0.85,1.0,1.15,1.3):
                    g=max(-8,min(5,(C[b]-r[b])*gm))
                    cand=fl+[('PK',F[b]*fm,q,g)]
                    e2=err(cand,C)
                    if best is None or e2<best[0]: best=(e2,cand)
        if best[0]>e-1.5: break
        fl,e=best[1],best[0]
    for _ in range(40):                      # polish
        improved=False
        for i in range(len(fl)):
            t,f0,q,g=fl[i]
            for cand in [(t,f0*1.04,q,g),(t,f0/1.04,q,g),(t,f0,q*1.12,g),(t,f0,q/1.12,g),(t,f0,q,g+0.25),(t,f0,q,g-0.25)]:
                if t=='PK' and not(0.6<=cand[2]<=(3.5 if f0<300 else 2.0)): continue
                if not(-8<=cand[3]<=5): continue
                trial=fl[:i]+[cand]+fl[i+1:]; e2=err(trial,C)
                if e2<e-1e-4: fl,e=trial,e2; improved=True
        if not improved: break
    return [x for x in fl if abs(x[3])>=0.5]
out={}
for k,n in enumerate(NAMES):
    C=wanted(k); fl=fit(C); r=resp(fl)
    post=[mean[k][b]-lev[k]+r[b] for b in range(NB)]
    gain=sum(r[b] for b in mid)/len(mid)
    out[n]={'filters':fl,'midgain':gain,'lev':lev[k]-lev[0]}
    print('\n%s  (level %+.1f dB re FL; filters raise its 300 Hz-3 kHz level by %+.1f dB)'%(n,lev[k]-lev[0],gain))
    for t,f0,q,g in sorted(fl,key=lambda x:x[1]): print('   %s %6.0f Hz  Q %.2f  %+5.2f dB'%(t,f0,q,g) if t=='PK' else '   %s %6.0f Hz          %+5.2f dB'%(t,f0,g))
    print('   Hz      '+' '.join('%5d'%f for f in F if f>=FLOOR[n]*0.99))
    print('   wanted  '+' '.join('%+5.1f'%C[b] for b in range(NB) if C[b] is not None))
    print('   filters '+' '.join('%+5.1f'%r[b] for b in range(NB) if C[b] is not None))
    print('   before  '+' '.join('%+5.1f'%(mean[k][b]-lev[k]+(FILL[b] if F[b]<400 else 0)-TGT[F[b]]) for b in range(NB) if C[b] is not None))
    print('   after   '+' '.join('%+5.1f'%(post[b]+(FILL[b] if F[b]<400 else 0)-TGT[F[b]]) for b in range(NB) if C[b] is not None))
# trims: bring every bed speaker's corrected 300 Hz-3 kHz level to the quietest one's
bed=['FL','FR','C','SL','SR']
final={n:out[n]['lev']+out[n]['midgain'] for n in bed}
lo=min(final.values())
print()
for n in bed: out[n]['trim']=lo-final[n]; print('trim %s %+.2f dB'%(n,out[n]['trim']))
for n in ('HL','HR'): out[n]['trim']=0.0
