import re,collections,sys
p='docs/COMMANDS_READINESS.md'
L=open(p,encoding='utf-8').read().split('\n')
pat=re.compile(r'^([│ ├└─]*)(.+?) — (\d+) %$')
allleaves=[]; out=list(L)
i=0; secs=[]
while i<len(L):
    m=re.match(r'^## (.+?) — \d+ % \((\d+) команд\w*\)$',L[i])
    if m:
        hdr=i; j=i+1
        while not L[j].startswith('```'): j+=1
        k=j+1; items=[]
        while not L[k].startswith('```'):
            mm=pat.match(L[k])
            if mm: items.append([k,len(mm.group(1)),mm.group(2),int(mm.group(3))])
            k+=1
        leaves=[]
        for a,it in enumerate(items):
            isleaf= a+1==len(items) or items[a+1][1]<=it[1]
            if isleaf: leaves.append(it[3])
            else:
                vals=[]
                for b in range(a+1,len(items)):
                    if items[b][1]<=it[1]: break
                    if b+1==len(items) or items[b+1][1]<=items[b][1]: vals.append(items[b][3])
                v=round(sum(vals)/len(vals))
                out[it[0]]=re.sub(r' — \d+ %$',f' — {v} %',L[it[0]])
        n=len(leaves); avg=round(sum(leaves)/n)
        w='команда' if n%10==1 and n%100!=11 else ('команды' if n%10 in (2,3,4) and n%100 not in (12,13,14) else 'команд')
        out[hdr]=f'## {m.group(1)} — {avg} % ({n} {w})'
        secs.append((m.group(1),n,avg)); allleaves+=leaves; i=k
    i+=1
c=collections.Counter(allleaves); n=len(allleaves)
dist=', '.join(f'{v} % — {c[v]}' for v in sorted(c,reverse=True))
w='команда' if n%10==1 and n%100!=11 else ('команды' if n%10 in (2,3,4) and n%100 not in (12,13,14) else 'команд')
for a,l in enumerate(out):
    if l.startswith('**Итого:'):
        out[a]=f'**Итого: {n} {w}, средняя готовность {round(sum(allleaves)/n)} %.** Распределение: {dist}.'
        out.insert(a+1,sys.argv[1]); break
open(p,'w',encoding='utf-8').write('\n'.join(out))
print(secs, n, round(sum(allleaves)/n), dist)
