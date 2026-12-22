// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef TEXTMESH_H
#define TEXTMESH_H

#include "GameObject.h"
#include "texture/Material.h"
#include "localization/LocalizationArgs.h"
#include "util/TextAlignment.h"

namespace jasperengine{
    // component/TextComponent.h
    enum class TextAnchorHorizontal;
    enum class TextAnchorVertical;
    enum class TextFontSizeUnit;

    // Text Mesh (docs/specs/S107-text-mesh.md, Unity's TextMesh / TextMesh Pro 3D): text in the
    // world, a GameObject with a Text and no RectTransform. The typography has the Text's names
    // and meanings in text units; Pixels Per Unit turns them into metres (Font Size 20 is 0.2 m at 100).
    class JASPERENGINE_API TextMesh: public GameObject{

    public:
        TextMesh(Scene* scene);
        TextMesh(Scene* scene, Entity entity);
        virtual ~TextMesh();

        TextMesh(const TextMesh& rhs);
        TextMesh& operator=(const TextMesh& rhs);
        TextMesh(TextMesh&& rhs) noexcept;
        TextMesh& operator=(TextMesh&& rhs) noexcept;

        // the glyphs laid out now when the text, font, size or box changed since the last layout:
        // width, height and worldSize are final right after setText. False without a font to load
        bool updateLayout();
        // the laid-out box in text units (the fixed box where the Text fixes it), laid out first
        // when it is dirty
        unsigned int getWidth() const;
        unsigned int getHeight() const;
        // that box in metres (width and height over Pixels Per Unit), before the Transform's scale
        Vector2 getWorldSize() const;

        // text units per world unit (the World Space UI Document's Pixels Per Unit, default 100)
        void setPixelsPerUnit(float pixelsPerUnit);
        float getPixelsPerUnit() const;
        // the box in text units the text wraps, aligns, auto-sizes and clips in while fixedWidth /
        // fixedHeight are set
        void setBoxWidth(unsigned int width);
        unsigned int getBoxWidth() const;
        void setBoxHeight(unsigned int height);
        unsigned int getBoxHeight() const;
        // its place in the transparent queue among equal distances (-100..100): higher draws later
        void setSortPriority(int sortPriority);
        int getSortPriority() const;
        // the scene fog applies
        void setReceiveFog(bool receiveFog);
        bool isReceiveFog() const;

        // the Text's typography and renderer state (component/TextComponent.h, object/ui/Text.h)
        void setFixedSize(bool fixedSize);
        void setFixedWidth(bool fixedWidth);
        bool isFixedWidth() const;
        void setFixedHeight(bool fixedHeight);
        bool isFixedHeight() const;
        void setMaxTextSize(unsigned int maxTextSize);
        unsigned int getMaxTextSize() const;

        void setText(const std::string& text);
        std::string getText() const;

        void setLocalized(const std::string& key, const LocalizationArgs& args = {});
        void setLocalizationKey(const std::string& key);
        std::string getLocalizationKey() const;

        void setFont(const std::string& font);
        void setFont(unsigned int index, const std::string& font);
        std::string getFont() const;
        std::string getFont(unsigned int index) const;

        void setFontSize(unsigned int fontSize);
        unsigned int getFontSize() const;

        void setMultiline(bool multiline);
        bool getMultiline() const;

        void setColor(Vector4 color);
        void setColor(const float red, const float green, const float blue, const float alpha);
        void setColor(const float red, const float green, const float blue);
        void setAlpha(const float alpha);
        Vector4 getColor() const;
        float getAlpha() const;

        float getAscent() const;
        float getDescent() const;
        float getLineGap() const;
        int getLineHeight() const;
        unsigned int getNumChars() const;
        Vector2 getCharPosition(unsigned int index) const;
        float getCharWidth(uint32_t codepoint) const;

        void setAnchorHorizontal(TextAnchorHorizontal alignment);
        TextAnchorHorizontal getAnchorHorizontal() const;
        void setAnchorVertical(TextAnchorVertical alignment);
        TextAnchorVertical getAnchorVertical() const;
        void setFontSizeUnit(TextFontSizeUnit unit);
        TextFontSizeUnit getFontSizeUnit() const;

        void setHorizontalAlignment(TextHorizontalAlignment alignment);
        TextHorizontalAlignment getHorizontalAlignment() const;
        void setVerticalAlignment(TextVerticalAlignment alignment);
        TextVerticalAlignment getVerticalAlignment() const;
        void setAutoSize(bool autoSize);
        bool isAutoSize() const;
        void setFontSizeMin(unsigned int size);
        unsigned int getFontSizeMin() const;
        void setFontSizeMax(unsigned int size);
        unsigned int getFontSizeMax() const;

        void setOutlineWidth(float outlineWidth);
        float getOutlineWidth() const;
        void setOutlineColor(Vector4 color);
        Vector4 getOutlineColor() const;
        void setShadowEnabled(bool shadowEnabled);
        bool isShadowEnabled() const;
        void setShadowColor(Vector4 color);
        Vector4 getShadowColor() const;
        void setShadowOffset(Vector2 offset);
        Vector2 getShadowOffset() const;
        void setShadowSoftness(float softness);
        float getShadowSoftness() const;
        void setShadowDilate(float dilate);
        float getShadowDilate() const;

        void setOutlineNeighbors(int neighbors);
        int getOutlineNeighbors() const;
        int getPixelScale() const;
        unsigned int getEffectiveFontSize() const;
        void setVisibleCharacters(int visibleCharacters);
        int getVisibleCharacters() const;

        // the glyph box in local metres, and in the world (as drawn the last frame)
        AABB getAABB() const;
        AABB getWorldAABB() const;

        void setCustomShader(const std::string& path);
        std::string getCustomShader() const;

        void setShaderUniform(const std::string& name, const Vector4& value);
        void setShaderUniform(const std::string& name, const Vector3& value);
        void setShaderUniform(const std::string& name, const Vector2& value);
        void setShaderUniform(const std::string& name, float value);
        Vector4 getShaderUniform(const std::string& name) const;
        bool removeShaderUniform(const std::string& name);

        Vector4 getShaderParam(const std::string& name) const;
        bool setShaderGlobalBinding(const std::string& member, const std::string& global);
        std::string getShaderGlobalBinding(const std::string& member) const;
        void setShaderTexture(const std::string& name, const std::string& path);
        std::string getShaderTexture(const std::string& name) const;
        void setShaderFeature(const std::string& define, bool enabled);
        bool isShaderFeatureEnabled(const std::string& define) const;
        // AUTO keeps the Text Mesh's state: alpha blending, depth writes off
        void setBlendMode(MaterialBlendMode blendMode);
        MaterialBlendMode getBlendMode() const;
        void setDepthWrite(MaterialDepthWrite depthWrite);
        MaterialDepthWrite getDepthWrite() const;
        void setStencil(const MaterialStencil& stencil);
        MaterialStencil getStencil() const;
        void setColorWrite(int colorWrite);
        int getColorWrite() const;
    };
}

#endif //TEXTMESH_H
