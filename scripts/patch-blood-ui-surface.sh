#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
FILE="$ROOT/vendor/blood/pkg/ui/ios/surface.blood"
test -f "$FILE"
python3 - "$FILE" <<'PY'
from pathlib import Path
import sys
p = Path(sys.argv[1])
s = p.read_text()
old = "pub struct Surface<Msg> {\n    window: ui.Scene<Msg>"
new = "pub struct Surface<Msg> {\n    pub window: ui.Scene<Msg>"
if new in s:
    raise SystemExit(0)
if s.count(old) != 1:
    raise SystemExit("Pinned Blood source changed: cannot safely expose the Android scene for event routing")
p.write_text(s.replace(old, new))
PY
echo "Applied the minimal ui.ios.Surface.window visibility patch required by ui.android routing."
