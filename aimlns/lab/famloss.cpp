// famloss: which families lose least in the dance on given boards, if only the visits already used count? For families whose unused pair is given.
//   ./build/famloss FILE.tsv BOARDS SQUARE [SHOW 20]     SQUARE like d5; the pair d5/e4 is then the unused one. "31" instead: families of 31 squares; "all": all
#include "../src/boardvalue2.h"
int main(int c, char** a) {
  initTables(), initDance(); Families F; F.build(); const int want = atoi(a[2]), show = c > 4 ? atoi(a[4]) : 20; const string p = a[3]; const int q = p.size() == 2 && isalpha(p[0]) ? (p[1] - '1') * 8 + p[0] - 'a' : -1;
  vector<int> list; for (int k = 0; k < (int)F.list.size(); k++) { const auto& f = F.list[k]; if (p == "all" || (p == "31" && f.m == 31) || (q >= 0 && !(f.squares >> q & 1) && !(f.squares >> (63 - q) & 1))) list.push_back(k); }
  vector<double> sum(list.size()), low(list.size(), 1e9); int n = 0; ifstream f(a[1]);
  for (string row; getline(f, row) && n < want;) { vector<string> x; stringstream ss(row); for (string y; getline(ss, y, '\t');) x.push_back(y); if (x.size() < 4 || row[0] == '#') continue; State s; Board b; if (!replay(parseMoves(x[3]), s) || !readBoard(s, b) || b.out) continue; n++;
    int8_t v[64]; for (int i = 0; i < 64; i++) v[i] = b.visits[i];
    for (size_t k = 0; k < list.size(); k++) { const auto& y = F.list[list[k]]; float best = 1e9; for (int i = y.from; i < y.from + y.few; i++) best = min(best, Families::pathLoss(F.paths[i], v, 0, y.end)); sum[k] += best, low[k] = min<double>(low[k], best); } }
  vector<int> o(list.size()); for (size_t i = 0; i < o.size(); i++) o[i] = i; sort(o.begin(), o.end(), [&](int x, int y) { return sum[x] < sum[y]; });
  printf("%d boards, %zu families; loss against 30 squares with all visits\n", n, list.size()); for (int i = 0; i < min<int>(show, o.size()); i++) { const auto& y = F.list[list[o[i]]]; printf("%s:%s average %.0f, least %.0f, %d paths\n", Families::name(y).c_str(), nm(y.last).c_str(), sum[o[i]] / n, low[o[i]], y.n); }
}
