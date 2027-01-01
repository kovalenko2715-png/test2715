#!/bin/sh
# Gives a finished creature its surface: metal, cloth, leather and skin each shine in their own way, light goes into the skin, and painted grain, seams and cracks stand out. Every build ends with this, before the pieces. No drawing and no graphics chip needed, a few seconds.
#   studio/bloodlathe/materials.sh NAME [off]      from anywhere
# Reads studio/creatures/NAME/materials.json, what it is made of (skill/scripts/materials.mjs). Without it only the relief is made, and ready-made bare hands and feet are skin.
# Works on NAME.glb and NAME-full.glb in out/figure/NAME or out/beast/NAME: see stuff/main.blood. The model as it was built stays beside it as NAME-plain.glb, and is what every next time begins with. off: puts it back, for the steps of a build that go on from it.
# Leaves materials.txt, how much of it is what, and materials-seen.png, from four sides as it is painted and with each material in a colour of its own.
# Ends with 2 if something that was told is found nowhere, 1 if it couldn't be done: then the model is there as it was built.
set -eu; cd "$(dirname "$0")/../.."; export PATH="$HOME/.blood/bin:$PATH"
name=${1:?which one?}; me=studio/creatures/$name
for d in figure beast; do [ ! -f "out/$d/$name/$name.glb" ] || o=out/$d/$name; done; [ -n "${o:-}" ] || { echo "There is no model of $name with bones yet" >&2; exit 1; }
# is this one still as it was left here? Then the one beside it is what it was made from. If not, it was built anew meanwhile
ours() { [ -f "$o/$1-plain.glb" ] && [ -f "$o/$1-plain.sum" ] && [ "$(cksum < "$o/$1.glb")" = "$(cat "$o/$1-plain.sum")" ]; }
for n in "$name" "$name-full"; do
  [ -f "$o/$n.glb" ] || { rm -f "$o/$n-plain.glb" "$o/$n-plain.sum"; continue; }
  ! ours "$n" || mv "$o/$n-plain.glb" "$o/$n.glb"; rm -f "$o/$n-plain.glb" "$o/$n-plain.sum"
done
[ "${2:-}" != off ] || exit 0
[ -x out/stuff ] && [ -z "$(find studio/bloodlathe/stuff studio/bloodlathe/light studio/bloodlathe/shapes engine/model -name '*.blood' -newer out/stuff | head -1)" ] || tools/turn blood build studio/bloodlathe/stuff -o out/stuff
told=-; [ ! -f "$me/materials.json" ] || told=$me/materials.json
# ready-made hands and feet are bare skin, unless the hide, the glove or the steel of a drawn hand lies over them
bare=$(node -e '
  let b = {}; try { b = JSON.parse(require("fs").readFileSync(process.argv[1], "utf8")) } catch {}
  const arms = typeof b.arms == "string" && !/^own|\bskin\b|metal=/.test(b.arms), feet = typeof b.feet == "string" ? b.feet != "own" : b.sheets?.feet == "bare" && !/^own/.test(b.arms ?? "own")
  console.log([arms && "arms", feet && "feet"].filter(Boolean).join())' "$me/brief.json")
good=0
for n in "$name" "$name-full"; do
  [ -f "$o/$n.glb" ] || continue
  see=; [ "$n" != "$name" ] || { rm -f "$o/materials-seen.png"; [ "$told" = - ] || see=$o/materials-seen.png; }
  cp -p "$o/$n.glb" "$o/$n-plain.glb"; c=0
  # shellcheck disable=SC2086
  out/stuff "$told" "$o/$n-plain.glb" "$o/$n-new.glb" $see ${bare:+bare=$bare} > "$o/$n.txt" || c=$?
  case $c in 0|2) ;; *) cat "$o/$n.txt"; rm -f "$o/$n-new.glb" "$o/$n-plain.glb" "$o/$n.txt"; exit 1 ;; esac
  mv "$o/$n-new.glb" "$o/$n.glb"; cksum < "$o/$n.glb" > "$o/$n-plain.sum"
  if [ "$n" = "$name" ]; then mv "$o/$n.txt" "$o/materials.txt"; good=$c; else rm -f "$o/$n.txt"; fi
done
cat "$o/materials.txt"; exit $good
