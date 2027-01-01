#!/bin/sh
# From the drawings of a snake to the finished thing: painted, on a spine, slithering by the grip of its own belly, lying in a coil, striking. In the cloud or on the Mac, about a minute, nearly all of it `spin`.
#   studio/bloodlathe/snake.sh NAME [look] [spin] [dress] [light] [join] [check], or NAME quick      from anywhere; without steps, all from spin on; look only measures the drawings, in seconds
# Reads studio/creatures/NAME/: brief.json ("snake": "long=4 slim=26", metres from snout to tail and how many times as long as thick; "kilos"; "attack", if it does more than bite: kit/strikes.blood) and source/ with head, middle, tail and their -normal twins, as skill/scripts/sheets.mjs orders them; source/eyes.json.
# quick in place of the steps: a first model, its head shaped more coarsely.
# The body is one skin: the drawn length of its middle again and again, each running over into the next, then the tail (kit/snake.blood).
# Writes into out/beast/NAME/: NAME.glb, seen.txt with what the check of its moves saw, times.txt with how long each step took. Ends with 2 if something there isn't good.
set -eu; cd "$(dirname "$0")/../.."; export PATH="$HOME/.blood/bin:$PATH"
name=${1:?which snake?}; shift; quick=; [ "${1:-}" != quick ] || { quick=--quick; shift; }
me=studio/creatures/$name; o=out/beast/$name; mkdir -p "$o/head"
snake=$(sed -n 's/^ *"snake": *"\([^"]*\)".*/\1/p' "$me/brief.json" | head -1); [ -n "$snake" ] || { echo 'brief.json has to say "snake": "long=4 slim=26"' >&2; exit 1; }
for t in spin light kit arms; do
  [ -x "out/$t" ] && [ -z "$(find "studio/bloodlathe/$t" studio/bloodlathe/spin studio/bloodlathe/shapes engine/play/moves engine/model testing/limbs/slither testing/limbs/snake.blood -name '*.blood' -newer "out/$t" | head -1)" ] || tools/turn blood build "studio/bloodlathe/$t" -o "out/$t"
done
good=0
for step in ${*:-spin dress light join check}; do from=$(date +%s); node studio/bloodlathe/skill/scripts/steps.mjs at "$name" "$step" || true; case $step in
look|spin)
  for f in body body-paint; do cp "$me/source/head.png" "$o/head/$f.png"; done; rm -f "$o/head/body-normal.png"; [ ! -f "$me/source/head-normal.png" ] || cp "$me/source/head-normal.png" "$o/head/body-normal.png"
  [ ! -f "$me/source/eyes.json" ] || cp "$me/source/eyes.json" "$o/head/"
  if [ "$step" = look ]; then out/spin "$o/head" --look --straight --unturned --level || good=2; continue; fi
  out/spin "$o/head" --tall 1 $quick --straight --unturned --level > "$o/head/log" 2>&1 || { tail -5 "$o/head/log" >&2; exit 1; }
  tail -n 3 "$o/head/log" ;;
dress)
  for n in middle middle-normal tail tail-normal head; do rm -f "$o/$n.png"; [ ! -f "$me/source/$n.png" ] || cp "$me/source/$n.png" "$o/"; done
  out/kit coil-dress "$o" > "$o/care.txt" ;;
light)
  eyes=; for e in eye-left eye-right; do ! grep -aq "\"$e\"" "$o/head-heavy.glb" || eyes="$eyes $e:eye=$e:300:256"; done
  # shellcheck disable=SC2046,SC2086
  out/light "$o/head-heavy.glb" "$o/head.glb" $(cat "$o/care.txt") body:skin=body:9000:2048 $eyes > "$o/light-head.log" 2>&1 || { tail -5 "$o/light-head.log" >&2; exit 1; } ;;
# shellcheck disable=SC2086
join) out/kit coil "$o" "$o/full.glb" $snake "brief=$me/brief.json"; out/arms lean "$o/full.glb" "$o/$name.glb"; out/arms weigh "$o/$name.glb" triangles=20000 kilobytes=8000 graphics=75 || good=2 ;;
check) out/kit check "$o/$name.glb" > "$o/seen.txt" || good=2; cat "$o/seen.txt" ;;
*) echo "there is no step $step" >&2; exit 1 ;;
esac; echo "$step $(($(date +%s) - from)) s" | tee -a "$o/times.txt"; node studio/bloodlathe/skill/scripts/steps.mjs built "$name" "$step" "$from" "$o" || true; done
exit "$good"
