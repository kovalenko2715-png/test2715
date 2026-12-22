// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The Lua and C++ class of a GameObject (ProjectUtils::getEntityClassInfo: script property types,
// completion, the C++ script's base class). S107 D1a T9: a Text Mesh (a Text without a
// RectTransform) is a TextMesh, not a Text, whose handle reads the RectTransform it has not.

#include "Scene.h"
#include "component/RectTransformComponent.h"
#include "component/TextComponent.h"
#include "component/TextMeshComponent.h"
#include "component/Transform.h"
#include "component/UIComponent.h"
#include "util/ProjectUtils.h"

#include <gtest/gtest.h>

namespace ProjectUtilsTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace {

    Entity textEntity(Scene& scene, bool rectTransform, bool textMesh){
        const Entity entity = scene.createEntity();
        scene.addComponent<Transform>(entity, {});
        if (rectTransform)
            scene.addComponent<RectTransformComponent>(entity, {});
        scene.addComponent<UIComponent>(entity, {});
        scene.addComponent<TextComponent>(entity, {});
        if (textMesh)
            scene.addComponent<TextMeshComponent>(entity, {});
        return entity;
    }

}

TEST(ProjectUtils, TextMeshObjectClass){
    Scene scene;
    const Entity card = textEntity(scene, false, true);
    const ProjectUtils::EntityClassInfo info = ProjectUtils::getEntityClassInfo(&scene, card);
    EXPECT_EQ(info.name, "TextMesh");
    EXPECT_TRUE(info.derivesObject);
    EXPECT_FALSE(info.derivesMesh);

    // a UI Text stays a Text, and a RectTransform makes a Text Mesh a UI Text (UISystem lays it out so)
    EXPECT_EQ(ProjectUtils::getEntityTypeName(&scene, textEntity(scene, true, false)), "Text");
    EXPECT_EQ(ProjectUtils::getEntityTypeName(&scene, textEntity(scene, true, true)), "Text");
}

}  // namespace ProjectUtilsTest_cpp
