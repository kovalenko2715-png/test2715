// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Whether the JASPERENGINE_BUNDLES module is in this build (S34 module "bundles";
// docs/specs/content-bundles.md, Deviations): the bundle runtime (sources, table, state, catalog,
// the Lua views it installs), the pack version 2 reader, the content key vault and the signature
// and cipher code with Monocypher. OFF in a player whose project has no bundle signing key and no
// Protect Content (a lite variant, a Compile build that does not need it): every bundle source
// compiles to nothing there and BundlesOff.cpp answers the calls the engine and Lua make, with
// not_available. Undefined means on, like the other modules' switches: the Xcode project is told
// JASPERENGINE_BUNDLES=0 only for a player that leaves it out.
#if !defined(JASPERENGINE_BUNDLES) || JASPERENGINE_BUNDLES
    #define JASPERENGINE_BUNDLES_ENABLED 1
#else
    #define JASPERENGINE_BUNDLES_ENABLED 0
#endif
