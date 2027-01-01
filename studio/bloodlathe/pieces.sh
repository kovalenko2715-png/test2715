#!/bin/sh
# From the drawings of a long body of hard pieces (a centipede, a worm of steel) or of one with legs all round (a spider, a crab) to the finished thing: every piece shaped and painted once, used as often as the body has it, each on a bone of its own. In the cloud or on the Mac.
#   ONLY="tail tank" ... spins just those
#   studio/bloodlathe/pieces.sh NAME [look] [spin] [light] [join] [check], or NAME quick, a first model shaped more coarsely      from anywhere; without steps, all from spin on; look only measures the drawings, in seconds
# Reads studio/creatures/NAME/: brief.json ("chain": sizes and counts, see kit/chain.blood) and source/ with segment, skull, leg and, where the beast has them, claw, tail, tank and pod, with or without their -normal twins, as skill/scripts/sheets.mjs orders them under "pieces".
# Writes into out/beast/NAME/: a folder for each piece with body.glb and body-beside.png, NAME.glb, times.txt. seen.txt with what the check of its moves (kit/crawl.blood) saw. Ends with 2 if something there isn't good.
set -eu; cd "$(dirname "$0")/../.."; export PATH="$HOME/.blood/bin:$PATH"
name=${1:?which beast?}; shift; quick=; [ "${1:-}" != quick ] || { quick=--quick; shift; }
me=studio/creatures/$name; o=out/beast/$name; mkdir -p "$o"
chain=$(sed -n 's/^ *"chain": *"\([^"]*\)".*/\1/p' "$me/brief.json" | head -1)
for t in spin light kit arms; do
  [ -x "out/$t" ] && [ -z "$(find "studio/bloodlathe/$t" studio/bloodlathe/spin studio/bloodlathe/shapes engine/play/moves engine/model -name '*.blood' -newer "out/$t" | head -1)" ] || tools/turn blood build "studio/bloodlathe/$t" -o "out/$t"
done
walks=testing/limbs/walker
[ -x out/walk ] && [ -z "$(find testing/limbs/*.blood $walks engine/model -name '*.blood' -newer out/walk | head -1)" ] || tools/turn blood build $walks/try -o out/walk
# triangles and dots of paint for one of each: a segment and a leg are paid for as often as the body has them
want() { case $1 in segment) case $chain in *round=*) echo 12000:2048 ;; *) echo 1500:2048 ;; esac ;; skull) echo 6000:1536 ;; claw) echo 1600:1024 ;; leg) case $chain in *round=*) echo 1200:1024 ;; *) echo 560:1024 ;; esac ;; tail) echo 2600:512 ;; *) echo 700:512 ;; esac; }
# the four straight sides shape a piece, for the slanted ones are never quite turned as one body would be; a tank without a twin takes all eight, and no form from its light and dark
ways() { case $1 in tank|pod) echo --unturned --plain ;; *) echo --straight --unturned --level ;; esac; }
all=; for n in segment skull claw leg tail tank pod; do [ ! -f "$me/source/$n.png" ] || all="$all $n"; done
good=0
for step in ${*:-spin light join check}; do from=$(date +%s); node studio/bloodlathe/skill/scripts/steps.mjs at "$name" "$step" || true; case $step in
look|spin)
  jobs=
  for n in ${ONLY:-$all}; do mkdir -p "$o/$n"; cp "$me/source/$n.png" "$o/$n/body.png"; cp "$me/source/$n.png" "$o/$n/body-paint.png"; rm -f "$o/$n/body-normal.png"; [ ! -f "$me/source/$n-normal.png" ] || cp "$me/source/$n-normal.png" "$o/$n/body-normal.png"
    # shellcheck disable=SC2046
    [ "$step" = spin ] || { echo "$n:"; out/spin "$o/$n" --look --no-eyes $(ways "$n") || good=2; continue; }
    # shellcheck disable=SC2046
    out/spin "$o/$n" --tall 1 $quick --no-eyes $(ways "$n") > "$o/$n/log" 2>&1 & jobs="$jobs $n:$!"
  done
  [ "$step" = spin ] || continue
  for j in $jobs; do wait "${j#*:}" || { echo "${j%:*}:"; tail -5 "$o/${j%:*}/log"; good=1; }; done; [ $good = 0 ] || exit 1 ;;
light)
  for n in $all; do out/light "$o/$n/body.glb" "$o/$n.glb" "$n:metal=body:$(want "$n")" > "$o/$n/light.log" 2>&1 || { echo "$n:"; tail -5 "$o/$n/light.log"; exit 1; }; done ;;
# shellcheck disable=SC2086
join) out/kit chain "$o" "$o/full.glb" $chain; out/arms lean "$o/full.glb" "$o/$name.glb"; out/arms weigh "$o/$name.glb" triangles=60000 kilobytes=12000 graphics=110 || good=2 ;;
check) out/kit check "$o/$name.glb" > "$o/seen.txt" || good=2
  # and whether it finds its own footing: half a minute over rubble, two legs taken off on the way
  out/walk "$o/$name.glb" >> "$o/seen.txt" || good=2; cat "$o/seen.txt" ;;
*) echo "there is no step $step" >&2; exit 1 ;;
esac; echo "$step $(($(date +%s) - from)) s" | tee -a "$o/times.txt"; node studio/bloodlathe/skill/scripts/steps.mjs built "$name" "$step" "$from" "$o" || true; done
exit "$good"
