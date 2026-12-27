// freshnets: random networks for the merge beam, for a lineage of `boards` that owes nothing to earlier runs. Only the scales of the inputs come from the
// given files. Without net.bin in the folder, boards starts its board network from random weights too.
//   ./build/freshnets DIR SEED        writes DIR/merge1.bin and DIR/merge2.bin
// then: boards --out DIR --steered 0.5 --learn 0.3 ...
#include "../src/mergetrain.h"
int main(int c, char** a) {
  if (c < 3) return printf("freshnets DIR SEED\n"), 1;
  const string d = a[1]; const int seed = atoi(a[2]);
  for (int k = 1; k <= 2; k++) {
    MergeNet n; const string f = "data/merge" + to_string(k) + ".bin"; if (!n.load(f)) return printf("cannot read %s\n", f.c_str()), 1;
    TrainNet t; mt19937 r(seed * 100 + k);
    auto fill = [&](TrainNet::Part& p, float spread) { normal_distribution<float> g(0, 1); for (auto& x : p.w) x = spread * g(r); };
    fill(t.rows, .01f), fill(t.b0, .02f), fill(t.wa, .1f), fill(t.wb, .15f), fill(t.b1, .05f), fill(t.w2, .2f), fill(t.b2, .05f), fill(t.w3, .3f);
    t.copyTo(n); if (!n.save(d + "/merge" + to_string(k) + ".bin")) return 1;
  }
  printf("random networks written to %s\n", d.c_str());
}
