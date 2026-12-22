// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef CAMERA_TYPE_H
#define CAMERA_TYPE_H

namespace jasperengine{

    enum class CameraType{
        CAMERA_UI,
        CAMERA_ORTHO,
        CAMERA_PERSPECTIVE
    };

    // when a render-to-texture camera renders (docs/specs/scene-rendering-controls.md Part B):
    // each frame, when something drawn shows its texture, every updateInterval seconds of scene
    // time, or only after Camera::render()
    enum class CameraUpdateMode{
        EVERY_FRAME,
        WHEN_VISIBLE,
        INTERVAL,
        VIA_SCRIPTING
    };

}

#endif //CAMERA_TYPE_H
