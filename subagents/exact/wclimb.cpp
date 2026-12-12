// Weighted climb / h8-sink search: from the position after the first k moves of a tour, find strict moves that
// put the knight on a point at h8's altitude (or, with GOAL, sink h8 to altitude <= GOAL) while landing as few
// times as possible on "costly" squares (e.g. the dance's sitters). IDDFS over (cost bound C, depth bound D).
// build: g++ -O2 -std=c++17 -o wclimb subagents/exact/wclimb.cpp
// usage: ./wclimb TOUR k COSTLY_SQUARES maxdepth maxcost lgTT time [GOAL]
#include "../../src/eng.h"
#include <chrono>
static uint64_t COST=0; static long long nodes=0;
struct TE{uint64_t h; int8_t rem; int8_t c;};
static vector<TE> tt; static uint64_t mask; static vector<pair<int,int>> path,found;
static std::chrono::steady_clock::time_point t0; static double TLIM; static bool to=false; static int C; static int GOAL=-999;
static bool dfs(const S& s,int rem,int c){
  if(GOAL==-999 ? (s.pos!=A1 && s.alt[s.pos]==s.alt[H8]) : s.alt[H8]<=GOAL){found=path;return true;}
  if(rem==0||to) return false;
  if((++nodes&0xFFFFF)==0 && std::chrono::duration<double>(std::chrono::steady_clock::now()-t0).count()>TLIM){to=true;return false;}
  int gap=s.alt[H8]-s.alt[s.pos]; if(gap>2*rem) return false;
  uint64_t h=hashS(s,true); TE& e=tt[h&mask];
  if(e.h==h && e.rem>=rem && e.c<=c) return false;
  e.h=h; e.rem=rem; e.c=c;
  vector<pair<int,int>> mv; pinned_moves(s,3,false,mv);
  for(auto&[d,q]:mv){ int nc=c+((COST>>q)&1); if(nc>C) continue; S n=s; apply_move(n,d,q); path.push_back({d,q}); if(dfs(n,rem-1,nc)) return true; path.pop_back(); }
  return false;
}
int main(int argc,char**argv){ init_board();
  std::ifstream in(argv[1]); string l,line; while(getline(in,l)) if(l.find('(')!=string::npos){line=l;break;}
  int k=atoi(argv[2]); string fs=argv[3]; for(size_t p=0;p+1<fs.size();p+=3) COST|=1ULL<<((fs[p]-'a')+8*(fs[p+1]-'1'));
  int maxd=atoi(argv[4]), maxc=atoi(argv[5]), lg=atoi(argv[6]); TLIM=atof(argv[7]); if(argc>8) GOAL=atoi(argv[8]);
  S s=start_state(); size_t c=0; int i=0;
  while(i<k&&(c=line.find('(',c))!=string::npos){int w;char sq[3];sscanf(line.c_str()+c,"(%d, %2s)",&w,sq);c++;int q=(sq[0]-'a')+8*(sq[1]-'1');int n=group_n(s,s.pos);apply_move(s,w?w/n:0,q);i++;}
  int pre=0; for(int x=0;x<64;x++) if(COST>>x&1) pre+=s.vis[x];
  printf("after %d moves: knight %s, T=%d, costly visits so far %d\n",k,nm(s.pos).c_str(),s.T,pre); fflush(stdout);
  tt.resize(1ULL<<lg); mask=(1ULL<<lg)-1; t0=std::chrono::steady_clock::now();
  for(C=0;C<=maxc&&!to;C++){
    for(auto&e:tt) e=TE{0,-1,0};
    for(int d=1; d<=maxd && !to; d++){
      path.clear(); if(dfs(s,d,0)){ S t=s; string o; int cc=0; for(auto&[dd,q]:found){int T0=t.T;apply_move(t,dd,q);char b[32];snprintf(b,32," (%d,%s)",t.T-T0,nm(q).c_str());o+=b; cc+=(COST>>q)&1;}
        printf("COST %d CLIMB in %d moves (nodes %lld, %.0fs):%s -> T=%d\n",cc,d,nodes,std::chrono::duration<double>(std::chrono::steady_clock::now()-t0).count(),o.c_str(),t.T); fflush(stdout); path.clear(); return 0; }
    }
    printf("  cost %d: none within depth %d (nodes %lld, %.0fs)\n",C,maxd,nodes,std::chrono::duration<double>(std::chrono::steady_clock::now()-t0).count()); fflush(stdout);
    next:;
  }
  if(to) printf("TIMEOUT\n");
}
