// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The uniform budget of the built-in Lit (docs/superpowers/specs/2026-11-04-water-reflections-design.md,
// Follow-ups): every variant of its compile matrix (ShaderLibraryMatrix::buildBuiltinLitVariants,
// as `shaders --library builtin_lit` builds them, with the heavy scenes: sixteen lights per object
// or from screen tiles, S57's capsule and contact shadows, 2D lights and their shadows, fog,
// reflection probes, SSAO and the post colour, on a mesh, with every lobe and on the painted
// terrain), compiled for GLES3, stays within
// - 8 uniform blocks a stage, 16 fragment textures and 16 samplers across the stages, on every
//   backend (ShaderVariantCompiler::checkResourceBudget);
// - the 224 fragment and 256 vertex uniform vectors GLES3 and WebGL2 guarantee, which sokol's GL
//   backends add the stage's blocks up against.

#include "UniformBudgetTestSupport.h"

#include "shader/ShaderLibraryMatrix.h"

#include "shader/ShaderVariantCompiler.h"

#include <gtest/gtest.h>

#include <cstdio>
#include <string>
#include <vector>

namespace lit_uniform_budget_test {

using namespace jasperengine;
using namespace jasperengine::editor;

TEST(LitUniformBudgetSlow, EveryMatrixVariantFits){
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable()) << "this build has no shader compiler";
    const std::vector<ShaderLibraryMatrix::Variant> variants = ShaderLibraryMatrix::buildBuiltinLitVariants();
    size_t heavy = 0;
    for (const ShaderLibraryMatrix::Variant& variant : variants)
        heavy += variant.label.find("heavy scene") != std::string::npos ? 1 : 0;
    ASSERT_GE(heavy, 20u) << "the matrix lost its heavy scenes";

    editor::test::Gles3Budget budget;
    budget.check(variants);
    std::printf("[lit] %zu matrix variants (%zu in heavy scenes); the most fragment uniform vectors: %zu of 224, %s\n",
                budget.compiled, heavy, budget.worstFragment, budget.worstName.c_str());
}

}  // namespace lit_uniform_budget_test
