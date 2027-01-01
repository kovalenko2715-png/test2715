#!/bin/sh
# The one way from a two-legged figure's drawings to a finished one: painted, on the human skeleton, walking by its own weight, and tried at falling. People and monsters alike. Runs on the Mac and in the cloud, about 6 minutes, 4 of them `spin`.
#   studio/bloodlathe/figure.sh NAME [look] [spin] [close] [light] [stand] [arms] [move] [wear] [fit], or NAME quick      from anywhere; without steps, all of them. look: only measures the drawings, in seconds
# Reads studio/creatures/NAME/: brief.json ("tall" in metres; "kilos", else guessed from the height; "spin" if the body wants other words than --straight --unturned; "hand_percent": 11 for every human, the length of a hand in hundredths of the height; "feet": the same for bare feet, see arms/main.blood; "arms": "man", "woman" or "man broad=1.3", which ready-made forearm and hand it gets, see arms/main.blood, for a creature with hands "man broad=1.2 skin claws=3.5", then the hide of its drawn hand lies over the ready-made one and every finger gets a claw of so many centimetres; "own" only where a hand is nothing like a person's; "kind": "human" or another of studio/bloodlathe/parts/shares.json, to be told which proportions are off), source/ with body, head, hand, foot (and hand-right, foot-right) and their -normal twins, as scripts/sheets.mjs
#   orders them; source/eyes.json and gear.json if they are there; moves.txt, the names of moves from library/parts/humanoid/moves.json, one a line, else a few everyday ones; joints.json, only those joints that `stand` can't find by itself.
#   source/wear.json: a robe of real cloth and long hair, both live in the game (wear/main.blood says what stands in it). `wear` sews them on, tries them in every move (worn.txt) and keeps the figure without them as NAME-bare.glb.
#   source/fit.json: what goes on last, hard and heavy: a glass globe with water in it round the head, things drawn by themselves on the back or in the hand (loose/fit.blood). `fit` shapes each from source/THING.png and its twin and keeps the figure without them as NAME-unfit.glb.
#   "wings" in brief.json, "bat" or "feathers": it gets a pair of wings of its own size and the moves to fly with, after everything else (wings.sh).
#   "four_arms" in brief.json, "on": a second pair of arms, two swords, a shield and a mace, in every move it has (fourarms.sh).
#   character.json: who it is and how it moves (docs/movement.md). `move` writes a plain one if there is none, somebody at ease who stands and walks; make it his own from there.
#   close/: the painted body drawn again in fine detail, from the photographs `sharp.sh NAME photo` takes. `close` lays it on, and the finished model gets a sheet of 4096 for it. Without them it is skipped, and cloth and metal stay blurred.
# Writes into out/figure/NAME/: body.glb and report.txt, heavy.glb with the gear on, NAME.glb and NAME-full.glb, and seen.txt with what the check of its moves and falls saw. It ends with 2 if something there isn't good. Each step says how long it took: times.txt.
# quick in place of the steps: a first model in about a minute, from body.png, head.png and their twins alone, with only the slim model and no long checks. It always leaves one, without bones if need be.
# Nothing the checks say stops a build: a sheet that doesn't fit is said in a line and shaped all the same.
# Where the face and the hands lie, and so where the triangles go, it reads from the model itself.
set -eu; cd "$(dirname "$0")/../.."; export PATH="$HOME/.blood/bin:$PATH"
name=${1:?which figure?}; shift; quick=; both="full game"; [ "${1:-}" != quick ] || { quick=1; both=game; shift; }
me=studio/creatures/$name; o=out/figure/$name; rig=library/parts/humanoid; mkdir -p "$o"
tall=$(sed -n 's/.*"tall": *\([0-9.]*\).*/\1/p' "$me/brief.json" | head -1); [ -n "$tall" ] || { echo "brief.json doesn't say how tall" >&2; exit 1; }
for t in spin:spin weigh:weight perform-tool:perform light:light loose:loose arms:arms wear:wear; do
  [ -x "out/${t%%:*}" ] && [ -z "$(find "studio/bloodlathe/${t#*:}" studio/bloodlathe/shapes engine/play engine/model engine/physics/cloth -name '*.blood' -newer "out/${t%%:*}" | head -1)" ] || tools/turn blood build "studio/bloodlathe/${t#*:}" -o "out/${t%%:*}"
done
options=$(sed -n 's/.*"spin": *"\([^"]*\)".*/\1/p' "$me/brief.json" | head -1); options=${options:---straight --unturned}
# a head drawn bald, because its hair is made of locks: what was healed round an eye then comes last at the temples
[ ! -f "$me/source/wear.json" ] || ! grep -q '"hair"' "$me/source/wear.json" || case $options in *--temples*) ;; *) options="$options --temples" ;; esac
hand=$(sed -n 's/.*"hand_percent": *\([0-9.]*\).*/\1/p' "$me/brief.json" | head -1); [ -z "$hand" ] || options="$options --hand $hand"
# Nobody shapes a hand here: they never came out well, and the wrist always showed. So the brief has to say whose arms it gets.
arms=$(sed -n 's/.*"arms": *"\([^"]*\)".*/\1/p' "$me/brief.json" | head -1); [ -n "$arms" ] || { echo "brief.json doesn't say \"arms\": man or woman, or own if its hands are nothing like a person's" >&2; exit 1; }
# Bare feet come ready-made as well. "feet": man or woman, else those of the arms if the brief says its feet are bare; own for boots and for feet that are nothing like a person's.
feet=$(sed -n 's/^  "feet": *"\([^"]*\)".*/\1/p' "$me/brief.json" | head -1); [ -n "$feet" ] || { feet=own; ! grep -q '"feet": *"bare"' "$me/brief.json" || [ "$arms" = own ] || feet=${arms%% *}; }
# where the sleeves come later, as real cloth, the body may have none to look for, unless he wears a shirt under it: then the ready-made skin begins below the elbow
case $arms in *" skin"*) by=" skin=$me/source/hand.png"; [ -z "$quick" ] || [ -f "$me/source/hand.png" ] || by=; arms="${arms%% skin*}$by${arms#* skin}" ;; esac
case $arms in own|*cut=*) ;; *) [ ! -f "$me/source/wear.json" ] || ! grep -q '"robe"' "$me/source/wear.json" || arms="$arms bare=0.2" ;; esac
# a closed helm or a mask: no eyes to slim or to hang on the head
eyes_full="eye-left:eye=eye-left:3000:512 eye-right:eye=eye-right:3000:512" eyes_game="eye-left:eye=eye-left:400:256 eye-right:eye=eye-right:400:256" eyes_on="eye-left=Head eye-right=Head"
case $options in *--no-eyes*) eyes_full= eyes_game= eyes_on= ;; esac
plates=; gear=; [ ! -f "$me/gear.json" ] || gear=$me/gear.json
# the moves in which somebody strikes, throws or blocks
strikes=$(node -p 'JSON.parse(require("fs").readFileSync(process.argv[1])).filter(m => !m.loops && m.beats.some(b => /^(hits|blocks|lets go)$/.test(b.word))).map(m => m.name).join(" ")' $rig/moves.json)
# how heavily it swings what it holds: "swings" in brief.json, 0 to 1, else by the size and the reach of the thing (loose/heavy.blood)
fights=$strikes; swings=$(sed -n 's/^ *"swings": *\([0-9.]*\).*/\1/p' "$me/brief.json" | head -1); swings=${swings:-own}
# "fights": "recorded" in brief.json leaves them as they were recorded, for a game that was made for that
! grep -q '^ *"fights": *"recorded"' "$me/brief.json" || { fights=; swings=0; }
good=0
# the picture it all began with shows its cloth, hide and metal finer than the eight small sides do (spin/grow.blood)
[ ! -f "$me/source/master.png" ] || options="$options --like $me/source/master.png"
[ -z "$quick" ] || { options="$options --quick"; for n in "$name" "$name-full"; do rm -f "$o/$n.glb" "$o/$n-bare.glb" "$o/$n-unfit.glb" "$o/$n-wingless.glb"; done; rm -f "$o/game.glb"
  # whatever goes wrong with the bones, the painted body is there to be seen
  trap 'c=$?; [ $c != 1 ] || [ -f "$o/$name.glb" ] || [ ! -f "$o/game.glb" ] || { cp "$o/game.glb" "$o/$name.glb"; echo "It stands there painted, but its bones did not come: the lines above say why"; exit 2; }' EXIT; }
# wings and a second pair of arms come last: every step before them works on the body without
unwing() { for n in "$name" "$name-full"; do for w in wingless twoarmed; do [ ! -f "$o/$n-$w.glb" ] || mv "$o/$n-$w.glb" "$o/$n.glb"; done; done; }
[ "${1:-}" = look ] || unwing
# drawn again in fine detail? Then the sheet has to be large enough to hold it
side=2048 press= heavy=; ! ls "$me"/close/*.png 2>/dev/null | grep -qv -e '-photo.png$' || { side=4096 press=tight heavy='kilobytes=10000 graphics=130'; }
# and from nearer still? Then the trunk and the knees need more of it
near=; for n in chest upper-back belt seat knees shoulders; do [ ! -f "$me/close/$n.png" ] || near=yes; done; [ -z "$near" ] || heavy='kilobytes=12000 graphics=130'
# who is seen from close by the whole game may weigh more: "triangles" in brief.json
more=$(sed -n 's/^ *"triangles": *\([0-9]*\).*/\1/p' "$me/brief.json" | head -1); [ -z "$more" ] || heavy="$heavy triangles=$more kilobytes=$([ -n "$near" ] && echo 13000 || echo 11000)"
for step in ${*:-spin close light stand arms move wear fit}; do from=$(date +%s); node studio/bloodlathe/skill/scripts/steps.mjs at "$name" "$step" || true; case $step in
look|spin)
  for f in "$me"/source/body.png "$me"/source/head.png "$me"/source/hand.png "$me"/source/foot.png "$me"/source/hand-right.png "$me"/source/foot-right.png; do
    n=$(basename "$f" .png); rm -f "$o/$n.png" "$o/$n-paint.png" "$o/$n-normal.png"; [ -f "$f" ] || continue
    # the quick one is shaped from the body and the head alone
    [ -z "$quick" ] || case $n in body|head) ;; *) continue ;; esac
    # a foot that is taken off again needn't be shaped
    case $n in foot*) [ "$feet" = own ] || continue ;; hand*) case $arms in *skin=*) continue ;; esac ;; esac
    cp "$f" "$o/$n.png"; cp "$f" "$o/$n-paint.png"; [ ! -f "$me/source/$n-normal.png" ] || cp "$me/source/$n-normal.png" "$o/"
  done
  [ ! -f "$me/source/eyes.json" ] || cp "$me/source/eyes.json" "$o/"
  # shellcheck disable=SC2086
  if [ "$step" = look ]; then out/spin "$o" --look $options || good=2; exit $good; fi
  # shellcheck disable=SC2086
  tools/turn out/spin "$o" --tall "$tall" $options > "$o/spin.log" 2>&1 || { tail -5 "$o/spin.log" >&2; [ -n "$quick" ] && [ -f "$o/head.png" ] || exit 1
    echo "once more without the drawing of the head"; rm -f "$o"/head*.png; tools/turn out/spin "$o" --tall "$tall" $options > "$o/spin.log" 2>&1 || { tail -5 "$o/spin.log" >&2; exit 1; }; }
  rm -f "$o/body-drawn.glb"
  # a machine whose sheet leaves its arms flat and one foot without toes: "even" in brief.json says where its arms and legs are (close/even.blood)
  even=$(sed -n 's/^ *"even": *"\([^"]*\)".*/\1/p' "$me/brief.json" | head -1)
  if [ -n "$even" ]; then
    [ -x out/close ] && [ -z "$(find studio/bloodlathe/close studio/bloodlathe/spin studio/bloodlathe/shapes engine/model -name '*.blood' -newer out/close | head -1)" ] || tools/turn blood build studio/bloodlathe/close -o out/close
    # shellcheck disable=SC2086
    out/close even "$o/body.glb" "$o/body-even.glb" $even; mv "$o/body-even.glb" "$o/body.glb"
  fi
  # eight sides that fit no common shape give toes like spikes: said here, at the first step
  awk '/^(head|hand|foot)(-right)?: drawn/{split($1,a,":");n=a[1]} /^The drawings leave/{sub(/.*angles, /,"");if(n!=""&&$1+0>7){print n": its sides don\047t fit one shape, "$1" % left over, at most 7   NOT GOOD: drawn again it would come out better";b=1}} END{exit b}' "$o/report.txt" || good=2
  grep "a hand is" "$o/report.txt" || true; tail -3 "$o/report.txt" ;;
close)
  [ $side = 4096 ] || { echo "not drawn again in fine detail yet: studio/bloodlathe/sharp.sh $name"; continue; }
  studio/bloodlathe/sharp.sh "$name" lay || { c=$?; [ $c = 2 ] || exit 1; good=2; } ;;
light)
  # drawn without sockets, so no eyes of its own
  [ -z "$quick" ] || grep -q '^[1-9][0-9]* eyes; ' "$o/report.txt" || { eyes_full=; eyes_game=; eyes_on=; }
  if [ -n "$gear" ]; then out/loose on "$gear" "$o/body.glb" "$o/heavy.glb"; else
    # half a gigabyte once it is drawn from nearer: on a Mac a clone takes no room
    rm -f "$o/heavy.glb"; cp -c "$o/body.glb" "$o/heavy.glb" 2>/dev/null || cp "$o/body.glb" "$o/heavy.glb"; fi
  # the joints and the proportions are read from the body as it was before it got finer: the same shape, and minutes faster
  shape=$o/body.glb; [ ! -f "$o/body-drawn.glb" ] || shape=$o/body-drawn.glb
  [ ! -f "$o/body-shape.glb" ] || shape=$o/body-shape.glb
  # a first model is slimmed all the same: `stand` says again what it couldn't find, and the painted figure is left
  found=1; out/weigh find "$shape" > "$o/joints.txt" || { [ -n "$quick" ] || exit 1; found=; }
  kind=$(sed -n 's/.*"kind": *"\([^"]*\)".*/\1/p' "$me/brief.json" | head -1); [ -z "$kind" ] || [ -z "$found" ] || out/weigh shares "$shape" "$kind" studio/bloodlathe/parts/shares.json
  # a ball round the head, one round each hand as big as it is tall, and a small one on each eye, a little wider than the eye
  care=$(awk -v hand="$(awk -v t="$tall" 'BEGIN{print 0.08*t}')" '$1=="Head"{hx=$2;hy=$3;hz=$4} $1=="crown"{cy=$3} $1=="hand_l"||$1=="middle_02_l"{lx+=$2/2;ly+=$3/2;lz+=$4/2} $1=="hand_r"||$1=="middle_02_r"{rx+=$2/2;ry+=$3/2;rz+=$4/2}
    END{printf "care=%.3f,%.3f,%.3f,%.3f,8,SHARE care=%.3f,%.3f,%.3f,%.3f,4 care=%.3f,%.3f,%.3f,%.3f,4", hx,(hy+cy)/2,hz+0.03,(cy-hy)*0.7, lx,ly,lz,hand, rx,ry,rz,hand}' "$o/joints.txt")
  # as many dots on the head as its own sheet has, once the body's paint is nearly as fine
  share=8; [ ! -f "$o/body-shape.glb" ] && [ $side != 4096 ] || share=3
  care=$(echo "$care" | sed "s/SHARE/$share/")
  care="$care $(grep ' eyes; ' "$o/report.txt" | tr ';' '\n' | awk '/ mm at /{printf "care=%.3f,%.3f,%.3f,%.4f,24 ", $6,$7,$8,$3*0.0014}')"
  # drawn from nearer: a ball round the trunk and one round each knee get twice as much of the sheet, or it couldn't hold what was drawn
  [ -z "$near" ] || care="$care $(awk -v t="$tall" '$1=="pelvis"{y+=$3/2;z+=$4/2} $1=="neck_01"{y+=$3/2;z+=$4/2} $1=="calf_l"||$1=="calf_r"{k=k sprintf(" care=%.3f,%.3f,%.3f,%.3f,2",$2,$3,$4,t*0.1)} END{printf "care=0,%.3f,%.3f,%.3f,2%s",y,z,t*0.25,k}' "$o/joints.txt")"
  # its own hands go again: few triangles and little of the sheet for them
  slim=30000; [ "$arms" = own ] || { care=$(echo "$care" | sed 's/,4 /,0.2 /g'); slim=26000; }
  slim=${more:-$slim}
  g= f=; [ -z "$gear" ] || { g=$(out/loose words "$gear" game); f=$(out/loose words "$gear" full); }
  # of the quick one only the joints are read from its larger model
  large=120000:4096; [ -z "$quick" ] || large=60000:512
  # the paint is finer than a sheet of 2048 can hold, and the thin one is made from the body as it was before it got finer
  [ ! -f "$o/body-shape.glb" ] || { care="$care shape=$o/body-shape.glb"; [ $side = 4096 ] || side=3072; }
  [ ! -f "$o/body-drawn.glb" ] || care="$care shape=$o/body-drawn.glb"
  # shellcheck disable=SC2086
  out/light "$o/heavy.glb" "$o/full.glb" $care body:cloth=body:$large $eyes_full $f & a=$!
  # drawn again in fine detail each takes about 5 GB: one after the other
  [ $side != 4096 ] || { wait $a; a=; }
  # shellcheck disable=SC2086
  out/light "$o/heavy.glb" "$o/game.glb" $care body:cloth=body:$slim:$side $eyes_game $g & b=$!
  [ -z "$a" ] || wait $a; wait $b ;;
stand)
  # the free moves have a Walk_Loop only
  walk=Walk_Fwd_Loop; grep -q "\"$walk\"" $rig/moves.json || walk=Walk_Loop
  moves="Idle_Loop Idle_Talking_Loop $walk"
  if [ -f "$me/moves.txt" ]; then
    # a move that isn't in the library is left out: it must not cost the bones
    wanted=; for m in $(cat "$me/moves.txt"); do if grep -q "\"$m\"" $rig/moves.json; then wanted="$wanted $m"; else echo "note: no move $m in $rig/moves.json, left out"; fi; done
    case $wanted in "") ;; *Walk*) moves=$wanted ;; *) moves="$wanted $walk" ;; esac
  fi
  # the slim model stands on the joints of the full one: its own hands are too coarse to find them by
  joints=used=$o/stood.json; [ ! -f "$me/joints.json" ] || joints="$joints joints=$me/joints.json"
  # a machine bends at its joints and nowhere else
  ! grep -q '^  "machine": *true' "$me/brief.json" || plates=plates=yes
  for n in full game; do
    [ $n = full ] || joints=joints=$o/stood.json
    s=; [ -z "$gear" ] || s=$(out/loose words "$gear" stand)
    # shellcheck disable=SC2086
    out/weigh stand "$o/$n.glb" $rig/mannequin-m.glb "$o/$n-stood.glb" $joints $plates $s $eyes_on $rig/humanoid.moves $moves
    if [ -n "$gear" ]; then out/loose tie "$gear" "$o/$n.glb" "$o/$n-stood.glb" "$o/heavy.glb.lines.json" "$o/$n-strung.glb"; else cp "$o/$n-stood.glb" "$o/$n-strung.glb"; fi
  done ;;
arms)
  rm -f "$o/$name-bare.glb" "$o/$name-full-bare.glb" "$o/$name-unfit.glb" "$o/$name-full-unfit.glb"
  for n in $both; do
    to=$o/$name-full.glb; [ $n = full ] || to=$o/$name.glb
    if [ "$arms" = own ]; then cp "$o/$n-strung.glb" "$o/$n-armed.glb"
    # shellcheck disable=SC2086
    else set -- $arms; whose=$1; shift; out/arms give "$o/$n-strung.glb" studio/bloodlathe/parts/arms/$whose.glb "$o/$n-armed.glb" ${hand:+hand=$hand} "$@" 2> "$o/arms.txt" || {
      # arms too short for a hand of that length keep the hands that were drawn: better than no bones
      cat "$o/arms.txt" >&2; grep -q "no room for a forearm" "$o/arms.txt" || exit 1
      echo "its arms are too short for ready-made hands, so it keeps the drawn ones, and their fingers stay stiff   NOT GOOD"; cp "$o/$n-strung.glb" "$o/$n-armed.glb"; }; fi
    # shellcheck disable=SC2086
    if [ "$feet" != own ]; then set -- $feet; whose=$1; shift; out/arms feet "$o/$n-armed.glb" studio/bloodlathe/parts/feet/$whose.glb "$o/$n-footed.glb" "$@"; mv "$o/$n-footed.glb" "$o/$n-armed.glb"; fi
    out/weigh act "$o/$n-armed.glb" "$o/$n-acted.glb"
    # shellcheck disable=SC2086
    out/arms lean "$o/$n-acted.glb" "$to" $press
    out/spin "$to" --check-skin
  done
  [ -n "$heavy" ] || [ ! -f "$o/body-shape.glb" ] || heavy='kilobytes=8000 graphics=90'
  # shellcheck disable=SC2086
  out/arms weigh "$o/$name.glb" $heavy ;;
move)
  sheet=$me/character.json
  for n in "$name" "$name-full"; do if [ -f "$o/$n-bare.glb" ]; then mv "$o/$n-bare.glb" "$o/$n.glb"; elif [ -f "$o/$n-unfit.glb" ]; then mv "$o/$n-unfit.glb" "$o/$n.glb"; fi; rm -f "$o/$n-unfit.glb"; done
  if [ ! -f "$sheet" ]; then
    kilos=$(sed -n 's/.*"kilos": *\([0-9.]*\).*/\1/p' "$me/brief.json" | head -1); kilos=${kilos:-$(awk -v t="$tall" 'BEGIN{printf "%d", 80*(t/1.8)^3+0.5}')}
    out/perform-tool sheet "$name" "$kilos" "$o/$name.glb" > "$sheet.new" && mv "$sheet.new" "$sheet"; echo "wrote $sheet, somebody at ease of $kilos kg"
  fi
  : > "$o/seen.txt"
  for to in "$o/$name.glb" "$o/$name-full.glb"; do
    [ -f "$to" ] || continue
    [ "$to" = "$o/$name.glb" ] && show=$o/show.glb || show=
    echo "$(basename "$to")" >> "$o/seen.txt"
    # shellcheck disable=SC2086
    c=0; out/perform-tool "$sheet" "$to" "$o/moved.glb" $show >> "$o/seen.txt" || c=$?
    case $c in 0) ;; 2) good=2 ;; *) exit 1 ;; esac
    # no joint of anybody bends the wrong way: put right where it does, and wrong if that isn't enough
    out/weigh bends "$o/moved.glb" "$to" >> "$o/seen.txt" 2>&1 || good=2
    # and nobody stands in the floor: the skin that is handed over, in every move, the ready-made ones too
    out/weigh soles "$to" "$to" >> "$o/seen.txt" 2>&1 || good=2
    # in a fight a foot stands or steps, and never drags. Where the whole body goes meanwhile stands in the file: docs/in-your-game.md
    # shellcheck disable=SC2086
    out/loose steps "$to" $rig/humanoid.moves "$to" $fights >> "$o/seen.txt" 2>&1 || { good=2; echo "its feet drag in its attacks, as they were recorded" >> "$o/seen.txt"; }
    # when each blow lands goes into the file. Nothing is in its hand yet, so nothing gets slower here
    # shellcheck disable=SC2086
    out/loose heavy "$to" $rig/moves.json "$to" 0 $strikes 2>/dev/null || good=2
  done
  [ -n "$quick" ] || out/perform-tool sure "$sheet" "$o/$name.glb" >> "$o/seen.txt" || good=2
  [ -n "$quick" ] || out/weigh falls "$o/$name.glb" >> "$o/seen.txt" 2>&1 || good=2
  cat "$o/seen.txt" ;;
wear)
  # loose clothes and long hair, last of all: what comes before takes everything for skin
  [ -f "$me/source/wear.json" ] || continue
  for n in "$name" "$name-full"; do
    [ -f "$o/$n.glb" ] || [ -f "$o/$n-bare.glb" ] || continue
    [ -f "$o/$n-bare.glb" ] || cp "$o/$n.glb" "$o/$n-bare.glb"
    rm -f "$o/$n-unfit.glb"
    c=0; out/wear on "$me/source/wear.json" "$o/$n-bare.glb" "$o/$n.glb" || c=$?
    case $c in 0) ;; 2) good=2 ;; *) exit 1 ;; esac
  done
  [ -n "$quick" ] || out/wear try "$o/$name.glb" 2 > "$o/worn.txt" || { good=2; grep "NOT GOOD" "$o/worn.txt"; }
  [ -n "$heavy" ] || [ ! -f "$o/body-shape.glb" ] || heavy='kilobytes=8000 graphics=90'
  # shellcheck disable=SC2086
  out/arms weigh "$o/$name.glb" $heavy ;;
fit)
  [ -f "$me/source/fit.json" ] || continue
  # a thing is shaped from its own eight sides, like a body, all of them at once
  out/loose things "$me/source/fit.json" > "$o/things.txt"
  while read -r n high made tris dots; do
    [ -f "$o/$n.glb" ] && [ "$o/$n.glb" -nt "$me/source/$n.png" ] && [ "$o/$n.glb" -nt "$me/source/fit.json" ] || {
      mkdir -p "$o/$n"; cp "$me/source/$n.png" "$o/$n/body.png"; cp "$me/source/$n.png" "$o/$n/body-paint.png"; [ ! -f "$me/source/$n-normal.png" ] || cp "$me/source/$n-normal.png" "$o/$n/body-normal.png"
      out/spin "$o/$n" --tall "$high" --no-eyes --straight --unturned > "$o/$n/spin.log" 2>&1 && out/light "$o/$n/body.glb" "$o/$n.glb" "$n:$made=body:$tris:$dots" >> "$o/$n/spin.log" 2>&1 || { tail -3 "$o/$n/spin.log" >&2; rm -f "$o/$n.glb"; }
    } &
  done < "$o/things.txt"; wait
  for n in "$name" "$name-full"; do
    [ -f "$o/$n.glb" ] || [ -f "$o/$n-unfit.glb" ] || continue
    [ -f "$o/$n-unfit.glb" ] || cp "$o/$n.glb" "$o/$n-unfit.glb"
    c=0; out/loose fit "$me/source/fit.json" "$o/$n-unfit.glb" "$o/$n.glb" "$o" || c=$?
    case $c in 0) ;; 2) good=2 ;; *) exit 1 ;; esac
    # a heavy thing is swung heavily: the blows land later then, and the file says when
    # shellcheck disable=SC2086
    out/loose heavy "$o/$n.glb" $rig/moves.json "$o/$n.glb" "$swings" $strikes || good=2
  done
  # with a globe, a pack and a tool he may weigh a little more than alone
  if [ $side != 4096 ] && [ -f "$o/body-shape.glb" ]; then out/arms weigh "$o/$name.glb" triangles=36000 kilobytes=10000 graphics=110; elif [ $side = 4096 ]; then out/arms weigh "$o/$name.glb" triangles=36000 kilobytes=12500 graphics=140; else out/arms weigh "$o/$name.glb" triangles=36000 kilobytes=7000 graphics=55; fi || good=2 ;;
*) echo "look, spin, light, stand, arms, move, wear or fit, not $step" >&2; exit 1 ;;
esac; echo "$step $(($(date +%s) - from)) s" | tee -a "$o/times.txt"; node studio/bloodlathe/skill/scripts/steps.mjs built "$name" "$step" "$from" "$o" || true; done
# what it carries, looked at on the finished figure: gear-seen.png
if [ -f "$o/$name.glb" ] && { [ -n "$gear" ] || [ -f "$me/source/fit.json" ]; }; then out/loose seen "$o/$name.glb" "$o/gear-seen.png" || good=2; fi
if [ -f "$o/$name.glb" ] && grep -q '^ *"wings": *"' "$me/brief.json"; then studio/bloodlathe/wings.sh "$name" || { [ $? -eq 2 ] || exit 1; good=2; }; fi
if [ -f "$o/$name.glb" ] && grep -q '^ *"four_arms": *"' "$me/brief.json"; then studio/bloodlathe/fourarms.sh "$name" || { [ $? -eq 2 ] || exit 1; good=2; }; fi
ls -la "$o/$name.glb" "$o/$name-full.glb" 2>/dev/null || true
exit $good
