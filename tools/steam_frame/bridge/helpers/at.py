"""at.py <file> <line:col> before after : code at an error position (positions are those of the patched file)"""
import sys,json
sys.stdout.reconfigure(encoding='utf-8')
f=sys.argv[1]; t=open('steam/steamui/'+f,encoding='utf-8',errors='replace').read()
for x,y in json.load(open('../bridge/patches.json'))['8801'].get('/'+f,[]): t=t.replace(x,y,1)
l,c=map(int,sys.argv[2].split(':')); L=t.split('\n')[l-1]; print(L[max(0,c-int(sys.argv[3])):c+int(sys.argv[4])])
