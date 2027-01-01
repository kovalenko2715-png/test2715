#!/bin/sh
# A second pair of arms for a finished person, with something in all four hands. The last step: figure.sh calls it by itself when brief.json says "four_arms", so a body that is built again keeps them.
#   studio/bloodlathe/fourarms.sh NAME [on|none] [enamel=#rrggbb] [trim=#rrggbb]      with words: writes them into brief.json first
# The body with two arms stays beside it as NAME-twoarmed.glb. Ends with 2 if something it holds meets the body, the floor or another weapon.
set -eu; cd "$(dirname "$0")/../.."; export PATH="$HOME/.blood/bin:$PATH"
name=${1:?whose arms?}; shift; me=studio/creatures/$name; o=out/figure/$name
[ -f "$me/brief.json" ] && [ -f "$o/$name.glb" ] || { echo "there is no finished $name yet: build it first" >&2; exit 1; }
[ $# -eq 0 ] || node -e '
  const [f, ...words] = process.argv.slice(1), fs = require("fs"), b = JSON.parse(fs.readFileSync(f, "utf8")), stop = s => { console.error(s); process.exit(1) }
  const bad = words.find(w => !/^(on|none|(enamel|trim)=#[0-9a-f]{6})$/i.test(w)); if (bad) stop(`on, none, enamel=#rrggbb or trim=#rrggbb, not ${bad}`)
  if (words.includes("none")) delete b.four_arms; else { if (b.wings) stop("Wings and four arms on one body are not possible yet. Take the wings off first: ./bloodlathe wings NAME none"); b.four_arms = ["on", ...words.filter(w => w.includes("="))].join(" ") }
  fs.writeFileSync(f, JSON.stringify(b, null, 2) + "\n")' "$me/brief.json" "$@"
node studio/bloodlathe/skill/scripts/steps.mjs at "$name" fourarms || true
for n in "$name" "$name-full"; do [ ! -f "$o/$n-twoarmed.glb" ] || mv "$o/$n-twoarmed.glb" "$o/$n.glb"; done
rm -f "$o/fourarms.txt"
four=$(node -p 'JSON.parse(require("fs").readFileSync(process.argv[1], "utf8")).four_arms ?? ""' "$me/brief.json"); [ -n "$four" ] || exit 0
[ -x out/fourarms ] && [ -z "$(find studio/bloodlathe/fourarms engine/play/moves engine/model -name '*.blood' -newer out/fourarms | head -1)" ] || tools/turn blood build studio/bloodlathe/fourarms -o out/fourarms
good=0; from=$(date +%s)
for n in "$name-full" "$name"; do
  [ -f "$o/$n.glb" ] || continue
  cp -p "$o/$n.glb" "$o/$n-twoarmed.glb"
  # shellcheck disable=SC2086
  out/fourarms on "$o/$n-twoarmed.glb" "$o/$n.glb" ${four#on} > "$o/fourarms.txt" || { c=$?; [ $c -eq 2 ] || { cat "$o/fourarms.txt"; mv "$o/$n-twoarmed.glb" "$o/$n.glb"; exit 1; }; good=2; }
done
out/fourarms check "$o/$name.glb" >> "$o/fourarms.txt" || good=2
node studio/bloodlathe/skill/scripts/steps.mjs built "$name" fourarms "$from" "$o" || true
cat "$o/fourarms.txt"; exit "$good"
