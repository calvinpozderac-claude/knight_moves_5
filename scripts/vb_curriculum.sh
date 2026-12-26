#!/usr/bin/env bash
# Curriculum for a fresh vbeam run: start late in the tour, then extend back to the climbs by rewriting RUN/ctl.txt.
# Usage: bash scripts/vb_curriculum.sh RUN   (run it in the background; ends by itself or when RUN/STOP exists)
R=$1; B='pmv 5\npmg 1.5\npmk 0.3\npma 4\ncl0 22\ncl1 28\ncskew 1.3\nons 64\nW 200\nWtot 8000\n'
step() { printf "$1$B" > "$R/ctl.txt"; for _ in $(seq 1 "$2"); do [ -e "$R/STOP" ] && exit 0; sleep 10; done; }
step 'k0a 55\nk0b 95\np0 0\npo 0\npc 0\npm 0.3\nmulti 0.3\nhz 0\n' 48
step 'k0a 40\nk0b 90\np0 0\npo 0\npc 0\npm 0.4\nmulti 0.3\nhz 0\n' 48
step 'k0a 28\nk0b 85\np0 0\npo 0\npc 0.1\npm 0.4\nmulti 0.2\nhz 85\nhzp 0.3\n' 60
step 'k0a 18\nk0b 70\np0 0\npo 0\npc 0.35\npm 0.35\nmulti 0.2\nhz 85\nhzp 0.5\n' 90
step 'k0a 5\nk0b 60\np0 0.1\npo 0\npc 0.5\npm 0.3\nmulti 0.2\nhz 85\nhzp 0.5\n' 100000
