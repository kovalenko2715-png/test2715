// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// What a Compile build's generated key routine registers with the content key vault
// (docs/specs/content-bundles.md R59; ContentKeyVault.h explains the vault). The generated
// content_keys.cpp includes only this, so it compiles in any target's build of the game.

#include "Export.h"

#include <array>
#include <cstdint>

namespace jasperengine::bundle {

    // writes S1 ^ S2 ^ S3 of `entry` into `out` (32 bytes)
    using CompiledKeyRoutine = void (*)(uint32_t entry, uint8_t* out);
    // Called by the generated routine's registrar before main; `keyIds` lists each entry's key id
    // (BundlePack.h's PackKeyId) and lives as long as the program
    JASPERENGINE_API void setCompiledKeyRoutine(CompiledKeyRoutine routine, const std::array<uint8_t, 16>* keyIds, uint32_t count, bool bound);

}
