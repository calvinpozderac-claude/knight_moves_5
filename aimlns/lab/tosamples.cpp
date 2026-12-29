// tosamples: boards of tsv lines as samples for src/walklab2.cpp, balanced over the dances. Build with -DGENERAL.
//   ./build/tosamples OUT.bin LEAST MOST_PER_DANCE FILES..     lines: value, dance squares (with breaks), last square, moves up to the board
// For every dance the best lines and as many others at random. The same board with the same dance counts once.
#include "../src/boardvalue.h"
#include "../src/valuenet.h"
int main(int argc, char** argv) {
  initTables(), initDance();
  const double least = atof(argv[2]);
  const size_t most = atol(argv[3]);
  map<pair<string, string>, vector<pair<float, string>>> of;
  for (int i = 4; i < argc; i++) {
    ifstream f(argv[i]);
    for (string row; getline(f, row);) {
      if (row.empty() || row[0] == '#') continue;
      stringstream ss(row);
      string v, a, b, m;
      if (!getline(ss, v, '\t') || !getline(ss, a, '\t') || !getline(ss, b, '\t') || !getline(ss, m, '\t') || b.size() != 2 || m[0] != '(') continue;
      if (atof(v.c_str()) >= least) of[{a, b}].push_back({(float)atof(v.c_str()), m});
    }
  }
  mt19937_64 r(7);
  ofstream out(argv[1], ios::binary);
  size_t written = 0, dances = 0;
  for (auto& [k, x] : of) {
    sort(x.begin(), x.end(), [](auto& p, auto& q) { return p.first > q.first; });
    if (x.size() > most) shuffle(x.begin() + most / 2, x.end(), r), x.resize(most * 3 / 2);
    unordered_set<u64> seen;
    size_t n = 0;
    const size_t at = k.first.find_first_of(Families::SIGNS);
    for (auto& [v, moves] : x) {
      State s;
      Board b;
      if (n >= most) break;
      if (!replay(parseMoves(moves), s) || !readBoard(s, b) || !seen.insert(b.hash).second) continue;
      Sample y;
      memset(&y, 0, sizeof y);
      memcpy(y.code, b.code, 64);
      y.squares = strtoull(k.first.c_str(), nullptr, 16);
      y.flip = at == string::npos ? 0 : strtoull(k.first.c_str() + at + 1, nullptr, 16);
      y.breaks = at == string::npos ? 0 : (int)(strchr(Families::SIGNS, k.first[at]) - Families::SIGNS) + 1;
      y.last = (k.second[1] - '1') * 8 + k.second[0] - 'a', y.pos = b.pos, y.offset = b.up - b.low;
      if (const size_t p = k.first.find('~'); p != string::npos && k.first.size() >= p + 5) {   // a pair that is played early, the square that waits first in front
        const int A = (k.first[p + 2] - '1') * 8 + k.first[p + 1] - 'a', B = (k.first[p + 4] - '1') * 8 + k.first[p + 3] - 'a';
        const bool turned = ((A % 8 + A / 8) & 1) == ((y.last % 8 + y.last / 8) & 1);
        y.flip = 1ULL << A | 1ULL << B, y.breaks = Sample::PAIRS + 1 + turned;
      }
      y.y = (v - b.minute - DANCE) / 300;
      out.write((const char*)&y, sizeof y), n++;
    }
    written += n, dances += n > 0;
  }
  printf("%zu boards of %zu dances\n", written, dances);
}
