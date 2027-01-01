"""asar.py <file.asar> ls <out.txt> | get <outdir> <regex>"""
import sys,struct,json,os,re
f=open(sys.argv[1],'rb'); _,hs,_,js=struct.unpack('<4I',f.read(16)); h=json.loads(f.read(js)); base=8+hs; L=[]
def go(n,p):
    for k,v in n['files'].items():
        q=p+'/'+k if p else k
        if 'files' in v: go(v,q)
        elif 'link' not in v: L.append((q,int(v['size']),int(v.get('offset',-1)),v.get('unpacked',False)))
go(h,'')
if sys.argv[2]=='ls': open(sys.argv[3],'w',encoding='utf-8').write('\n'.join('%d\t%s'%(s,q) for q,s,_,_ in L)); print(len(L))
else:
    r=re.compile(sys.argv[4]); n=0
    for q,s,o,u in L:
        if r.search(q):
            if u: d=open(os.path.join(sys.argv[1]+'.unpacked',q),'rb').read()
            else: f.seek(base+o); d=f.read(s)
            p=os.path.join(sys.argv[3],*[re.sub(r'[:*?"<>|]','_',x) for x in q.split('/')]); os.makedirs(os.path.dirname(p),exist_ok=True); open(p,'wb').write(d); n+=1
    print(n,'files')
