"""btrfs.py <img> <partition start sector> ls <out.txt> | get <outdir> <path or prefix/>...   (read-only, single device)"""
import sys,struct,os,mmap,zlib,pickle
import zstandard
f=open(sys.argv[1],'rb'); mm=mmap.mmap(f.fileno(),0,access=mmap.ACCESS_READ); P=int(sys.argv[2])*512
sb=mm[P+0x10000:P+0x10000+4096]; assert sb[0x40:0x48]==b'_BHRfS_M'
root,chroot=struct.unpack_from('<QQ',sb,0x50); sector,node=struct.unpack_from('<II',sb,0x90); chunks=[]
def addchunk(log,d,o):
    ln,own,sl,ty=struct.unpack_from('<4Q',d,o); ns,ss=struct.unpack_from('<HH',d,o+44); st=[struct.unpack_from('<QQ',d,o+48+i*32) for i in range(ns)]
    if (log,ln,st[0][1]) not in chunks: chunks.append((log,ln,st[0][1]))
    assert not ty&(8|64|128|256),'raid'
    return 48+ns*32
n=struct.unpack_from('<I',sb,0xa0)[0]; a=sb[0x32b:0x32b+n]; o=0
while o<n: _,_,lg=struct.unpack_from('<QBQ',a,o); o+=17; o+=addchunk(lg,a,o)
def phys(l):
    for c,ln,p in chunks:
        if c<=l<c+ln: return P+p+l-c
    raise KeyError(hex(l))
def rd(l,n): a=phys(l); return mm[a:a+n]
def walk(l):
    b=rd(l,node); ni,lv=struct.unpack_from('<IB',b,96)
    if lv:
        for i in range(ni): yield from walk(struct.unpack_from('<Q',b,101+i*33+17)[0])
    else:
        for i in range(ni):
            oid,ty,of,do,ds=struct.unpack_from('<QBQII',b,101+i*25); yield oid,ty,of,b[101+do:101+do+ds]
for oid,ty,of,d in list(walk(chroot)):
    if ty==228: addchunk(of,d,0)
roots={}; names={}
for oid,ty,of,d in walk(root):
    if ty==132: roots[oid]=struct.unpack_from('<Q',d,176)[0]
    if ty==156: par=of; names[of]=(oid,)+struct.unpack_from('<Q',d,0)+(d[18:18+struct.unpack_from('<H',d,16)[0]].decode(),)
cache=sys.argv[1]+'.%s.idx'%sys.argv[2]
if os.path.exists(cache): files,links,ext=pickle.load(open(cache,'rb'))
else:
    files={}; links={}; ext={}
    def tree(rid,base):
        ino={}; dirs={}; ex={}
        for oid,ty,of,d in walk(roots[rid]):
            if ty==1: ino[oid]=(struct.unpack_from('<Q',d,16)[0],struct.unpack_from('<I',d,52)[0])
            elif ty==96:
                k,kt,ko=struct.unpack_from('<QBQ',d,0); nl=struct.unpack_from('<H',d,27)[0]; dirs.setdefault(oid,[]).append((k,kt,d[30:30+nl].decode('utf-8','replace')))
            elif ty==108:
                if d[20]==0: ex.setdefault(oid,[]).append((of,d[16],0,0,0,struct.unpack_from('<Q',d,8)[0],bytes(d[21:])))
                else: a,b,c,e=struct.unpack_from('<4Q',d,21); ex.setdefault(oid,[]).append((of,d[16],a,b,c,e,struct.unpack_from('<Q',d,8)[0]))
        def go(i,path):
            for k,kt,nm in dirs.get(i,[]):
                p=path+'/'+nm
                if kt==132: tree(k,p); continue
                if k not in ino: continue
                sz,md=ino[k]
                if md&0o170000==0o040000: go(k,p)
                else:
                    files[p]=(sz,md); ext[p]=ex.get(k,[])
        go(256,base)
    tree(5,''); pickle.dump((files,links,ext),open(cache,'wb'))
def data(p):
    sz=files[p][0]; out=bytearray(sz)
    for e in ext[p]:
        of,co=e[0],e[1]
        if e[2]==0 and len(e)==7 and isinstance(e[6],bytes): raw=e[6]; ram=e[5]; off=0; num=ram
        elif e[2]==0: continue
        else: raw=rd(e[2],e[3]); off,num,ram=e[4],e[5],e[6]
        if co==1: raw=zlib.decompressobj().decompress(raw)
        elif co==3: raw=zstandard.ZstdDecompressor().decompressobj().decompress(raw)
        elif co: raise ValueError('lzo')
        s=raw[off:off+num]; s=s[:max(0,sz-of)]; out[of:of+len(s)]=s
    return bytes(out)
if sys.argv[3]=='ls':
    open(sys.argv[4],'w',encoding='utf-8').write('\n'.join('%d\t%o\t%s'%(v[0],v[1],k) for k,v in sorted(files.items()))); print(len(files),'files',sum(v[0] for v in files.values())//1048576,'MiB; roots',{k:names.get(k) for k in roots if k>255 or k==5})
else:
    out=sys.argv[4]; cnt=0
    for want in sys.argv[5:]:
        for p in files:
            if p==want or (want.endswith('/') and p.startswith(want)):
                q=os.path.join(out,*[x.replace(':','_') for x in p.strip('/').split('/')]); os.makedirs(os.path.dirname(q),exist_ok=True); d=data(p); cnt+=1
                if files[p][1]&0o170000==0o120000: open(q+'.link','wb').write(d)
                else: open(q,'wb').write(d)
    print(cnt,'written')
