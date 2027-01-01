#!/bin/sh
# Sharp cloth, hide and metal. On the eight-side sheet a man is only 2 dots to the centimetre, so what is painted from it stays blurred on any size of texture. Here the painted body is photographed, drawn again in fine detail and painted once more, at about 10 dots to the centimetre.
#   studio/bloodlathe/sharp.sh NAME photo      after the first build: takes the photographs, studio/creatures/NAME/close/front-photo.png and so on
#   studio/bloodlathe/sharp.sh NAME            photo, and has them drawn by the ChatGPT app; skill/scripts/close.mjs FOLDER --dry has the words for others. Then figure.sh or beast.sh NAME close light ... builds it again
#   studio/bloodlathe/sharp.sh NAME closer     a person, once those six are drawn: photographs chest, back, belt, seat, knees and shoulders from twice as near. If one of the six doesn't fit it takes none and ends with 2; `closer anyway` takes them all the same
#   studio/bloodlathe/sharp.sh NAME lay        lays on what is there; figure.sh and beast.sh call it. Ends with 2 if a drawing doesn't fit its photograph and was left out
# People and machines, and the trunk of a beast. The pieces of a chain have a sheet each and are fine enough.
set -eu; cd "$(dirname "$0")/../.."; export PATH="$HOME/.blood/bin:$PATH"
name=${1:?which body?}; me=studio/creatures/$name; s=studio/bloodlathe/skill/scripts/close.mjs
kind=$(node $s "$me" --kind); case $kind in
  person) o=out/figure/$name how= ;; whole) o=out/figure/$name how=whole ;; beast) o=out/beast/$name/trunk how=beast ;; animal) o=out/beast/$name/body how=beast ;;
  *) echo "Each piece of such a body has a sheet of its own already. Nothing to do"; exit 0 ;; esac
[ -f "$o/body.glb" ] || { echo "Build it first" >&2; exit 1; }
[ -x out/close ] && [ -z "$(find studio/bloodlathe/close studio/bloodlathe/spin studio/bloodlathe/shapes engine/model -name '*.blood' -newer out/close | head -1)" ] || tools/turn blood build studio/bloodlathe/close -o out/close
# as spin painted it: everything is laid on that, never on what was laid on before
[ -f "$o/body-drawn.glb" ] || cp "$o/body.glb" "$o/body-drawn.glb"
# shellcheck disable=SC2086
case ${2:-all} in
photo|all)
  mkdir -p "$me/close"; tools/turn out/close photo "$o/body-drawn.glb" "$me/close" $how
  [ "${2:-all}" = photo ] || node $s "$me" ;;
closer) [ "$kind" = person ] || { echo "Only a person has close-ups"; exit 0; }
  c=0; tools/turn out/close closer "$o/body-drawn.glb" "$me/close" ${3:+anyway} 2> "$o/closer.txt" || c=$?; cat "$o/closer.txt" >&2; exit $c ;;
lay) [ "$kind" != whole ] || how="whole fine=2"; tools/turn out/close lay "$o/body-drawn.glb" "$me/close" "$o/body.glb" $how ;;
*) echo "photo, closer, lay, or nothing" >&2; exit 1 ;;
esac
