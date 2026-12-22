// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef VFX_VFXSWITCH_H
#define VFX_VFXSWITCH_H

// Whether the `vfx` player module (JASPERENGINE_VFX, docs/specs/VFX-visual-effects.md R58) is in
// this build. OFF leaves VfxSystem out (no instance plays; the Visual Effect component still loads)
// and binds Lua's VisualEffect as stubs that log once. Undefined means on, like dialogue's switch:
// the Xcode project is told JASPERENGINE_VFX=0 only when an export leaves it out.

#if !defined(JASPERENGINE_VFX) || JASPERENGINE_VFX
    #define JASPERENGINE_VFX_ENABLED 1
#else
    #define JASPERENGINE_VFX_ENABLED 0
#endif

#endif // VFX_VFXSWITCH_H
