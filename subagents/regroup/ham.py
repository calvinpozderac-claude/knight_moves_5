import sys
sq=lambda s:(ord(s[0])-97)+8*(int(s[1])-1)
S=[sq(x) for x in "a2 a3 a4 a5 a6 a7 a8 b2 b3 b4 b5 b6 b7 b8 c3 c4 c5 c6 c7 c8 d3 d4 d5 d6 d7 d8 e7 e8 f7 f8 g8".split()]
Sset=set(S)
def nb(i):
    x,y=i%8,i//8
    for dx,dy in((1,0),(-1,0),(0,1),(0,-1)):
        X,Y=x+dx,y+dy
        if 0<=X<8 and 0<=Y<8 and X+8*Y in Sset: yield X+8*Y
nm=lambda i:chr(97+i%8)+str(i//8+1)
start=sq(sys.argv[1]); end=sq(sys.argv[2])
paths=[]
def dfs(p,path,seen):
    if len(path)==len(S):
        if p==end: paths.append(list(path))
        return
    for q in nb(p):
        if q not in seen:
            seen.add(q); path.append(q); dfs(q,path,seen); path.pop(); seen.discard(q)
dfs(start,[start],{start})
print(len(paths))
for p in paths: print(" ".join(nm(i) for i in p))
