// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef VISUAL_EFFECT_COMPONENT_H
#define VISUAL_EFFECT_COMPONENT_H

// The Visual Effect (docs/specs/VFX-visual-effects.md R24-R32): plays a `.vfx` at its GameObject.
// It adds no renderer: VfxSystem (the `vfx` player module) owns one instance per component and
// hands RenderSystem one queue item per instance. Always built (core), so a scene that has one
// loads in every player; without the module it plays nothing.

#include "Export.h"
#include "asset/AssetRef.h"
#include "ecs/Entity.h"
#include "math/Curve.h"
#include "math/Vector3.h"
#include "math/Vector4.h"

#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine{

    // Stored as ints: append only
    enum class VisualEffectLoop : uint8_t { Asset, On, Off };
    enum class VisualEffectStopAction : uint8_t { None, Disable, Destroy, Callback };
    // R37 (Auto: Baked on the Low device tier when a current bake exists)
    enum class VisualEffectRenderMode : uint8_t { Live, Baked, Auto };
    // R29: what a path of the effect follows for this instance
    enum class VisualEffectPathMode : uint8_t { Authored, Endpoints, Spline };

    // one path id's binding (R29); also a Particle System's Path (docs/specs/particle-limits-paths-skinned-shape.md R6)
    struct JASPERENGINE_API VisualEffectPathBinding{
        std::string path;                                   // the document's path id
        VisualEffectPathMode mode = VisualEffectPathMode::Authored;
        // Endpoints: world points, or with a From / To Object that object's transform applied to them
        Vector3 from = Vector3(0.0f, 0.0f, 0.0f);
        Vector3 to = Vector3(0.0f, 0.0f, 0.0f);
        Entity spline = NULL_ENTITY;                        // Spline: the GameObject with a Spline
        Entity fromObject = NULL_ENTITY;                    // Endpoints: the start follows it (R7)
        Entity toObject = NULL_ENTITY;

        bool operator==(const VisualEffectPathBinding& other) const{
            return path == other.path && mode == other.mode && from == other.from && to == other.to && spline == other.spline &&
                   fromObject == other.fromObject && toObject == other.toObject;
        }
        bool operator!=(const VisualEffectPathBinding& other) const{ return !(*this == other); }
    };

    // one exposed parameter's instance value (R30); the property "overrides.<name>"
    struct JASPERENGINE_API VisualEffectOverride{
        std::string name;                                   // the exposed name
        std::string type;                                   // "float" "color" "gradient"
        float value = 0.0f;                                 // float
        Vector4 color = Vector4(1.0f, 1.0f, 1.0f, 1.0f);    // color: linear rgba
        Gradient gradient;                                  // gradient

        bool operator==(const VisualEffectOverride& other) const{
            return name == other.name && type == other.type && value == other.value && color == other.color && gradient == other.gradient;
        }
        bool operator!=(const VisualEffectOverride& other) const{ return !(*this == other); }
    };

    struct JASPERENGINE_API VisualEffectComponent{
        bool enabled = true;
        AssetRef effect;                                    // the .vfx, assets-relative (GUID tracked by the editor)
        bool playOnAwake = true;
        VisualEffectLoop loop = VisualEffectLoop::Asset;
        float speed = 1.0f;                                 // 0..10
        // the effect's time; with Drive Time a clip, an Animator or a script sets it and the effect
        // seeks there (R27, keyable as visualeffect.time)
        float time = 0.0f;
        bool driveTime = false;
        bool useUnscaledTime = false;
        uint32_t seed = 0;                                  // with Auto Random Seed off; 0: the document's
        bool autoRandomSeed = true;                         // R32: a new seed on each play
        VisualEffectStopAction stopAction = VisualEffectStopAction::None;
        bool screenEffects = true;                          // R35: off drops this instance's Screen and Overlay layers
        VisualEffectRenderMode renderMode = VisualEffectRenderMode::Live;
        std::vector<VisualEffectPathBinding> paths;         // R29, by path id
        std::vector<VisualEffectOverride> overrides;        // R30, "overrides.<name>" properties

        // runtime, never saved
        // a field the system reads changed (the effect, a binding, an override): bind again
        bool needUpdate = true;
        // a clip track or a script wrote `time` this frame: it seeks (R27)
        bool timeKeyed = false;
    };

}

#endif //VISUAL_EFFECT_COMPONENT_H
