#!/bin/sh
# From measured pieces and two drawings to a finished thing without bones: a car, a ship, a gate, a chest. Seconds.
#   studio/bloodlathe/prop.sh NAME [look]      look: only whether the drawings can be used
# Reads studio/creatures/NAME/: prop.json (the pieces: spin/prop.blood), source/surface.png (four materials), source/prop.png (four views; without it nothing is measured or painted), views.json where prop.png isn't found by itself.
# Writes into out/prop/NAME/: NAME.glb for a game, prop-full.glb with twice the sides, fit.png (drawing, prop, where they differ), seen.txt. Ends with 2 if something isn't good.
set -eu; cd "$(dirname "$0")/../.."; export PATH="$HOME/.blood/bin:$PATH"
name=${1:?which prop?}; me=studio/creatures/$name; o=out/prop/$name; mkdir -p "$o"
for t in spin arms; do
  [ -x "out/$t" ] && [ -z "$(find "studio/bloodlathe/$t" studio/bloodlathe/shapes engine/model -name '*.blood' -newer "out/$t" | head -1)" ] || tools/turn blood build "studio/bloodlathe/$t" -o "out/$t"
done
[ "${2:-}" != look ] || exec out/spin "$me/source/prop.png" --views
rm -f "$o/prop.png" "$o/views.json" "$o/prop.glb"
for f in prop.json views.json source/surface.png source/prop.png; do [ ! -f "$me/$f" ] || cp "$me/$f" "$o/"; done
node studio/bloodlathe/skill/scripts/steps.mjs at "$name" prop || true; from=$(date +%s); code=0; out/spin "$o" --prop > "$o/seen.txt" || code=$?; cat "$o/seen.txt"; [ $code = 0 ] || exit 1
out/arms lean "$o/prop.glb" "$o/$name.glb"; out/arms weigh "$o/$name.glb" | tee -a "$o/seen.txt"
node studio/bloodlathe/skill/scripts/steps.mjs built "$name" prop "$from" "$o" || true
echo "$o/$name.glb"; ! grep -q "NOT GOOD" "$o/seen.txt" || exit 2
