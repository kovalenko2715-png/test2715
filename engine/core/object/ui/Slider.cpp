// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "Slider.h"

#include "component/UIComponent.h"
#include "subsystem/UISystem.h"

using namespace jasperengine;

Slider::Slider(Scene* scene): RectTransform(scene){
    addComponent<UIComponent>();
    addComponent<SliderComponent>();
    RectTransformComponent& layout = getComponent<RectTransformComponent>();
    layout.width = 160;
    layout.height = 20;
    scene->getSystem<UISystem>()->createSliderObjects(getEntity(), getComponent<SliderComponent>());
}

Slider::Slider(Scene* scene, Entity entity): RectTransform(scene, entity){
}

Slider::~Slider(){
}

Slider::Slider(const Slider& rhs) = default;
Slider& Slider::operator=(const Slider& rhs) = default;
Slider::Slider(Slider&& rhs) noexcept = default;
Slider& Slider::operator=(Slider&& rhs) noexcept = default;

void Slider::setValue(float value){
    scene->getSystem<UISystem>()->setSliderValue(getEntity(), value, true);
}

float Slider::getValue() const{
    return getComponent<SliderComponent>().value;
}

void Slider::setValueWithoutNotify(float value){
    scene->getSystem<UISystem>()->setSliderValue(getEntity(), value, false);
}

void Slider::setNormalizedValue(float normalizedValue){
    const SliderComponent& slider = getComponent<SliderComponent>();
    const float t = normalizedValue < 0.0f ? 0.0f : (normalizedValue > 1.0f ? 1.0f : normalizedValue);
    setValue(slider.minValue + (slider.maxValue - slider.minValue) * t);
}

float Slider::getNormalizedValue() const{
    return UISystem::getSliderNormalizedValue(getComponent<SliderComponent>());
}

void Slider::setMinValue(float minValue){
    SliderComponent& slider = getComponent<SliderComponent>();
    if (slider.minValue == minValue){
        return;
    }
    slider.minValue = minValue;
    slider.needUpdateSlider = true;
    markChanged<SliderComponent>();
    setValue(slider.value);
}

float Slider::getMinValue() const{
    return getComponent<SliderComponent>().minValue;
}

void Slider::setMaxValue(float maxValue){
    SliderComponent& slider = getComponent<SliderComponent>();
    if (slider.maxValue == maxValue){
        return;
    }
    slider.maxValue = maxValue;
    slider.needUpdateSlider = true;
    markChanged<SliderComponent>();
    setValue(slider.value);
}

float Slider::getMaxValue() const{
    return getComponent<SliderComponent>().maxValue;
}

void Slider::setWholeNumbers(bool wholeNumbers){
    SliderComponent& slider = getComponent<SliderComponent>();
    if (slider.wholeNumbers == wholeNumbers){
        return;
    }
    slider.wholeNumbers = wholeNumbers;
    slider.needUpdateSlider = true;
    markChanged<SliderComponent>();
    setValue(slider.value);
}

bool Slider::isWholeNumbers() const{
    return getComponent<SliderComponent>().wholeNumbers;
}

void Slider::setDirection(SliderDirection direction){
    SliderComponent& slider = getComponent<SliderComponent>();
    slider.direction = direction;
    slider.needUpdateSlider = true;
    markChanged<SliderComponent>();
}

SliderDirection Slider::getDirection() const{
    return getComponent<SliderComponent>().direction;
}

void Slider::setInteractable(bool interactable){
    SliderComponent& slider = getComponent<SliderComponent>();
    slider.interactable = interactable;
    markChanged<SliderComponent>();
}

bool Slider::isInteractable() const{
    return getComponent<SliderComponent>().interactable;
}

void Slider::setFillRect(Entity fillRect){
    SliderComponent& slider = getComponent<SliderComponent>();
    slider.fillRect = fillRect;
    slider.needUpdateSlider = true;
    markChanged<SliderComponent>();
}

Entity Slider::getFillRect() const{
    return getComponent<SliderComponent>().fillRect;
}

void Slider::setHandleRect(Entity handleRect){
    SliderComponent& slider = getComponent<SliderComponent>();
    slider.handleRect = handleRect;
    slider.needUpdateSlider = true;
    markChanged<SliderComponent>();
}

Entity Slider::getHandleRect() const{
    return getComponent<SliderComponent>().handleRect;
}
