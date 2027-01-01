#!/bin/sh
# From the drawings of an animal on four legs to the finished thing: painted, on the bones of the free animal nearest to it, with all of that one's moves. A wolf, a horse, a bull, a stag, a lion, a griffin, a dinosaur (that one also on two legs). In the cloud or on the Mac, about 3 minutes, nearly all of it `spin`.
#   studio/bloodlathe/animal.sh NAME [look] [spin] [close] [light] [stand], or NAME quick      from anywhere; without steps, all from spin on; look only measures the drawings, in seconds
# Reads studio/creatures/NAME/: brief.json ("animal": whose bones it gets, one of library/parts/animals or, for one that swims, library/parts/fish, and then "long" in metres in place of "tall"; "tall": how high its back stands, in metres, head and neck not counted; "kilos"; "jaws": true, if it bites: its head, or a fish's whole body, is then drawn with its mouth open, and kit/jaws.blood gives it a jaw and teeth; "wings", "bat" or "feathers", if it flies: wings.sh) and source/ with body, head and their -normal twins, as skill/scripts/sheets.mjs orders them; source/eyes.json; close/, the painted body drawn again in fine detail.
# quick in place of the steps: a first model in under two minutes, shaped more coarsely.
# Where its legs, back, neck, ears and tail are it reads from the shape (weight/four.blood), and every joint goes to the same relative spot as on the free animal (weight/stood_four.blood).
# Writes into out/beast/NAME/: NAME.glb, seen.txt with what the check of its moves saw, times.txt with how long each step took. Ends with 2 if something there isn't good. If the bones don't come, the painted animal is there all the same.
set -eu; cd "$(dirname "$0")/../.."; export PATH="$HOME/.blood/bin:$PATH"
name=${1:?which animal?}; shift; quick=; [ "${1:-}" != quick ] || { quick=--quick; shift; }
me=studio/creatures/$name; o=out/beast/$name; mkdir -p "$o/body"
of() { sed -n "s/^ *\"$1\": *\"*\([^\",]*\).*/\1/p" "$me/brief.json" | head -1; }
tall=$(of tall); like=$(of animal); kilos=$(of kilos); rig=library/parts/animals/$like/$like.glb; [ -f "$rig" ] || rig=library/parts/fish/$like/$like.glb
# one that swims is measured from snout to tail
[ -n "$tall" ] || tall=$(of long)
[ -n "$tall" ] && [ -f "$rig" ] || { echo "brief.json has to say \"tall\", or \"long\" for a fish, and \"animal\": one of $(ls library/parts/animals library/parts/fish | grep -v '\.' | tr '\n' ' ')" >&2; exit 1; }
jaws=; ! grep -q '^ *"jaws": *true' "$me/brief.json" || jaws=kit:kit
for t in spin:spin light:light arms:arms weigh:weight $jaws; do
  [ -x "out/${t%%:*}" ] && [ -z "$(find "studio/bloodlathe/${t#*:}" studio/bloodlathe/shapes engine/play/moves engine/model -name '*.blood' -newer "out/${t%%:*}" | head -1)" ] || tools/turn blood build "studio/bloodlathe/${t#*:}" -o "out/${t%%:*}"
done
options=$(of spin); options=${options:---straight --unturned --level --beast}
# on two legs with the tail held out: two small arms before the chest
! grep -q '^ *"on_two": *true' "$me/brief.json" || options="$options --arms"
# the picture it all began with shows its hide finer than the eight small sides do (spin/grow.blood)
[ ! -f "$me/source/master.png" ] || options="$options --like $me/source/master.png"
good=0
[ "${1:-}" = look ] || rm -f "$o/$name-wingless.glb" "$o/wings.txt"
side=2048 press= heavy='kilobytes=8000 graphics=75'; ! ls "$me"/close/*.png 2>/dev/null | grep -qv -e '-photo.png$' || { side=4096 press=tight heavy='kilobytes=14000 graphics=170'; }
for step in ${*:-spin close light stand}; do from=$(date +%s); node studio/bloodlathe/skill/scripts/steps.mjs at "$name" "$step" || true; case $step in
look|spin)
  for n in body head; do rm -f "$o/body/$n.png" "$o/body/$n-paint.png" "$o/body/$n-normal.png"; [ -f "$me/source/$n.png" ] || continue
    cp "$me/source/$n.png" "$o/body/$n.png"; cp "$me/source/$n.png" "$o/body/$n-paint.png"; [ ! -f "$me/source/$n-normal.png" ] || cp "$me/source/$n-normal.png" "$o/body/"; done
  [ ! -f "$me/source/eyes.json" ] || cp "$me/source/eyes.json" "$o/body/"
  # shellcheck disable=SC2086
  if [ "$step" = look ]; then out/spin "$o/body" --look $options || good=2; continue; fi
  # the size comes with the bones, which know where its back is
  rm -f "$o/body/body-drawn.glb"
  # shellcheck disable=SC2086
  out/spin "$o/body" --tall 2 $quick $options > "$o/body/log" 2>&1 || { tail -5 "$o/body/log" >&2; [ -n "$quick" ] && [ -f "$o/body/head.png" ] || exit 1
    echo "once more without the drawing of the head"; rm -f "$o"/body/head*.png; out/spin "$o/body" --tall 2 $quick $options > "$o/body/log" 2>&1 || { tail -5 "$o/body/log" >&2; exit 1; }; }
  tail -n 3 "$o/body/log" ;;
close)
  [ $side = 4096 ] || { echo "not drawn again in fine detail yet: studio/bloodlathe/sharp.sh $name"; continue; }
  studio/bloodlathe/sharp.sh "$name" lay || { c=$?; [ $c = 2 ] || exit 1; good=2; } ;;
light)
  eyes="eye-left:eye=eye-left:400:256 eye-right:eye=eye-right:400:256"; grep -q '^[1-9][0-9]* eyes; ' "$o/body/report.txt" || eyes=
  # half the care goes to the head: a ball round each eye as wide as the face
  care=$(grep ' eyes; ' "$o/body/report.txt" | tr ';' '\n' | awk '/ mm at /{printf "care=%.3f,%.3f,%.3f,%.4f,16 care=%.3f,%.3f,%.3f,0.22,3 ", $6,$7,$8,$3*0.0014,$6,$7,$8}')
  # the paint is finer than a sheet of 2048 can hold, and the thin one is made from the body as it was before it got finer
  [ ! -f "$o/body/body-shape.glb" ] || { care="$care shape=$o/body/body-shape.glb"; [ $side = 4096 ] || side=3072; }
  [ ! -f "$o/body/body-drawn.glb" ] || care="$care shape=$o/body/body-drawn.glb"
  # shellcheck disable=SC2086
  out/light "$o/body/body.glb" "$o/light.glb" $care body:skin=body:28000:$side $eyes > "$o/light.log" 2>&1 || { tail -5 "$o/light.log" >&2; exit 1; } ;;
stand)
  if out/weigh beast "$o/light.glb" "$rig" "$o/stood.glb" "$tall" ${kilos:+kilos=$kilos} > "$o/seen.txt" 2>&1; then
    # whoever is drawn with its mouth open gets a jaw and teeth, and shuts it again
    if [ -n "$jaws" ]; then if out/kit jaws "$o/stood.glb" "$o/jawed.glb" > "$o/jaws.txt" 2>&1; then mv "$o/jawed.glb" "$o/stood.glb"; else good=2; fi; cat "$o/jaws.txt"; fi
    # shellcheck disable=SC2086
    [ $side = 4096 ] || [ ! -f "$o/body/body-shape.glb" ] || heavy='kilobytes=10000 graphics=100'
    out/arms lean "$o/stood.glb" "$o/$name.glb" $press; out/arms weigh "$o/$name.glb" triangles=33000 $heavy || good=2
    grep -q 'NOT GOOD' "$o/seen.txt" && good=2; cat "$o/seen.txt"
  else cat "$o/seen.txt" >&2; cp "$o/light.glb" "$o/$name.glb"; echo "It stands there painted, but its bones did not come: the line above says why"; good=2; fi ;;
*) echo "there is no step $step" >&2; exit 1 ;;
esac; echo "$step $(($(date +%s) - from)) s" | tee -a "$o/times.txt"; node studio/bloodlathe/skill/scripts/steps.mjs built "$name" "$step" "$from" "$o" || true; done
if [ "${1:-}" != look ] && [ -f "$o/$name.glb" ] && grep -q '^ *"wings": *"' "$me/brief.json"; then studio/bloodlathe/wings.sh "$name" || { [ $? -eq 2 ] || exit 1; good=2; }; fi
exit "$good"
