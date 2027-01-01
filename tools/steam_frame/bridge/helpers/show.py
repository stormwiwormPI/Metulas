"""show.py  'regex' before after [n] ... (repeat groups separated by --)"""
import re,sys
sys.stdout.reconfigure(encoding='utf-8')
t=open(__import__('os').environ.get('F','steam/steamui/chunk~2dcc5aaf7.js'),encoding='utf-8',errors='replace').read()
a=sys.argv[1:]; g=[[]]
for x in a:
    if x=='--': g.append([])
    else: g[-1].append(x)
for q in g:
    p=q[0]; b=int(q[1]); c=int(q[2]); n=int(q[3]) if len(q)>3 else 1
    ms=list(re.finditer(p,t)); print('#####',p,len(ms))
    for m in ms[:n]: print('@%d '%m.start()+t[max(0,m.start()-b):m.end()+c].replace('\n',' '),'\n')
