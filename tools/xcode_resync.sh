#!/bin/bash
# Runs every Xcode project sync that tools/ci/lint.sh checks, in write mode, xcode_sync_sources.py first: it
# lists a new source where its key picks rather than at a section's end, so two branches' additions merge
# without a conflict, and the other syncs then find the source listed. After a conflict in project.pbxproj:
# take main's file (git checkout --theirs, or origin/main's), run this, commit.
set -euo pipefail
cd "$(dirname "$0")/.."
python3 tools/xcode_sync_sources.py
for sync in tools/xcode_sync_*.py tools/*/xcode_sync_*.py; do
    [ "$sync" = tools/xcode_sync_sources.py ] || python3 "$sync"
done
