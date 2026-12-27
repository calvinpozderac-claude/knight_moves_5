// count31: the families of dance paths by the pair of squares they leave out, and by number of squares and last square.
//   ./build/count31
#include "../src/boardvalue2.h"
int main() {
  initTables(), initDance();
  Families F;
  F.build();
  map<string, pair<int, map<string, int>>> unused;
  map<tuple<int, string, bool>, int> n;
  for (auto& f : F.list) {
    string t;
    for (int k = 1; k < 32; k++)
      if (!(f.squares >> k & 1) && !(f.squares >> (63 - k) & 1)) t += nm(k) + "/" + nm(63 - k) + " ";
    unused[t].first++, unused[t].second[nm(f.last)]++;
    n[{f.m, nm(f.last), (f.squares >> 1 & 1) || (f.squares >> 62 & 1)}]++;
  }
  for (auto& [t, x] : unused) {
    printf("unused %s: %d families, last", t.c_str(), x.first);
    for (auto& [l, k] : x.second) printf(" %s %d", l.c_str(), k);
    printf("\n");
  }
  for (auto& [k, v] : n) printf("%d squares, last %s, %s b1 or g8: %d\n", get<0>(k), get<1>(k).c_str(), get<2>(k) ? "with" : "without", v);
}
