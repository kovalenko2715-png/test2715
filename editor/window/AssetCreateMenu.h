// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The one Create list (project-window spec 6.6): Assets > Create in the main menu, the Project
// window's toolbar "+" and the Create submenu of each of its right-click menus show these items,
// in this order, with these labels

#include <cstdint>
#include <span>

namespace jasperengine::editor {

    enum class AssetCreateKind : uint8_t {
        Folder,
        LuaScript,
        CppScript,
        CppSource,
        CppHeader,
        HtmlDocument,
        AnimationClip,
        AnimatorController,
        AvatarMask,
        AnimationMontage,
        PoseAnimation,
        AudioMixer,
        SoundEvent,
        PlaceholderSound,
        PhysicsMaterial,
        PhysicsMaterial2D,
        ShakePreset,
        TitleArt,
        ProceduralMaterial,
        SpriteAtlas,    // S45 (the main menu's Create > 2D)
        Palette,        // a .palette (S43; the main menu's Create > 2D)
        NoiseGraph,
        Tileset,        // a .tileset (S50; the main menu's Create > 2D)
        DataAsset,      // a .dataasset of a data class (S95): a submenu of the project's data classes
        FogProfile,     // a .fogprofile (docs/specs/S101-vapor.md R26)
        TileRules,      // a .tilerules (S106 R117; the main menu's Create > 2D)
        VisualEffect,   // a .vfx (docs/specs/VFX-visual-effects.md R59)
        PostProcessingProfile   // a .postprofile (docs/specs/scene-rendering-controls.md R10)
    };

    struct AssetCreateItem {
        AssetCreateKind kind;
        const char* label;        // "Lua Script" (Unity's names, no "Create")
        const char* icon;
        const char* commandId;    // the catalog command of Assets > Create ("": a submenu of the project's items)
        bool separatorBefore;
        // asks for its name first (the name is the class, module or folder) instead of being made
        // at once and renamed in place
        bool nameFirst;
    };

    // In Unity's order
    std::span<const AssetCreateItem> assetCreateItems();
    const AssetCreateItem& assetCreateItem(AssetCreateKind kind);

}
