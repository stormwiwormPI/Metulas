"""pbf.py Message...  : field numbers and types of Valve's messages"""
import re,sys,glob
t=''.join(open(p,encoding='utf-8',errors='replace').read() for p in ['steam/steamui/chunk~2dcc5aaf7.js','steam/steamui/library.js'])
for c in sys.argv[1:]:
    for m in list(re.finditer('return"%s"'%c,t))[:1] or [None]:
        if not m: print(c,'NOT FOUND'); continue
        i=m.start(); j=t.rfind('fields:{',0,i); s=t[j+8:i]
        print(c,' '.join('%s=%s%s:%s'%(a,n,'*' if ',r:!0' in r else '',(re.search(r'br:\w+\.\w+\.read(\w+)',r) or re.search(r'(c):',r) or [0,'?'])[1]) for a,n,r in re.findall(r'(\w+):\{n:(\d+)([^}]*)\}',s)))
