// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// ShaderType::HTMLUI: both variants cross-compile for every backend with the reflection
// RmlRenderer looks up by name, and the shader pool knows the type's names. HTMLUI_PRIM's text
// slot index, from the quad's instance stream, is bounded in the GLES3 source (an index past a
// uniform array is undefined there). CPU only.

#include "pool/ShaderPool.h"
#include "shader/ShaderVariantCompiler.h"

#include <gtest/gtest.h>

#include <regex>
#include <string>

using namespace jasperengine;

namespace {

    const ShaderStage* findStage(const ShaderData& data, ShaderStageType type){
        for (const ShaderStage& stage : data.stages){
            if (stage.type == type)
                return &stage;
        }
        return nullptr;
    }

    bool hasAttribute(const ShaderStage& stage, const std::string& name){
        for (const ShaderAttr& attr : stage.attributes){
            if (attr.name == name)
                return true;
        }
        return false;
    }

    const ShaderUniformBlock* findBlock(const ShaderData& data, const std::string& name){
        for (const ShaderStage& stage : data.stages){
            for (const ShaderUniformBlock& block : stage.uniformblocks){
                if (block.name == name)
                    return &block;
            }
        }
        return nullptr;
    }

    // an index expression with its temporaries' definitions in the source substituted, a few
    // levels deep (SPIRV-Cross names them _<n>)
    std::string expandIndex(const std::string& source, const std::string& expression, int depth){
        if (depth == 0)
            return expression;
        std::string expanded = expression;
        static const std::regex temporary("\\b_[0-9]+\\b");
        for (std::sregex_iterator it(expression.begin(), expression.end(), temporary), end; it != end; ++it){
            const std::regex definition("\\b" + it->str() + "\\s*=\\s*([^;]+);");
            std::smatch found;
            if (std::regex_search(source, found, definition))
                expanded += " {" + expandIndex(source, found[1].str(), depth - 1) + "}";
        }
        return expanded;
    }

}

TEST(HtmlUIShaderTest, CompilesAllBackends){
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable()) << "this build has no shader library";

    const ShaderBackend backends[] = {
        ShaderBackend::GLCore, ShaderBackend::GLES3, ShaderBackend::D3D11,
        ShaderBackend::MetalMacOS, ShaderBackend::MetalIOS, ShaderBackend::Vulkan
    };

    for (ShaderBackend backend : backends){
        for (bool textured : {false, true}){
            SCOPED_TRACE(ShaderPool::getShaderBackendName(backend) + (textured ? " textured" : " untextured"));

            const ShaderKey key = ShaderPool::getShaderKey(ShaderType::HTMLUI, ShaderPool::getHtmlUIProperties(textured));
            ShaderData data;
            std::string error;
            std::string log;
            ASSERT_TRUE(ShaderVariantCompiler::compile(key, backend, nullptr, data, &error, &log)) << error << "\n" << log;

            const ShaderStage* vertex = findStage(data, ShaderStageType::VERTEX);
            const ShaderStage* fragment = findStage(data, ShaderStageType::FRAGMENT);
            ASSERT_NE(vertex, nullptr);
            ASSERT_NE(fragment, nullptr);

            EXPECT_TRUE(hasAttribute(*vertex, "a_position"));
            EXPECT_TRUE(hasAttribute(*vertex, "a_color"));
            EXPECT_EQ(hasAttribute(*vertex, "a_texcoord1"), textured);
            EXPECT_GE(data.getAttrIndex(AttributeType::POSITION), 0);
            EXPECT_GE(data.getAttrIndex(AttributeType::COLOR), 0);
            EXPECT_EQ(data.getAttrIndex(AttributeType::TEXCOORD1) >= 0, textured);

            const ShaderUniformBlock* block = findBlock(data, "u_vs_htmluiParams");
            ASSERT_NE(block, nullptr);
            EXPECT_EQ(block->sizeBytes, 80u);
            EXPECT_GE(data.getUniformBlockIndexByName("u_vs_htmluiParams"), 0);

            const std::pair<int, int> texture = data.getTextureIndexByName("u_htmluiTexture");
            if (textured){
                EXPECT_GE(texture.first, 0);
                EXPECT_GE(texture.second, 0);
                ASSERT_FALSE(fragment->textureSamplerPairs.empty());
                EXPECT_EQ(fragment->textureSamplerPairs[0].textureName, "u_htmluiTexture");
                EXPECT_EQ(fragment->textureSamplerPairs[0].samplerName, "u_htmlui_smp");
            }else{
                EXPECT_EQ(texture.first, -1);
                EXPECT_TRUE(fragment->textures.empty());
            }
        }
    }
}

// the quad's slot (int(v_params.z + 0.5) - 1) indexes u_fs_htmluiSlots' text[4]: every
// non-constant index into the flattened block is bounded by a min() or clamp()
TEST(HtmlUIShaderTest, PrimTextSlotIsBoundedOnGles){
    ASSERT_TRUE(ShaderVariantCompiler::isAvailable()) << "this build has no shader library";
    ShaderData data;
    std::string error;
    std::string log;
    ASSERT_TRUE(ShaderVariantCompiler::compile(ShaderPool::getShaderKey(ShaderType::HTMLUI_PRIM, 0), ShaderBackend::GLES3, nullptr, data, &error, &log))
        << error << "\n" << log;
    const ShaderStage* fragment = findStage(data, ShaderStageType::FRAGMENT);
    ASSERT_NE(fragment, nullptr);
    const std::string& source = fragment->source;

    static const std::regex access("u_fs_htmluiSlots\\[([^\\]]+)\\]");
    static const std::regex constant("^\\s*[0-9]+\\s*$");
    int dynamic = 0;
    for (std::sregex_iterator it(source.begin(), source.end(), access), end; it != end; ++it){
        const std::string index = (*it)[1].str();
        if (std::regex_match(index, constant))
            continue;
        dynamic++;
        const std::string expanded = expandIndex(source, index, 4);
        EXPECT_TRUE(expanded.find("min(") != std::string::npos || expanded.find("clamp(") != std::string::npos)
            << "an unbounded index into u_fs_htmluiSlots: " << it->str() << " = " << expanded;
    }
    EXPECT_GT(dynamic, 0) << "no non-constant index into u_fs_htmluiSlots in the GLES3 source:\n" << source;
}

TEST(HtmlUIShaderTest, ShaderPoolNames){
    ShaderType type = ShaderType::MESH;
    ASSERT_TRUE(ShaderPool::parseShaderTypeToken("htmlui", type));
    EXPECT_EQ(type, ShaderType::HTMLUI);

    // the .sdat basenames and their way back to the key (editor CLI, missing-shader lists)
    EXPECT_EQ(ShaderPool::getShaderStr(ShaderType::HTMLUI, 0), "htmlui");
    EXPECT_EQ(ShaderPool::getShaderStr(ShaderType::HTMLUI, 1), "htmlui_Tex");
    ShaderKey key;
    ASSERT_TRUE(ShaderPool::parseShaderStr("htmlui_Tex", key));
    EXPECT_EQ(key, ShaderPool::getShaderKey(ShaderType::HTMLUI, 1));
    ASSERT_TRUE(ShaderPool::parseShaderSpec("htmlui:Tex", key));
    EXPECT_EQ(key, ShaderPool::getShaderKey(ShaderType::HTMLUI, 1));
    EXPECT_EQ(ShaderPool::getShaderTypeFromKey(key), ShaderType::HTMLUI);

}
