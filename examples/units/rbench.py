import glob, os, random, statistics as st, subprocess as sp, sys, time
os.sched_setaffinity(0,{2})
old='../ftlc/build/algebra'
new='../native061/build/stage1'
ex='../native061/examples/units'
h=['-I'+ex+'/overlay','-I../native061/src/rt/prelude']
jobs={'full':[old],'mp':[old,*h,'-DREAL'],'small':[old,*h,'-DPORTABLE_DIMENSIONS'],
      'portable':[new,*h,'-DPORTABLE_DIMENSIONS'],'header':[new,*h],'image':[new,h[0],'-DEMBED']}
src='moppe/terrain/river.cc'
flags=sys.argv[1:]
baseline=None
for k,c in jobs.items():
    exe='../r-'+k
    sp.run([*c,*flags,src,ex+'/rprobe.cc','-o',exe],check=True)
    data=sp.check_output([exe]);assert len(data)==120136,len(data)
    if baseline is None:baseline=data
    assert data==baseline,k
    print(k,len(data),'matched',flush=True)
vector=['tests/units_test.cc','tests/quaternion_test.cc','tests/mat4_test.cc']
v='-I'+ex+'/vector'
mp_headers=['-I'+os.environ['UNITS']+'/src/'+part+'/include' for part in ('core','systems','utility')]
vectors={'real':[old], 'narrow':[old,*mp_headers,v,'-DREAL'],
         'compact':[old,v,*h,'-DPORTABLE_DIMENSIONS'], 'vector':[new,v]}
for label,cmd in vectors.items():
    exe='../r-'+label+'-tests'
    sp.run([*cmd,*flags,'tests/test_main.cc',*vector,*glob.glob('third_party/core-math/binary32/*/*.c'),'-o',exe],check=True)
    sp.run([exe],check=True)
    jobs[label]=cmd
for mode in ['-c','-fsyntax-only']:
    samples={k:[] for k in jobs}
    rng=random.Random(42)
    for i in range(32):
        for k in rng.sample(list(jobs),len(jobs)):
            sources=vector[:1] if k in vectors else [src]
            cmd=[*jobs[k],*flags,mode,*sources]+(['-o','../river.o'] if mode=='-c' else [])
            t=time.perf_counter();sp.run(cmd,check=True);elapsed=time.perf_counter()-t
            if i: samples[k].append(elapsed*1000)
    for k,v in samples.items():print(mode,k,'ms median, q1 q3',round(st.median(v),2),[round(x,2) for x in st.quantiles(v)[::2]],flush=True)
