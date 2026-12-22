// Written by tools/players/write_hashes.py for a release (v* or nightly-*): the
// sha256 of every player runtime archive of that release (docs/specs/S30-shipping.md D5), and of
// every engine library archive as "enginelib-<id>" (docs/specs/S102-prebuilt-engine-library.md R3). A
// development editor has none, so it trusts only players and engine libraries on this machine.
#pragma once

#define JASPERENGINE_PLAYER_RUNTIME_HASHES \
    /* {"linux-x64-glcore-release", "<sha256>", <bytes>}, */
