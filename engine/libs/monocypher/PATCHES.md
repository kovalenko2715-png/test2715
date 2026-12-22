# Monocypher: local patches

Monocypher 4.0.3, the release tarball `monocypher-4.0.3.tar.gz` from
[monocypher.org/download](https://monocypher.org/download/) (GitHub mirror: tag `4.0.3`).

- SHA-256 of the tarball: `8cc9bc341a66249016db9bd70e9142d8d0aef9945973744b1ac05dbc55d8ee66`
- SHA-512, matching upstream's published `monocypher-4.0.3.tar.gz.sha512`:
  `40904ada5c7ee4f7741733e38b69a30a4b0561cbffba5ffe7c2dce16136d540251ec0d9056ff606510d3b5b708fb8a40db7e0870d4a0b2dc17ba2bfb880f8965`
- Licence: BSD-2-Clause OR CC0-1.0 (`LICENCE.md`); JasperEngine uses it under BSD-2-Clause.

## Vendored (byte for byte from the tarball)

`LICENCE.md`, `src/monocypher.c`, `src/monocypher.h`, and from `src/optional/`
`monocypher-ed25519.c` and `monocypher-ed25519.h`, all five in this one directory (the optional
header includes `"monocypher.h"`, found beside it).

Not vendored: `doc/`, `tests/`, `makefile`, `change-prefix.sh`, `monocypher.pc`, the README,
AUTHORS and CHANGELOG.

## Ours

- `CMakeLists.txt`: replaces upstream's makefile; one static C library, hidden visibility.
- No source file is changed: there are no patches. An upgrade replaces the five files from the new
  tarball, records its hashes here, and runs `BundleCrypto.*` of `jasperengine-core-tests`
  (`engine/tests/core/bundle/BundleCryptoTest.cpp`: the RFC 8032 and XChaCha20 vectors).
