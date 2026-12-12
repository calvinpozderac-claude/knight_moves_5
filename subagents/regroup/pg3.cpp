// Exact best walk along a given path of dance squares (moves only between path neighbours, any order,
// visit caps, pinned waits), from a position of a tour; the walk may finish into h8 whenever legal.
// usage: pwalk TOUR K MODE < paths   (MODE 1: regroup dance squares by colour)
#include "../../src/eng.h"
#include <unordered_map>
#include <iostream>
static int P[40], L, idx[64]; static std::unordered_map<uint64_t,int> memo; static long nodes; static int WIN=1;
static int typ(int p,int q){for(int k=0;k<NBN[p];k++) if(NBQ[p][k]==q) return NBT[p][k]; return -1;}
static int ENDD=8;
static int endsearch(const S& s,int depth){ // best extra minutes to finish into h8, any pinned moves
  vector<pair<int,int>> mv; pinned_moves(s,3,true,mv); int best=-1000000;
  for(auto [d,q]:mv){ int w=d*group_n(s,s.pos)*(d>0);
    if(q==H8){ best=max(best,w); continue; }
    if(depth==0) continue; S c=s; apply_move(c,d,q); int r=endsearch(c,depth-1); if(r>-1000000) best=max(best,w+r); }
  return best;
}
static std::mt19937 RNG(1); static double EPS=0;
static int bestEnd; static int walk(S s,int m, vector<pair<int,int>>* out){ // greedy: stay in window while possible, else advance
  vector<pair<int,int>> mv;
  while(true){ pinned_moves(s,3,true,mv); int j=idx[s.pos];
    int fin=-1; for(auto [d,q]:mv) if(q==H8) fin=max(fin,d);
    vector<pair<int,pair<int,int>>> c; // (priority,(d,q))
    for(auto [d,q]:mv){ if(q==H8||idx[q]<0||abs(idx[q]-j)>WIN||idx[q]<m-1||d<3) continue;
      int pr = (idx[q]<=m?100:0) + d; if(EPS>0 && std::uniform_real_distribution<>(0,1)(RNG)<EPS) pr=RNG()%200; c.push_back({pr,{d,q}}); }
    if(c.empty()){ if(fin<0){ int e=endsearch(s,ENDD); if(e>-1000000) return s.T+e; if(getenv("DBG")) fprintf(stderr,"stuck at %s idx %d m %d T %d h8 %d knight %d\n",nm(s.pos).c_str(),j,m,s.T,s.alt[H8],s.alt[s.pos]); return -1000000;} int w=fin*group_n(s,s.pos); if(out) out->push_back({fin,H8}); return s.T+w; }
    if(m>=26 && getenv("ENDALL")){ int e=endsearch(s,ENDD); if(e>-1000000) bestEnd=max(bestEnd,s.T+e);} sort(c.rbegin(),c.rend()); auto [d,q]=c[0].second; if(out) out->push_back({d,q}); apply_move(s,d,q); m=max(m,idx[q]); }
}
int main(int argc,char**argv){ init_board();
 std::ifstream in(argv[1]); string l,line; while(getline(in,l)) if(l.find('(')!=string::npos){line=l;break;}
 int K=atoi(argv[2]), MODE=atoi(argv[3]); if(argc>4) WIN=atoi(argv[4]); S s=start_state(); size_t k=0; int i=0;
 while((k=line.find('(',k))!=string::npos && i<K){ int w; char sq[3]; sscanf(line.c_str()+k,"(%d, %2s)",&w,sq); k++;
  int q=(sq[0]-'a')+8*(sq[1]-'1'); int n=group_n(s,s.pos); int d=w?w/n:0; apply_move(s,d,q); i++;}
 string pl; int bestAll=0;
 while(getline(cin,pl)){ L=0; for(int x=0;x<64;x++) idx[x]=-1;
   for(size_t c=0;c+1<pl.size();){ if(pl[c]==' '){c++;continue;} int q=(pl[c]-'a')+8*(pl[c+1]-'1'); idx[q]=L; P[L++]=q; c+=2; }
   S t=s; int hi=t.alt[t.pos], col=(t.pos%8+t.pos/8)&1; long sd=0;
   if(MODE>=2) for(int x=1;x<L;x++) t.vis[P[x]]=0; if(getenv("KEEP")){ for(const char*c=getenv("KEEP");*c;){ if(*c==','){c++;continue;} t.vis[(c[0]-'a')+8*(c[1]-'1')]++; c+=2; } }
   if(MODE==1||MODE==2) for(int x=0;x<L;x++){ int q=P[x]; int a=((q%8+q/8)&1)==col?hi:hi-2; sd+=a-t.alt[q]; t.alt[q]=a; }
   vector<pair<int,int>> bo,o; int T=walk(t,0,&bo); for(int r=0;r<2000;r++){EPS=0.15; o.clear(); int x=walk(t,0,&o); if(x>T){T=x;bo=o;}} if(getenv("EMIT")){ FILE*f=fopen(getenv("EMIT"),"w"); S u=t; for(auto [d,q]:bo){int p=u.pos; apply_move(u,d,q); fprintf(f,"%s %d %d\n",nm(q).c_str(),u.alt[q]-u.alt[p],d);} fprintf(f,"# T %d\n",u.T); fclose(f);} EPS=0; T-= (int)sd;
   if(T>bestAll) bestAll=T;
   printf("%d (open adj %+ld) nodes %ld : %s\n",T,-sd,nodes,pl.c_str()); fflush(stdout);
 }
}
