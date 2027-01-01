#!/bin/sh
# The duel: the same figures play the same moves twice, side by side, as the tools did it before any of this (commit 3f69643, or MAIN=...) and as they do it now. For trying out movement before anybody else gets it.
#   testing/duel/duel.sh BODIES        builds everything into out/duel/page and says what it measured
#   testing/duel/duel.sh BODIES show   and opens the page: http://localhost:4190
# BODIES is a folder with ostrak.glb and armored-warrior.glb as main left them. They aren't in this repository. The third body, the mannequin with a long pole, is made here.
set -eu
from=$(cd "${1:?the folder with ostrak.glb and armored-warrior.glb}" && pwd); cd "$(dirname "$0")/../.."; export PATH="$HOME/.blood/bin:$PATH"
o=out/duel; rig=library/parts/humanoid; was=${MAIN:-3f69643}; mkdir -p $o/main $o/floor $o/path $o/heavy
# frozen, or what was measured last week can't be compared
(cd "$from" && sha256sum -c -) <<END
$(cat testing/duel/bodies.sha256)
END
# the tool as it was
[ -x $o/loose-main ] && [ "$(cat $o/main-is 2>/dev/null)" = "$(git rev-parse "$was")" ] || {
  rm -rf $o/tree; mkdir $o/tree; git archive "$was" | tar x -C $o/tree
  (cd $o/tree && blood pkg fetch && blood build studio/bloodlathe/loose -o "$OLDPWD/$o/loose-main"); rm -rf $o/tree; git rev-parse "$was" > $o/main-is; }
blood build studio/bloodlathe/loose -o $o/loose; blood build studio/bloodlathe/weight -o out/weigh; blood build testing/duel/dress -o $o/dress
for n in ostrak armored-warrior; do cp "$from/$n.glb" $o/main/; $o/loose again "$from/$n.glb" $rig/humanoid.moves $o/floor/$n.glb; done
node testing/duel/pole.mjs $o/pole.glb
$o/dress $rig/mannequin-m.glb $rig/humanoid.moves $o/plain.glb Idle_Loop Walk_Loop Jog_Fwd_Loop Sprint_Loop Sword_Idle Sword_Attack Sword_Block Sword_Dash Sword_Regular_Combo Sword_Heavy_Combo Roll Jump_Start Jump_Loop Jump_Land TreeChopping_Loop
$o/loose-main give $o/pole.glb $o/plain.glb $o/main/mannequin.glb hand 2>/dev/null; $o/loose give $o/pole.glb $o/plain.glb $o/floor/mannequin.glb hand 2>/dev/null
# feet that stand or step, and then the floor again, for the hips may have come down
for n in ostrak armored-warrior mannequin; do ($o/loose steps $o/main/$n.glb $rig/humanoid.moves $o/steps-$n.glb Sword_Attack Sword_Regular_Combo Sword_Heavy_Combo Sword_Dash Sword_Block && $o/loose again $o/steps-$n.glb $rig/humanoid.moves $o/path/$n.glb && rm $o/steps-$n.glb
  $o/loose heavy $o/path/$n.glb $rig/moves.json $o/heavy/$n.glb own Sword_Attack Sword_Regular_Combo Sword_Heavy_Combo Sword_Dash) & done; wait
node testing/duel/pack.mjs $o/page ostrak="Ostrak, with a maul" armored-warrior="Armored warrior, with a sword" mannequin="Mannequin, with a pole" -- main="As it was"=$o/main floor="Knows the floor"=$o/floor path="Feet stand and step"=$o/path heavy="Feels the weight"=$o/heavy
for v in main floor path heavy; do (echo "== $v"; node testing/duel/measure.mjs $o/$v/*.glb; for n in ostrak armored-warrior mannequin; do out/weigh bends $o/$v/$n.glb | grep '^WRONG' | sed "s/^/$n: /" || true; done) > $o/said-$v & done; wait; cat $o/said-main $o/said-floor $o/said-path $o/said-heavy
[ "${2:-}" != show ] || exec node testing/duel/serve.mjs $o/page
