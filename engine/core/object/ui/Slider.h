// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef SLIDER_H
#define SLIDER_H

#include "RectTransform.h"
#include "component/SliderComponent.h"

namespace jasperengine{
    // Unity's UI Slider (docs/specs/ui-slider.md). Slider(scene) makes the children
    // GameObject > UI > Slider makes (Background, Fill Area > Fill, Handle Slide Area > Handle)
    class JASPERENGINE_API Slider: public RectTransform{
    public:
        Slider(Scene* scene);
        Slider(Scene* scene, Entity entity);
        virtual ~Slider();

        Slider(const Slider& rhs);
        Slider& operator=(const Slider& rhs);
        Slider(Slider&& rhs) noexcept;
        Slider& operator=(Slider&& rhs) noexcept;

        // Slider.value: clamped (rounded with whole numbers); onValueChanged once when it changed
        void setValue(float value);
        float getValue() const;
        // Slider.SetValueWithoutNotify: the same, without onValueChanged
        void setValueWithoutNotify(float value);

        // the value from 0 (minValue) to 1 (maxValue)
        void setNormalizedValue(float normalizedValue);
        float getNormalizedValue() const;

        // the value is clamped to the new range again (onValueChanged when it moved)
        void setMinValue(float minValue);
        float getMinValue() const;
        void setMaxValue(float maxValue);
        float getMaxValue() const;
        void setWholeNumbers(bool wholeNumbers);
        bool isWholeNumbers() const;

        void setDirection(SliderDirection direction);
        SliderDirection getDirection() const;

        void setInteractable(bool interactable);
        bool isInteractable() const;

        // the RectTransforms the Slider moves (NULL_ENTITY: none)
        void setFillRect(Entity fillRect);
        Entity getFillRect() const;
        void setHandleRect(Entity handleRect);
        Entity getHandleRect() const;
    };
}

#endif //SLIDER_H
