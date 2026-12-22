// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Pixels Per Unit of sprites and tilemaps (docs/specs/S41-pixel-perfect-camera.md R6)

#include "component/SpriteComponent.h"
#include "sprite/SpriteSheet.h"

namespace jasperengine {

    float resolvePixelsPerUnit(float pixelsPerUnit){
        return pixelsPerUnit > 0.0f ? pixelsPerUnit : (float)Engine::getPixelsPerUnit();
    }

    Vector2 spritePixelSize(const SpriteComponent& sprite){
        return Vector2((float)(sprite.width > 0 ? sprite.width : sprite.autoWidth), (float)(sprite.height > 0 ? sprite.height : sprite.autoHeight));
    }

    Vector2 spriteWorldSize(const SpriteComponent& sprite){
        const float ppu = resolvePixelsPerUnit(sprite.pixelsPerUnit);
        const Vector2 pixels = spritePixelSize(sprite);
        // a native axis of a sheet sprite is drawn over the sheet's Pixels Per Unit (the import's)
        const float sheetPpu = !sprite.sheet.empty() && sprite.pixelsPerUnit <= 0.0f && sprite.sheetData && sprite.sheetData->pixelsPerUnit > 0.0f
                               ? sprite.sheetData->pixelsPerUnit : ppu;
        return Vector2(sprite.size.x > 0.0f ? sprite.size.x : pixels.x / (sprite.width > 0 ? ppu : sheetPpu),
                       sprite.size.y > 0.0f ? sprite.size.y : pixels.y / (sprite.height > 0 ? ppu : sheetPpu));
    }

}
