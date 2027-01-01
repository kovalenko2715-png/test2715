#!/bin/sh
# One picture and one line of text in, a finished figure out. Nobody has to write or mend anything in between.
#   studio/bloodlathe/from.sh NAME PICTURE.png "who it is, in one line" [person|animal|fish|beast|snake|crawler|chain]      on a Mac with the ChatGPT app: it reads the picture and draws the sheets on the owner's plan
# 1 the brief writes itself (skill/scripts/brief.mjs), 2 all drawings are ordered at once (sheets.mjs), 3 figure.sh builds and checks. Each can be run alone; run this again and it goes on where it stopped.
# Without the last word it looks at every skeleton we have, library/parts/skeletons.jpg, and takes the one that comes closest.
# animal: four legs and one head; fish: whatever swims; beast: four legs and long necks; snake: a long body without legs; crawler: one body with legs all round; chain: a long body of segments (skill/scripts/bodies.mjs). All end up in out/beast/NAME/NAME.glb.
# QUICK=1 before the line: only the drawings and the build of a quick first model.
# The figure ends up in out/figure/NAME/NAME.glb. Ends with 2 if a check isn't content.
set -eu; [ $# -eq 3 ] || [ $# -eq 4 ] || { sed -n 2,7p "$0" >&2; exit 1; }
case $1 in *[!a-z0-9-]*|'') echo "a name of small letters, digits and hyphens" >&2; exit 1 ;; esac
case $2 in /*) picture=$2 ;; *) picture=$PWD/$2 ;; esac
cd "$(dirname "$0")/../.."; me=studio/creatures/$1; s=studio/bloodlathe/skill/scripts
if [ -f "$me/brief.json" ]; then kind=$(node $s/skeletons.mjs kind "$me"); else kind=${4:-$(node $s/skeletons.mjs choose "$picture" "$3")} || exit 1
  case $kind in person) node $s/brief.mjs "$me" "$picture" "$3" ;; *) node $s/bodies.mjs "$kind" "$me" "$picture" "$3" ;; esac
  node $s/steps.mjs say "$1" "The picture is read. What was seen in it stands in $me/brief.json" || true; fi
[ "$kind" != prop ] || { echo "It is a thing without bones: studio/bloodlathe/prop.sh" >&2; exit 1; }
set -- "$1" "$kind"; q=; [ -z "${QUICK:-}" ] || q=quick
# one drawing that did not come need not end it: the build says what it misses
node $s/sheets.mjs "$me" ${q:-all} || [ -n "$q" ]
case $2 in beast) t=beast ;; animal|fish) t=animal ;; snake) t=snake ;; chain|crawler) t=pieces ;; *) t=figure ;; esac; studio/bloodlathe/$t.sh "$1" $q
