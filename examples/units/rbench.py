import sys, subprocess as sp, time,statistics as st,random,os
os.sched_setaffinity(0,{2})
old='../ftlc/build/algebra'
new='../native061/build/stage1'
h=['-I../overlay','-I../native061/src/rt/prelude']
jobs={'full':[old],'mp':[old,*h,'-DREAL'],'small':[old,*h],'header':[new,*h],'image':[new,'-I../overlay','-DEMBED']}
src='moppe/terrain/river.cc'
flags=sys.argv[1:]
baseline=None
for k,c in jobs.items():
    exe='../r-'+k
    sp.run([*c,*flags,src,'../rprobe.cc','-o',exe],check=True)
    data=sp.check_output([exe]);assert len(data)==120136,len(data)
    if baseline is None:baseline=data
    assert data==baseline,k
    print(k,len(data),'matched',flush=True)
for mode in ['-c','-fsyntax-only']:
    samples={k:[] for k in jobs}
    rng=random.Random(42)
    for i in range(32):
        for k in rng.sample(list(jobs),len(jobs)):
            cmd=[*jobs[k],*flags,mode,src]+(['-o','../river.o'] if mode=='-c' else [])
            t=time.perf_counter();sp.run(cmd,check=True);elapsed=time.perf_counter()-t
            if i: samples[k].append(elapsed*1000)
    for k,v in samples.items():print(mode,k,'ms median, q1 q3',round(st.median(v),2),[round(x,2) for x in st.quantiles(v)[::2]],flush=True)
