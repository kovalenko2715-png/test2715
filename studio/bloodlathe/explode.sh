#!/bin/sh
# Cuts a finished creature into the pieces it comes apart into when something blows it up. Every build ends with this. No drawing and no graphics chip needed, one or two seconds.
#   studio/bloodlathe/explode.sh NAME [inside=flesh|steel] [triangles=60000] [picture=1024]      from anywhere
# Reads out/figure/NAME/NAME.glb, or the one in out/beast, and writes NAME-pieces.glb beside it: see explode/main.blood.
# brief.json: "inside", "flesh" or "steel": what one sees where it is cut. Left out, a robot or a machine is steel. character.json or brief.json: "kilos".
# Ends with 0 if the pieces passed their check, 2 if something about them isn't right, 1 if there are none.
set -eu; cd "$(dirname "$0")/../.."; export PATH="$HOME/.blood/bin:$PATH"
name=${1:?which one?}; shift
for d in figure beast; do [ ! -f "out/$d/$name/$name.glb" ] || o=out/$d/$name; done; [ -n "${o:-}" ] || { echo "There is no model of $name with bones yet" >&2; exit 1; }
node studio/bloodlathe/skill/scripts/steps.mjs at "$name" explode || true
rm -f "$o/$name-pieces.glb"
grep -aq '"skins"' "$o/$name.glb" || { echo "It has no bones, so it can't be cut into pieces" >&2; exit 1; }
[ -x out/explode ] && [ -z "$(find studio/bloodlathe/explode testing/sprites/thin engine/model -name '*.blood' -newer out/explode | head -1)" ] || tools/turn blood build studio/bloodlathe/explode -o out/explode
set -- $(node -e '
  const read = f => { try { return JSON.parse(require("fs").readFileSync(f, "utf8")) } catch { return {} } }
  const me = "studio/creatures/" + process.argv[1], b = read(me + "/brief.json"), kilos = +(read(me + "/character.json").kilos ?? b.kilos) || 0
  const machine = b.machine || /\b(robots?|robotic|mechs?|mechanical|machines?|androids?|automatons?|drones?)\b/i.test([b.identity, b.line, b.sheets?.who].filter(x => typeof x == "string").join(" "))
  if (kilos) console.log("kilos=" + kilos); console.log("inside=" + (b.inside ?? (machine ? "steel" : "flesh")))' "$name") "$@"
code=0; out/explode "$o/$name.glb" "$o/$name-pieces.glb" "$@" || code=$?
[ -f "$o/$name-pieces.glb" ] || exit 1
echo "Its pieces: $o/$name-pieces.glb"; exit $code
