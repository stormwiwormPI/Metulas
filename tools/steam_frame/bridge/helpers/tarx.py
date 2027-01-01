"""tarx.py <x.tar.zst> ls <out.txt> | get <outdir> <regex>"""
import sys,tarfile,zstandard,os,re
f=zstandard.ZstdDecompressor().stream_reader(open(sys.argv[1],'rb'),read_size=1<<20); t=tarfile.open(fileobj=f,mode='r|')
if sys.argv[2]=='ls':
    n=0
    with open(sys.argv[3],'w',encoding='utf-8') as o:
        for m in t: o.write('%d\t%s\t%s%s\n'%(m.size,m.type.decode(),m.name,' -> '+m.linkname if m.linkname else '')); n+=1
    print(n)
else:
    r=re.compile(sys.argv[4]); n=0; root=os.path.abspath(sys.argv[3])
    for m in t:
        if m.isfile() and r.search(m.name):
            p=os.path.abspath(os.path.join(root,*[re.sub(r'[:*?"<>|]','_',x) for x in m.name.split('/') if x not in('','.','..')]))
            if not p.startswith(root): continue
            os.makedirs(os.path.dirname(p),exist_ok=True); open(p,'wb').write(t.extractfile(m).read()); n+=1
    print(n,'files')
