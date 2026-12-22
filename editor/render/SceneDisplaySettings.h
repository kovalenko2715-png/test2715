// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "navigation/NavigationOverlay.h"
#include "terrain/TerrainOverlay.h"
#include "render/RenderCost.h"
#include "render/ViewDrawMode.h"

namespace jasperengine::editor{

    struct SceneDisplaySettings {
        bool showAllJoints       = false;
        bool showAllBones        = false;
        bool showAllBodies       = false;
        bool hideCameraView      = false;
        bool hideLightIcons      = false;
        bool hideSoundIcons      = false;
        bool hideContainerGuides = false;
        bool showOrigin          = true;
        bool showGrid3D          = true;
        bool hideSelectionOutline = false;
        bool disableFaceCulling  = false;
        bool disableFog          = false;
        // the Scene view draws without the volumetric clouds
        bool disableClouds       = false;
        // the scene's post-processing in the Scene view (off by default: the Game view shows it)
        bool showPostProcessing  = false;
        // a stopped scene's clock runs (Scene::getSceneTime: the water's waves and ripples, the
        // shaders declaring sceneTime); off holds it. Play always runs it
        bool animateWater        = true;
        bool showGrid2D          = false;
        float gridSpacing2D      = 50.0f;
        float gridSpacing3D      = 1.0f;
        bool snapToGrid          = false;
        bool snapTile            = false;
        bool snapRotation        = false;
        float rotationSnapDegrees = 15.0f;
        // every lattice's cage, not only the selected ones' (faint)
        bool showAllLattices     = false;
        // Gizmos > Animation (S77 R49): every Animator's IK, root motion paths and foot trails
        bool showIK              = false;
        bool showRootMotion      = false;
        bool showFootTrails      = false;
        // the selected Animator's Mesh Space Rotation bones (docs/specs/mesh-space-rotation.md R30)
        bool showTorsoDirection  = false;
        // the selected Spring Bones' chains, Angle Limits and colliders (skeleton-sharing-spring-bones-variations.md R35)
        bool showSpringBones     = false;
        // S41 R21, in a 2D scene whose main camera has a Pixel Perfect Camera: the wheel in whole
        // pixel steps, the art-pixel grid from 6x, the snapped drawables, moves on whole pixels
        bool pixelZoom           = true;
        bool pixelGrid           = true;
        bool pixelSnapPreview    = true;
        bool pixelMoveSnap       = true;
        // the AI Navigation overlay (S19; navigation/NavigationOverlay.h)
        NavOverlaySettings navigation;
        // the terrain overlay (T1 R65; terrain/TerrainOverlay.h)
        TerrainOverlaySettings terrainOverlay;
        // the Draw Mode (spec S54 R11) and the Stats overlay of the Scene view, and the channel
        // the Vertex Color mode shows (V1 R102)
        ViewDrawMode drawMode = ViewDrawMode::SHADED;
        ViewVertexColorChannel vertexColorChannel = ViewVertexColorChannel::RGB;
        // what the Render Cost mode shows (docs/specs/profiler-attribution.md R21)
        RenderCostMetric renderCostMetric = RenderCostMetric::Draws;
        bool showStats = false;
        // Frame Checks (S99 R9): the view's findings listed at its corner, refreshed twice a second
        bool frameChecks = false;
        // Gizmos > Field Gizmos (S106 R113): every GameObject's script-field gizmos, not only the
        // selected ones' (FieldGizmoView)
        bool fieldGizmos = false;
        // Gizmos > Show Values (S106 R104): every Values layer's cells in their value colours, not
        // only the active one's while a tile tool is up (tilemap/ValueOverlay)
        bool showValues = false;
    };

}
