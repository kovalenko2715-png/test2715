#pragma once

#include "ScriptBase.h"
#include "Engine.h"

// The C++ script of the engine library link check (docs/specs/S102-prebuilt-engine-library.md AC3): the scene
// uses it, so a build of this game compiles the game's own units against the engine library
class CubeScript : public jasperengine::ScriptBase {
public:
    CubeScript(jasperengine::Scene* scene, jasperengine::Entity entity);

    void onUpdate();

private:
    bool logged = false;
#ifdef __ANDROID__
    int lastWidth = 0;
    int lastHeight = 0;
    int lastOrientation = 0;
#endif
};
