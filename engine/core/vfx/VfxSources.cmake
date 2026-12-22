# Visual Effects (docs/specs/VFX-visual-effects.md). Included by engine/CMakeLists.txt; every file
# of this folder is listed exactly once, in one of two lists:
#
# - JASPERENGINE_VFX_SRCS, the core every build compiles: the `.vfx` document, its codec and
#   migrations, the layer field tables, the path templates and validation, the built-in image
#   paths and the baked sheet reader. Pure data: what the editor, the export and the tests read.
# - JASPERENGINE_VFX_MODULE_SRCS, the `vfx` player module (R58, JASPERENGINE_VFX): the evaluator,
#   the effect asset and instance, the geometry, the ramp and render services. A player built
#   without the module compiles none of it (R57), nor RenderSystem's hooks into it.
#
# Listed by hand (tools/xcode_sync_sources.py evaluates this file to keep the Xcode project in
# step): a new file of this folder joins one of the two lists.

set(JASPERENGINE_VFX_SRCS
    core/vfx/VfxBaked.cpp
    core/vfx/VfxCodec.cpp
    core/vfx/VfxDocument.cpp
    core/vfx/VfxDocumentOps.cpp
    core/vfx/VfxLayerFields.cpp
    core/vfx/VfxMigrations.cpp
    core/vfx/VfxPaths.cpp
    core/vfx/VfxPatterns.cpp
)
set(JASPERENGINE_VFX_MODULE_SRCS
    core/vfx/VfxCompiled.cpp
    core/vfx/VfxEffectAsset.cpp
    core/vfx/VfxEvaluator.cpp
    core/vfx/VfxGeometry.cpp
    core/vfx/VfxInstance.cpp
    core/vfx/VfxRamp.cpp
    core/vfx/VfxRender.cpp
    core/vfx/VfxTitleSource.cpp
    core/vfx/VfxVideoSource.cpp
)
