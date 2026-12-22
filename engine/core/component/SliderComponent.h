// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef SLIDER_COMPONENT_H
#define SLIDER_COMPONENT_H

#include "util/FunctionSubscribe.h"
#include "ecs/Entity.h"

namespace jasperengine{

    // Unity's Slider.Direction (its order; an int-sized enum: the reflection and the cooked format
    // read an enum field as an int)
    enum class SliderDirection{
        LEFT_TO_RIGHT,
        RIGHT_TO_LEFT,
        BOTTOM_TO_TOP,
        TOP_TO_BOTTOM
    };

    // Unity's Slider (docs/specs/ui-slider.md): a value between minValue and maxValue that the
    // Fill and the Handle show along `direction`, dragged by any pointer. Its children are plain
    // UI elements (GameObject > UI > Slider makes Background, Fill Area > Fill and Handle Slide
    // Area > Handle); the Slider writes only the anchors of fillRect and handleRect along its axis
    struct JASPERENGINE_API SliderComponent{
        Entity fillRect = NULL_ENTITY;
        Entity handleRect = NULL_ENTITY;
        SliderDirection direction = SliderDirection::LEFT_TO_RIGHT;

        float minValue = 0.0f;
        float maxValue = 1.0f;
        // the value is rounded to whole numbers
        bool wholeNumbers = false;
        // between minValue and maxValue; the setters clamp it, the update clamps a raw write
        float value = 0.0f;

        // false: no drag (Unity's Selectable.interactable); a Canvas Group can also turn it off
        bool interactable = true;

        // the new value, once per change made by a drag or by Slider.value (not by
        // setValueWithoutNotify, the Inspector or the MCP tools)
        FunctionSubscribe<void(float)> onValueChanged;

        // every event, for the clears at Stop and on tag removal (tools/check_event_clears.py)
        template<typename F> void forEachEvent(F&& f) { f(onValueChanged); }

        // runtime: a pointer drags it, and where along the axis it took the Handle (UI units from
        // the Handle's centre; 0 when the press was outside it)
        bool pointerDown = false;
        float grabOffset = 0.0f;

        bool needUpdateSlider = true;
    };

}

#endif //SLIDER_COMPONENT_H
