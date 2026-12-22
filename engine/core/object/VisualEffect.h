// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Visual Effect of a GameObject (docs/specs/VFX-visual-effects.md R26-R33, R100): Lua
// `VisualEffect(scene, entity)` and `gameObject:getVisualEffect()`, and C++ scripts. It ADDS a
// Visual Effect when the GameObject has none. Its playback goes through the scene's VfxSystem (the
// `vfx` player module); in a player built without the module every call logs once and does
// nothing. VisualEffectHandle is a spawned effect's handle (R31). Main thread only (ECS).

#ifndef VISUAL_EFFECT_H
#define VISUAL_EFFECT_H

#include "object/EntityHandle.h"
#include "component/VisualEffectComponent.h"
#include "math/Curve.h"
#include "math/Quaternion.h"
#include "math/Vector3.h"
#include "math/Vector4.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace jasperengine{

    class GameObject;

    // A spawned Visual Effect (VisualEffect.spawn): valid while it plays and its scene lives
    class JASPERENGINE_API VisualEffectHandle{
    public:
        VisualEffectHandle() = default;
        VisualEffectHandle(Scene* scene, uint32_t slot, uint32_t generation);

        bool isPlaying() const;
        // seconds since it started, 0 once it ended
        float getTime() const;
        void stop();

    private:
        std::weak_ptr<char> sceneLifetime;
        Scene* scene = nullptr;
        uint32_t slot = 0;
        uint32_t generation = 0;
    };

    // What VisualEffect.spawn takes, as Lua gives it
    struct JASPERENGINE_API VisualEffectSpawn{
        std::string asset;
        Scene* scene = nullptr;
        Vector3 position = Vector3(0.0f, 0.0f, 0.0f);
        Quaternion rotation;
        Vector3 scale = Vector3(1.0f, 1.0f, 1.0f);
        Entity parent = NULL_ENTITY;
        bool hasEndpoints = false;
        Vector3 from = Vector3(0.0f, 0.0f, 0.0f);
        Vector3 to = Vector3(0.0f, 0.0f, 0.0f);
        std::string path;
        uint32_t seed = 0;
        std::vector<VisualEffectOverride> overrides;
        bool exemptFromHitStop = false;
    };

    class JASPERENGINE_API VisualEffect: public EntityHandle{

    public:
        VisualEffect(Scene* scene, Entity entity);
        virtual ~VisualEffect();

        VisualEffect(const VisualEffect& rhs);
        VisualEffect& operator=(const VisualEffect& rhs);
        VisualEffect(VisualEffect&& rhs) noexcept = default;
        VisualEffect& operator=(VisualEffect&& rhs) noexcept = default;

        // the .vfx it plays (a new one binds at the next update)
        void setEffect(const std::string& path);
        std::string getEffect() const;

        void play();
        void pause();
        void stop();
        // R26: exact for layers that are functions of time; fires no marker
        void seek(float seconds);
        float getTime() const;
        float getDuration() const;
        bool isPlaying() const;

        void setSpeed(float speed);
        float getSpeed() const;
        void setLoop(VisualEffectLoop loop);
        VisualEffectLoop getLoop() const;

        // R30: this play's value of an exposed parameter; false (and a warning) when the effect
        // has none of that name and type
        bool setFloat(const std::string& name, float value);
        bool setColor(const std::string& name, const Vector4& color);
        bool setGradient(const std::string& name, const Gradient& gradient);
        // R29: this play's path bindings; false (and a warning) when the effect has no such path
        bool setPathEndpoints(const std::string& path, const Vector3& from, const Vector3& to);
        // the same with ends that follow GameObjects (NULL_ENTITY: the point; with an object the point
        // is an offset in its space): the component's Path Binding, resolved every frame
        // (docs/specs/particle-limits-paths-skinned-shape.md R7)
        bool setPathEndpoints(const std::string& path, const Vector3& from, Entity fromObject, const Vector3& to, Entity toObject);
        bool setPath(const std::string& path, GameObject* spline);
        bool clearPath(const std::string& path);

        // the script's handlers: each call replaces the one before (R33)
        void onFinished(lua_State* L);
        void onMarker(const std::string& marker, lua_State* L);

        // R31: plays `spawn.asset` with no GameObject, in `spawn.scene` (the parent's scene, else
        // the given one, else the main scene)
        static VisualEffectHandle spawn(const VisualEffectSpawn& spawn);
        // R35: 0..1, scales every Flash and Impact Frame (0 removes them)
        static void setReduceFlashing(float scale);
        static float getReduceFlashing();
    };

}

#endif //VISUAL_EFFECT_H
