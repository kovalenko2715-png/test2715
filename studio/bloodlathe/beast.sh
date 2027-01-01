#!/bin/sh
# From the drawings of a beast on four legs with one or many long necks to the finished thing: painted, on its own bones, its necks and tail moved by the physics of the white serpent. In the cloud or on the Mac, under 3 minutes, nearly all of it `spin`.
#   studio/bloodlathe/beast.sh NAME [look] [spin] [close] [dress] [light] [join] [check], or NAME quick      from anywhere; without steps, all from spin on; look only measures the drawings, in seconds
# Reads studio/creatures/NAME/: brief.json ("tall": how high the back stands, in metres, necks not counted; "necks": how many; "attack", if its heads do more than bite: kit/strikes.blood; "wings", "bat" or "feathers", if it flies: wings.sh) and source/ with trunk, head, neck, tail, their -normal twins and fin (which may be missing), as skill/scripts/sheets.mjs orders them; source/eyes.json; close/, the trunk drawn again in fine detail (sharp.sh), if it is there.
# quick in place of the steps: a first model in about a minute, shaped more coarsely, and neck and tail need no twin.
# Every part is drawn and shaped once and used as often as the beast has it: five heads cost their triangles, not five pictures. Where the necks grow, where the knees and the hinge of the jaw are, it reads from the shapes (kit/plan.blood, kit/head.blood).
# Writes into out/beast/NAME/: NAME.glb, seen.txt with what the check of its moves saw, times.txt with how long each step took. Ends with 2 if something there isn't good.
set -eu; cd "$(dirname "$0")/../.."; export PATH="$HOME/.blood/bin:$PATH"
name=${1:?which beast?}; shift; quick=; [ "${1:-}" != quick ] || { quick=--quick; shift; }
me=studio/creatures/$name; o=out/beast/$name; mkdir -p "$o/trunk" "$o/head"
of() { sed -n "s/^ *\"$1\": *\([0-9.]*\).*/\1/p" "$me/brief.json" | head -1; }
tall=$(of tall); necks=$(of necks); [ -n "$tall" ] && [ -n "$necks" ] || { echo "brief.json has to say \"tall\" and \"necks\"" >&2; exit 1; }
for t in spin light kit arms; do
  [ -x "out/$t" ] && [ -z "$(find "studio/bloodlathe/$t" studio/bloodlathe/spin studio/bloodlathe/shapes engine/play/moves engine/model -name '*.blood' -newer "out/$t" | head -1)" ] || tools/turn blood build "studio/bloodlathe/$t" -o "out/$t"
done
fight=testing/limbs/heads
[ -x out/fight ] && [ -z "$(find testing/limbs/*.blood $fight engine/play/moves engine/model -name '*.blood' -newer out/fight | head -1)" ] || tools/turn blood build $fight/try -o out/fight
good=0
# wings come last: every step before them works on the body without
[ "${1:-}" = look ] || [ ! -f "$o/$name-wingless.glb" ] || mv "$o/$name-wingless.glb" "$o/$name.glb"
side=2048 press= heavy='kilobytes=8000 graphics=75'; ! ls "$me"/close/*.png 2>/dev/null | grep -qv -e '-photo.png$' || { side=4096 press=tight heavy='kilobytes=14000 graphics=170'; }
for step in ${*:-spin close dress light join check}; do from=$(date +%s); node studio/bloodlathe/skill/scripts/steps.mjs at "$name" "$step" || true; case $step in
look|spin)
  for n in trunk head; do for f in body body-paint; do cp "$me/source/$n.png" "$o/$n/$f.png"; done; rm -f "$o/$n/body-normal.png"; [ ! -f "$me/source/$n-normal.png" ] || cp "$me/source/$n-normal.png" "$o/$n/body-normal.png"; done
  [ ! -f "$me/source/eyes.json" ] || cp "$me/source/eyes.json" "$o/head/"
  if [ "$step" = look ]; then for n in trunk head; do e=--no-eyes; [ $n = trunk ] || e=; echo "$n:"; out/spin "$o/$n" --look $e --straight --unturned --level || good=2; done; continue; fi
  # painters draw the front of anything long too large beside its side: --level
  rm -f "$o/trunk/body-drawn.glb"; out/spin "$o/trunk" --tall "$tall" $quick --no-eyes --straight --unturned --level > "$o/trunk/log" 2>&1 & a=$!
  out/spin "$o/head" --tall 1 $quick --straight --unturned --level > "$o/head/log" 2>&1 & b=$!
  wait $a || { tail -5 "$o/trunk/log" >&2; exit 1; }; wait $b || { tail -5 "$o/head/log" >&2; exit 1; }
  tail -n 2 "$o/trunk/log"; tail -n 3 "$o/head/log" ;;
close)
  [ $side = 4096 ] || { echo "not drawn again in fine detail yet: studio/bloodlathe/sharp.sh $name"; continue; }
  studio/bloodlathe/sharp.sh "$name" lay || { c=$?; [ $c = 2 ] || exit 1; good=2; } ;;
dress)
  for n in neck neck-normal tail tail-normal fin head; do rm -f "$o/$n.png"; [ ! -f "$me/source/$n.png" ] || cp "$me/source/$n.png" "$o/"; done
  out/kit dress "$o" "$necks" > "$o/care.txt" ;;
light)
  eyes=; for e in eye-left eye-right; do ! grep -aq "\"$e\"" "$o/head-heavy.glb" || eyes="$eyes $e:eye=$e:60:128"; done
  out/light "$o/trunk-heavy.glb" "$o/trunk.glb" body:skin=body:8000:$side > "$o/light-trunk.log" 2>&1 & a=$!
  # one head's triangles are paid for once a neck
  # shellcheck disable=SC2046,SC2086
  out/light "$o/head-heavy.glb" "$o/head.glb" $(cat "$o/care.txt") body:skin=body:2200:2048 $eyes > "$o/light-head.log" 2>&1 & b=$!
  wait $a || { tail -5 "$o/light-trunk.log" >&2; exit 1; }; wait $b || { tail -5 "$o/light-head.log" >&2; exit 1; } ;;
# skin for a body, a neck, a tail and a head: half as much again in pictures as a man may have
# shellcheck disable=SC2086
join) out/kit join "$o" "$necks" "$o/full.glb" "$me/brief.json"; out/arms lean "$o/full.glb" "$o/$name.glb" $press; out/arms weigh "$o/$name.glb" triangles=33000 $heavy || good=2 ;;
check) out/kit check "$o/$name.glb" > "$o/seen.txt" || good=2
  # and what it says about its attacks is tried: half a minute with the brain that every such beast fights by
  out/fight "$o/$name.glb" >> "$o/seen.txt" || good=2; cat "$o/seen.txt" ;;
*) echo "there is no step $step" >&2; exit 1 ;;
esac; echo "$step $(($(date +%s) - from)) s" | tee -a "$o/times.txt"; node studio/bloodlathe/skill/scripts/steps.mjs built "$name" "$step" "$from" "$o" || true; done
if [ "${1:-}" != look ] && [ -f "$o/$name.glb" ] && grep -q '^ *"wings": *"' "$me/brief.json"; then studio/bloodlathe/wings.sh "$name" || { [ $? -eq 2 ] || exit 1; good=2; }; fi
exit "$good"
