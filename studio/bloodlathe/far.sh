#!/bin/sh
# Gets a finished figure ready for far away and for crowds: a light body, and snapshots of it from all sides. No graphics chip needed, some seconds each.
#   studio/bloodlathe/far.sh NAME [MOVE ...] [sides=16] [shots=16] [dots=96] [triangles=6000]      from anywhere; without a MOVE it takes the walk
# Reads out/figure/NAME/NAME.glb, or the one in out/beast or out/prop, and writes into far/ beside it: see far/main.blood.
set -eu; cd "$(dirname "$0")/../.."; export PATH="$HOME/.blood/bin:$PATH"
name=${1:?which figure?}; shift
for d in figure beast prop; do [ ! -f "out/$d/$name/$name.glb" ] || o=out/$d/$name; done; [ -n "${o:-}" ] || { echo "There is no model of $name yet" >&2; exit 1; }
[ -x out/far ] && [ -z "$(find studio/bloodlathe/far testing/sprites/thin engine/model -name '*.blood' -newer out/far | head -1)" ] || tools/turn blood build studio/bloodlathe/far -o out/far
rm -rf "$o/far"; mkdir -p "$o/far"; out/far "$o/$name.glb" "$o/far" "$@"; echo "Ready for far away: $o/far/"
