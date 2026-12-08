import os,shutil,filecmp,sys,subprocess
gen=os.path.expanduser(sys.argv[1]); RT=os.path.expanduser('~/build/tekpun/PS2Recomp/ps2xRuntime')
runner=RT+'/src/runner'; inc=RT+'/include'; H={'ps2_recompiled_functions.h','ps2_recompiled_stubs.h'}
names=set(os.listdir(gen)); ch=ad=0
tmp='/tmp/reg_fixed.cpp'; shutil.copyfile(gen+'/register_functions.cpp',tmp)
subprocess.run(['python3',os.path.expanduser('~/build/tekpun/fixreg.py'),tmp],check=True,capture_output=True)
for n in sorted(names):
    src=tmp if n=='register_functions.cpp' else os.path.join(gen,n)
    dst=os.path.join(inc if n in H else runner,n)
    if os.path.exists(dst):
        if filecmp.cmp(src,dst,shallow=False): continue
        ch+=1
    else: ad+=1
    shutil.copyfile(src,dst)
for n in os.listdir(os.path.expanduser('~/build/tekpun/overrides')):
    s=os.path.expanduser('~/build/tekpun/overrides/')+n; d=os.path.join(runner,n)
    if not os.path.exists(d) or not filecmp.cmp(s,d,shallow=False): shutil.copyfile(s,d); ch+=1
    names.add(n)
rm=0
for n in os.listdir(runner):
    if n.endswith('.cpp') and n not in names: os.remove(os.path.join(runner,n)); rm+=1
# hooks: the generated function that starts at each address calls the TeKComps handler instead (direct calls
# between recompiled functions never pass the function table, so replaceFunction alone does not reach them)
import re
hooks={}
for l in open(os.path.expanduser('~/build/tekpun/hooks.txt')):
    l=l.split('#')[0].split()
    if len(l)==2: hooks[int(l[0],16)]=l[1]
for addr,handler in hooks.items():
    for n in os.listdir(runner):
        m=re.match(r'^[A-Za-z0-9_]*?_?0*%x_0x[0-9a-f]+\.cpp$' % addr, n)
        if not m: continue
        p2=os.path.join(runner,n); src=open(p2).read()
        if 'TEKCOMPS HOOK' in src: continue
        fm=re.search(r'^void ([A-Za-z0-9_]+)\(uint8_t\* rdram, R5900Context\* ctx, PS2Runtime \*runtime\) \{', src, re.M)
        name=fm.group(1)
        src=src.replace('void %s(uint8_t* rdram' % name, 'void %s_tekorig(uint8_t* rdram' % name, 1)
        src+=('\n// TEKCOMPS HOOK: 0x%x -> %s (tools hooks.txt)\nvoid %s(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime);\n'
              'void %s(uint8_t* rdram, R5900Context* ctx, PS2Runtime *runtime) {\n'
              '    %s(rdram, ctx, runtime);\n    ctx->pc = GPR_U32(ctx, 31);\n}\n') % (addr,handler,handler,name,handler)
        open(p2,'w').write(src); ch+=1; print('hooked',n,'->',handler)
print('changed',ch,'added',ad,'removed',rm)
