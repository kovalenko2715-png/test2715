#include "CubeScript.h"
#include "Log.h"
#include "Screen.h"

using namespace jasperengine;

CubeScript::CubeScript(Scene* scene, Entity entity): ScriptBase(scene, entity) {
    REGISTER_ENGINE_EVENT(onUpdate);
}

void CubeScript::onUpdate() {
    if (!logged) {
        logged = true;
        Log::print("[CPPCUBE] the C++ script runs\n");
    }
#ifdef __ANDROID__
    // --rotation-check reads what the game gets. A half turn can leave both dimensions unchanged.
    const int width = Screen::getWidth();
    const int height = Screen::getHeight();
    const int orientation = static_cast<int>(Screen::getOrientation());
    if (width != lastWidth || height != lastHeight || orientation != lastOrientation) {
        lastWidth = width;
        lastHeight = height;
        lastOrientation = orientation;
        Log::print("[CPPCUBE] view %dx%d orientation %d\n", width, height, orientation);
    }
#endif
}
