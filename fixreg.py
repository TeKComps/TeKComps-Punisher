import re,sys
p=sys.argv[1]; src=open(p).read().split('\n')
head=[];ents=[];i=0
pat=re.compile(r'^\s+g_ps2RecompiledFunctionTable\[(\d+)\] = ([A-Za-z0-9_]+);')
out=[]
for l in src:
    m=pat.match(l)
    if m: ents.append((m.group(1),m.group(2)))
pre=src[:src.index('namespace {')]
body='\n'.join(pre)+'\nnamespace {\nstruct GeneratedFunctionTableEntry { uint32_t slot; PS2Runtime::RecompiledFunction fn; };\nstatic const GeneratedFunctionTableEntry kGeneratedFunctionTableEntries[] = {\n'
body+=''.join(f'{{{s}u,{f}}},\n' for s,f in ents)
body+='};\nstruct GeneratedFunctionTableInitializer {\n    GeneratedFunctionTableInitializer() {\n        for (const auto &e : kGeneratedFunctionTableEntries) g_ps2RecompiledFunctionTable[e.slot] = e.fn;\n    }\n};\nstatic const GeneratedFunctionTableInitializer g_generatedFunctionTableInitializer;\n}\n'
open(p,'w').write(body); print(len(ents))
