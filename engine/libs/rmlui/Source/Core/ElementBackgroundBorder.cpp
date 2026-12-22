#include "ElementBackgroundBorder.h"
#include "../../Include/RmlUi/Core/Box.h"
#include "../../Include/RmlUi/Core/ComputedValues.h"
#include "../../Include/RmlUi/Core/Context.h"
#include "../../Include/RmlUi/Core/DecorationTypes.h"
#include "../../Include/RmlUi/Core/Element.h"
#include "../../Include/RmlUi/Core/ElementDocument.h"
#include "../../Include/RmlUi/Core/MeshUtilities.h"
#include "../../Include/RmlUi/Core/Profiling.h"
#include "../../Include/RmlUi/Core/RenderManager.h"
#include "BoxShadowCache.h"
#include "ElementStyle.h"
#include "ElementBackgroundLayers.h"
#include "GeometryBackgroundBorder.h"
#include "GeometryBorderStyles.h"
#include "GeometryBoxShadow.h"
#include "TransformState.h"
#include <cmath>

namespace Rml {

ElementBackgroundBorder::ElementBackgroundBorder() {}

ElementBackgroundBorder::~ElementBackgroundBorder() {}

// The canvas background (CSS Backgrounds 3, 2.11.2): the document's background, or when it has none the background of its
// first child named as the document's body.
static bool HasOwnBackground(Element* element)
{
	const ComputedValues& computed = element->GetComputedValues();
	return computed.background_color().alpha > 0 || computed.has_background_image();
}

static Element* GetCanvasSource(ElementDocument* document)
{
	if (!document || !document->HasCanvasBackground())
		return nullptr;
	if (HasOwnBackground(document))
		return document;
	const String& body_tag = document->GetCanvasBodyTag();
	if (body_tag.empty())
		return nullptr;
	for (int i = 0; i < document->GetNumChildren(); i++)
	{
		Element* child = document->GetChild(i);
		if (child->GetTagName() == body_tag)
			return HasOwnBackground(child) ? child : nullptr;
	}
	return nullptr;
}

void ElementBackgroundBorder::RenderCanvas(Element* document_element)
{
	ElementDocument* document = rmlui_dynamic_cast<ElementDocument*>(document_element);
	Element* source = GetCanvasSource(document);
	Context* context = document_element->GetContext();
	RenderManager* render_manager = document_element->GetRenderManager();
	if (!source || !context || !render_manager)
		return;

	const Vector2f canvas_size(context->GetDimensions());
	const ComputedValues& computed = source->GetComputedValues();

	// Generated again when the source, its background or the canvas changes.
	String signature = CreateString("%p %g %g ", (void*)source, canvas_size.x, canvas_size.y);
	{
		const Colourb c = computed.background_color();
		signature += CreateString("%d,%d,%d,%d %g ", c.red, c.green, c.blue, c.alpha, source->GetDrawOpacity());
	}
	for (PropertyId id : {PropertyId::BackgroundImage, PropertyId::BackgroundPositionX, PropertyId::BackgroundPositionY, PropertyId::BackgroundSize,
			 PropertyId::BackgroundRepeat, PropertyId::BackgroundOrigin, PropertyId::BackgroundClip, PropertyId::BackgroundAttachment})
	{
		if (const Property* property = source->GetProperty(id))
			signature += property->ToString() + ";";
	}
	if (signature != canvas_signature)
	{
		canvas_signature = signature;
		Mesh mesh;
		MeshUtilities::GenerateQuad(mesh, Vector2f(0.f), canvas_size, computed.background_color().ToPremultiplied(source->GetDrawOpacity()));
		canvas_colour = render_manager->MakeGeometry(std::move(mesh));
		if (canvas_layers)
			canvas_layers->Dirty();
	}

	// Over the whole context: the colour, then the layers, sized and positioned in the document's boxes.
	canvas_colour.Render(Vector2f(0.f));
	if (computed.has_background_image())
	{
		if (!canvas_layers)
			canvas_layers = MakeUnique<ElementBackgroundLayers>(ElementBackgroundLayers::Kind::Background);
		const Rectanglef canvas = Rectanglef::FromPositionSize(-source->GetAbsoluteOffset(BoxArea::Border), canvas_size);
		canvas_layers->Render(source, &canvas, document_element);
	}
}

// The size of a device pixel in the element's units: the context's pixel size (SetGeometryPixelSize) over the scale the
// element's transform draws it with, in steps of a fourth of an octave so that an animated scale generates the geometry a
// few times only.
float ElementBackgroundBorder::GetFeatherUnit(Element* element)
{
	const float pixel_size = GetGeometryPixelSize();
	const TransformState* transform_state = element->GetTransformState();
	const Matrix4f* transform = (transform_state ? transform_state->GetTransform() : nullptr);
	if (!transform)
		return pixel_size;
	const Matrix4f& m = *transform;
	const float determinant = Math::Absolute(m[0][0] * m[1][1] - m[0][1] * m[1][0]);
	const float w = Math::Absolute(m[3][3]);
	if (determinant < 1e-8f || w < 1e-8f)
		return pixel_size;
	const float scale = Math::SquareRoot(determinant) / w;
	if (Math::Absolute(scale - 1.f) < 0.05f)
		return pixel_size;
	const float step = Math::Round(4.f * std::log2(scale)) / 4.f;
	return pixel_size * Math::Clamp(std::pow(2.f, -step), 1.f / 16.f, 16.f);
}

void ElementBackgroundBorder::Render(Element* element)
{
	// The canvas background, below everything of the document (and the body's, when it is the canvas's).
	ElementDocument* owner = element->GetOwnerDocument();
	const bool on_canvas = (owner && owner->HasCanvasBackground() && GetCanvasSource(owner) == element);
	if (on_canvas != background_on_canvas)
	{
		background_on_canvas = on_canvas;
		background_dirty = true;
	}
	if (owner == element && owner->HasCanvasBackground())
		RenderCanvas(element);

	const float new_feather_unit = GetFeatherUnit(element);
	if (new_feather_unit != feather_unit)
	{
		feather_unit = new_feather_unit;
		background_dirty = true;
		// The image layers' rounded clips are feathered too (fork, P4-G7: they kept the pixel size they were made at).
		if (layers)
			layers->Dirty();
	}

	if (background_dirty || border_dirty)
	{
		for (auto& background : backgrounds)
		{
			if (background.first != BackgroundType::BackgroundBorder && background.first != BackgroundType::BorderAbove &&
				background.first != BackgroundType::Outline)
				background.second.geometry.Release();
		}
		// The outline follows the border box and its radii.
		outline_dirty = true;

		GenerateGeometry(element);

		background_dirty = false;
		border_dirty = false;
	}
	else if ((element->GetComputedValues().has_decorator() || (element->GetComputedValues().has_background_image() && !background_on_canvas)) !=
		border_above_decorators)
	{
		// decorators came or went: the border moves above or below them (the clip geometries stay valid)
		GenerateGeometry(element);
	}

	if (Background* shadow = GetBackground(BackgroundType::BoxShadowAndBackgroundBorder))
	{
		const Vector2f offset = element->GetAbsoluteOffset(BoxArea::Border);
		shadow->box_shadow_and_background_border->geometry.Render(offset, shadow->box_shadow_and_background_border->texture);
	}
	else if (Background* background = GetBackground(BackgroundType::BackgroundBorder))
	{
		const Vector2f offset = element->GetAbsoluteOffset(BoxArea::Border);
		if (RenderManager* render_manager = element->GetRenderManager())
			RenderBackground(*render_manager, *background, offset);
	}

	// The background layers, between the colour and the border (CSS paints them so; the border is drawn by RenderBorder).
	if (element->GetComputedValues().has_background_image() && !background_on_canvas)
	{
		if (!layers)
			layers = MakeUnique<ElementBackgroundLayers>(ElementBackgroundLayers::Kind::Background);
		layers->Render(element);
	}
	else if (layers)
	{
		layers.reset();
	}
}

void ElementBackgroundBorder::RenderBorder(Element* element)
{
	if (Background* inset = GetBackground(BackgroundType::BoxShadowInset))
	{
		const Vector2f offset = element->GetAbsoluteOffset(BoxArea::Border);
		if (inset->box_shadow_and_background_border)
			inset->box_shadow_and_background_border->geometry.Render(offset, inset->box_shadow_and_background_border->texture);
		else if (RenderManager* render_manager = element->GetRenderManager())
			RenderBackground(*render_manager, *inset, offset);
	}
	if (Background* border = GetBackground(BackgroundType::BorderAbove))
	{
		if (RenderManager* render_manager = element->GetRenderManager())
			RenderBackground(*render_manager, *border, element->GetAbsoluteOffset(BoxArea::Border));
	}
}

void ElementBackgroundBorder::RenderOutline(Element* element)
{
	if (outline_dirty || background_dirty || border_dirty)
	{
		GenerateOutline(element);
		outline_dirty = false;
	}
	if (Background* outline = GetBackground(BackgroundType::Outline))
	{
		if (RenderManager* render_manager = element->GetRenderManager())
			RenderBackground(*render_manager, *outline, element->GetAbsoluteOffset(BoxArea::Border));
	}
}

void ElementBackgroundBorder::RenderBackground(RenderManager& render_manager, const Background& background, Vector2f offset)
{
	if (!background.primitives.empty())
		render_manager.RenderPrimitives(background.primitives, offset);
	else if (background.geometry)
		background.geometry.Render(offset);
}

// The outer edge of a render box (its border box) and the fill area MeshUtilities::GenerateBackground draws, with their
// radii (the inner ones square where they vanish).
static void GetBoxShapes(const RenderBox& box, Rectanglef& border_rect, CornerSizes2& border_radii, Rectanglef& fill_rect,
	CornerSizes2& fill_radii)
{
	const BorderMetrics metrics =
		GeometryBackgroundBorder::ComputeBorderMetrics(box.GetBorderOffset(), box.GetBorderWidths(), box.GetFillSize(), box.GetBorderRadius());
	border_rect = Rectanglef::FromCorners(metrics.positions_outer[0], metrics.positions_outer[2]);
	fill_rect = Rectanglef::FromCorners(metrics.positions_inner[0], metrics.positions_inner[2]);
	for (int corner = 0; corner < 4; corner++)
	{
		border_radii[corner] = metrics.outer_radii[corner];
		const Vector2f inner = metrics.inner_radii[corner];
		fill_radii[corner] = (inner.x > 0.f && inner.y > 0.f) ? inner : Vector2f(0.f);
	}
}

const char* ElementBackgroundBorder::GetPrimitiveObstacle(Element* element, const Array<ColourbPremultiplied, 4>& border_colors, float opacity,
	bool has_box_shadow)
{
	if (ElementBackgroundLayers::GetColourClip(element) != BoxArea::Border)
		return "background-clip";
	// the shadows' texture is drawn with the opacity as one image, overlapping primitives would each take it
	if (has_box_shadow && opacity < 1.f)
		return "box-shadow under opacity";
	for (int i = 0; i < element->GetNumBoxes(); i++)
	{
		const RenderBox box = element->GetRenderBox(BoxArea::Padding, i);
		const Vector2f gap = box.GetBorderTopGap();
		if (gap.y > gap.x)
			return "border gap";
		const EdgeSizes widths = box.GetBorderWidths();
		const BorderStyles styles = box.GetBorderStyles();
		for (int side = 0; side < 4; side++)
		{
			if (widths[side] > 0.f && border_colors[side].alpha > 0 && Style::IsBorderStylePainted(styles[side]) &&
				styles[side] != Style::BorderStyle::Solid)
				return "border-style";
		}
		// a curve between sides of different colours is split the way Chromium does (GeometryBorderStyles)
		const BorderMetrics metrics =
			GeometryBackgroundBorder::ComputeBorderMetrics(box.GetBorderOffset(), widths, box.GetFillSize(), box.GetBorderRadius());
		for (int corner = 0; corner < 4; corner++)
		{
			const int edge0 = (corner + 3) % 4, edge1 = corner;
			const Vector2f radius = metrics.outer_radii[corner];
			if (radius.x > 0.f && radius.y > 0.f && border_colors[edge0] != border_colors[edge1] && (widths[edge0] > 0.f || widths[edge1] > 0.f))
				return "border colours on a curve";
			// a border round a curve of under 3 px: Chromium paints the few pixels of such a corner (form
			// controls' 2 px) as the meshes' polygon does, less than its exact coverage (S16-F1)
			const bool bordered = (widths[edge0] > 0.f && border_colors[edge0].alpha > 0) || (widths[edge1] > 0.f && border_colors[edge1].alpha > 0);
			if (bordered && radius.x > 0.f && radius.y > 0.f && (radius.x < 3.f || radius.y < 3.f))
				return "small radius under a border";
		}
	}
	return nullptr;
}

bool ElementBackgroundBorder::ImagesPaintWithoutLayers(Element* element)
{
	if (!element->GetComputedValues().has_background_image() || background_on_canvas)
		return true;
	if (!layers)
		layers = MakeUnique<ElementBackgroundLayers>(ElementBackgroundLayers::Kind::Background);
	return layers->PaintsWithoutLayers(element);
}

bool ElementBackgroundBorder::IsGroupBox(Element* element)
{
	const ComputedValues& computed = element->GetComputedValues();
	RenderManager* render_manager = element->GetRenderManager();
	if (!render_manager || !render_manager->SupportsPrimitives() || computed.background_color().alpha == 0 || computed.has_box_shadow() ||
		computed.has_decorator() || computed.has_background_image())
		return false;
	const auto visible = [](float width, Colourb color) { return width > 0.f && color.alpha > 0; };
	if (!visible(computed.border_top_width(), computed.border_top_color()) && !visible(computed.border_right_width(), computed.border_right_color()) &&
		!visible(computed.border_bottom_width(), computed.border_bottom_color()) && !visible(computed.border_left_width(), computed.border_left_color()))
		return false;
	const Array<ColourbPremultiplied, 4> border_colors = {computed.border_top_color().ToPremultiplied(),
		computed.border_right_color().ToPremultiplied(), computed.border_bottom_color().ToPremultiplied(),
		computed.border_left_color().ToPremultiplied()};
	return GetPrimitiveObstacle(element, border_colors, 1.f, false) == nullptr;
}

// The radii of a box's corners at 'distance' outside of it (inside if negative), as the radii of a box shadow's spread:
// a square corner stays square, small radii grow by less than the distance (CSS Backgrounds 3, 6.1.1).
static CornerSizes2 OutsetRadii(CornerSizes2 radii, float distance)
{
	for (Vector2f& corner : radii)
	{
		if (corner.x <= 0.f || corner.y <= 0.f)
		{
			corner = Vector2f(0.f);
			continue;
		}
		for (int axis = 0; axis < 2; axis++)
		{
			float& radius = corner[axis];
			float factor = 1.f;
			if (distance > 0.f && radius < distance)
			{
				const float ratio_minus_one = (radius / distance) - 1.f;
				factor = 1.f + ratio_minus_one * ratio_minus_one * ratio_minus_one;
			}
			radius = Math::Max(radius + factor * distance, 0.f);
		}
	}
	return radii;
}

void ElementBackgroundBorder::GenerateOutline(Element* element)
{
	RenderManager* render_manager = element->GetRenderManager();
	const ComputedValues& computed = element->GetComputedValues();
	const Style::BorderStyle style = computed.outline_style();
	if (!render_manager || style == Style::BorderStyle::None || style == Style::BorderStyle::Hidden)
	{
		EraseBackground(BackgroundType::Outline);
		return;
	}

	const float opacity = element->GetDrawOpacity();
	const ColourbPremultiplied color = computed.outline_color().ToPremultiplied(opacity);
	const ColourbPremultiplied transparent(0, 0);
	const bool is_auto = (style == Style::BorderStyle::Auto);

	// Whole pixels, as browsers snap them.
	const float width = computed.outline_width();
	float offset = float(int(computed.outline_offset()));
	if (!is_auto && width <= 0.f)
	{
		EraseBackground(BackgroundType::Outline);
		return;
	}

	Background& outline = GetOrCreateBackground(BackgroundType::Outline);
	Geometry& geometry = outline.geometry;
	Mesh mesh = geometry.Release(Geometry::ReleaseMode::ClearMesh);
	outline.primitives.clear();
	// Fork (S16-F1): solid rings (and the focus ring) as primitives
	const bool primitives = render_manager->SupportsPrimitives() && (style == Style::BorderStyle::Solid || is_auto);

	// A ring of 'ring_width' whose inner edge lies 'distance' outside of the border box (inside when negative).
	auto add_ring = [&](const RenderBox& border_box, float distance, float ring_width, ColourbPremultiplied ring_color,
						Style::BorderStyle ring_style, float min_outer_radius) {
		const Vector2f size = border_box.GetFillSize();
		// A negative offset shrinks the ring to a line or a point in the middle of the box at most.
		distance = Math::Max(distance, -0.5f * Math::Min(size.x, size.y));
		CornerSizes2 radii = OutsetRadii(border_box.GetBorderRadius(), distance + ring_width);
		for (Vector2f& radius : radii)
		{
			if (radius.x < min_outer_radius || radius.y < min_outer_radius)
				radius = Vector2f(min_outer_radius);
		}
		RenderBox ring(size + Vector2f(2.f * distance), border_box.GetBorderOffset() - Vector2f(distance + ring_width),
			EdgeSizes{ring_width, ring_width, ring_width, ring_width}, radii);
		GeometryBackgroundBorder::ScaleRadiiToFit(radii, ring.GetFillSize() + Vector2f(2.f * ring_width));
		ring.SetBorderRadius(radii);
		if (primitives)
		{
			BoxPrimitive primitive;
			primitive.border_box = Rectanglef::FromPositionSize(ring.GetBorderOffset(), ring.GetFillSize() + Vector2f(2.f * ring_width));
			primitive.radii = radii;
			primitive.border_widths = Vector4f(ring_width);
			primitive.fill = transparent;
			primitive.border_colors = {ring_color, ring_color, ring_color, ring_color};
			if (ring_color.alpha > 0 && ring_width > 0.f)
				outline.primitives.push_back(primitive);
			return;
		}
		ring.SetBorderStyles({ring_style, ring_style, ring_style, ring_style});
		// Chromium's outlines are dotted with square dots at every width.
		ring.SetSquareDots(true);
		const ColourbPremultiplied colors[4] = {ring_color, ring_color, ring_color, ring_color};
		MeshUtilities::GenerateBackgroundBorder(mesh, ring, transparent, colors, feather_unit);
	};

	for (int i = 0; i < element->GetNumBoxes(); i++)
	{
		const RenderBox border_box = element->GetRenderBox(BoxArea::Border, i);
		if (is_auto)
		{
			// The focus ring as Chromium 153 draws it (measured, fixture p3/paint/outline-auto): a ring of 2px in the
			// outline colour whatever the outline's width, centred on the border edge moved out by the offset (one pixel
			// further in when the element has a border), and a white ring of 1px around it; square corners are rounded by
			// the ring's width.
			const EdgeSizes border_widths = element->GetRenderBox(BoxArea::Padding, i).GetBorderWidths();
			const bool has_border = (border_widths[0] > 0.f || border_widths[1] > 0.f || border_widths[2] > 0.f || border_widths[3] > 0.f);
			const float centre = offset - (has_border ? 1.f : 0.f);
			add_ring(border_box, centre + 1.f, 1.f, ColourbPremultiplied(255, 255).ToNonPremultiplied().ToPremultiplied(opacity),
				Style::BorderStyle::Solid, 4.f);
			add_ring(border_box, centre - 1.f, 2.f, color, Style::BorderStyle::Solid, 3.f);
		}
		else
		{
			add_ring(border_box, offset, width, color, style, 0.f);
		}
	}

	if (!primitives)
		geometry = render_manager->MakeGeometry(std::move(mesh));
}

void ElementBackgroundBorder::DirtyOutline()
{
	outline_dirty = true;
}

void ElementBackgroundBorder::DirtyBackground()
{
	background_dirty = true;
	if (layers)
		layers->Dirty();
	canvas_signature.clear();
}

void ElementBackgroundBorder::DirtyBorder()
{
	border_dirty = true;
}

Geometry* ElementBackgroundBorder::GetClipGeometry(Element* element, BoxArea clip_area)
{
	BackgroundType type = {};
	switch (clip_area)
	{
	case Rml::BoxArea::Border: type = BackgroundType::ClipBorder; break;
	case Rml::BoxArea::Padding: type = BackgroundType::ClipPadding; break;
	case Rml::BoxArea::Content: type = BackgroundType::ClipContent; break;
	default: RMLUI_ERROR; return nullptr;
	}

	RenderManager* render_manager = element->GetRenderManager();
	Background& background = GetOrCreateBackground(type);
	Geometry& geometry = background.geometry;
	if (render_manager && !geometry)
	{
		Mesh mesh = geometry.Release(Geometry::ReleaseMode::ClearMesh);
		MeshUtilities::GenerateBackground(mesh, element->GetRenderBox(clip_area, 0, false), ColourbPremultiplied(255));
		geometry = render_manager->MakeGeometry(std::move(mesh));
		// Fork (#1079): the kept shape was the released geometry's. Every caller asks for the geometry before the shape, so
		// GetClipShape never saw it released and kept the box the shape was first made for (a grown box clipped at its old edge).
		background.clip_shape_valid = false;
	}

	return &geometry;
}

ClipShape ElementBackgroundBorder::GetClipShape(Element* element, BoxArea clip_area)
{
	BackgroundType type = {};
	switch (clip_area)
	{
	case Rml::BoxArea::Border: type = BackgroundType::ClipBorder; break;
	case Rml::BoxArea::Padding: type = BackgroundType::ClipPadding; break;
	case Rml::BoxArea::Content: type = BackgroundType::ClipContent; break;
	default: return ComputeClipShape(element, clip_area);
	}
	Background& background = GetOrCreateBackground(type);
	if (!background.clip_shape_valid || !background.geometry)
	{
		background.clip_shape = ComputeClipShape(element, clip_area);
		// (valid while the clip geometry is: both go when the box changes)
		background.clip_shape_valid = (bool)background.geometry;
	}
	return background.clip_shape;
}

ClipShape ElementBackgroundBorder::ComputeClipShape(Element* element, BoxArea clip_area)
{
	// The fill area of the render box with its inner curves, as MeshUtilities::GenerateBackground draws it.
	const RenderBox box = element->GetRenderBox(clip_area, 0, false);
	const BorderMetrics metrics =
		GeometryBackgroundBorder::ComputeBorderMetrics(box.GetBorderOffset(), box.GetBorderWidths(), box.GetFillSize(), box.GetBorderRadius());
	ClipShape shape;
	shape.rect = Rectanglef::FromCorners(metrics.positions_inner[0], metrics.positions_inner[2]);
	for (int corner = 0; corner < 4; corner++)
	{
		const Vector2f radius = metrics.inner_radii[corner];
		shape.radii[corner] = (radius.x > 0.f && radius.y > 0.f) ? radius : Vector2f(0.f);
	}
	return shape;
}

ElementBackgroundBorder::Background* ElementBackgroundBorder::GetBackground(BackgroundType type)
{
	auto it = backgrounds.find(type);
	if (it != backgrounds.end())
		return &it->second;
	return nullptr;
}

ElementBackgroundBorder::Background& ElementBackgroundBorder::GetOrCreateBackground(BackgroundType type)
{
	auto it = backgrounds.find(type);
	if (it != backgrounds.end())
		return it->second;

	Background& background = backgrounds[type];
	return background;
}

void ElementBackgroundBorder::EraseBackground(BackgroundType type)
{
	backgrounds.erase(type);
}

void ElementBackgroundBorder::GenerateGeometry(Element* element)
{
	RMLUI_ZoneScoped;
	RenderManager* render_manager = element->GetRenderManager();
	if (!render_manager)
		return;

	const ComputedValues& computed = element->GetComputedValues();
	const bool has_box_shadow = computed.has_box_shadow();
	bool has_inset_shadow = false, has_outer_shadow = false;
	if (has_box_shadow)
	{
		if (const Property* property = element->GetStyle()->GetLocalPropertyWithResolvedVariables(PropertyId::BoxShadow))
		{
			if (property->value.GetType() == Variant::BOXSHADOWLIST)
			{
				for (const BoxShadow& shadow : property->value.GetReference<BoxShadowList>())
					(shadow.inset ? has_inset_shadow : has_outer_shadow) = true;
			}
		}
	}

	const float opacity = element->GetDrawOpacity();
	// (The canvas draws the background of its source.)
	ColourbPremultiplied background_color =
		background_on_canvas ? ColourbPremultiplied(0, 0) : computed.background_color().ToPremultiplied(opacity);
	Array<ColourbPremultiplied, 4> border_colors = {
		computed.border_top_color().ToPremultiplied(opacity),
		computed.border_right_color().ToPremultiplied(opacity),
		computed.border_bottom_color().ToPremultiplied(opacity),
		computed.border_left_color().ToPremultiplied(opacity),
	};

	// CSS paints the background color, then the background images, then the border: with decorators (the images) the
	// border is drawn separately, after them (RenderBorder).
	const bool border_above = computed.has_decorator() || (computed.has_background_image() && !background_on_canvas);
	border_above_decorators = border_above;

	// Fork (S16-F1): solid backgrounds, borders and box shadows as primitives when the render interface draws them
	const char* obstacle = render_manager->SupportsPrimitives() ? GetPrimitiveObstacle(element, border_colors, opacity, has_box_shadow) : "";
	// the shadows' lengths and colours resolved as for their texture
	BoxShadowList shadows;
	if (!obstacle && has_box_shadow)
	{
		shadows = GeometryBoxShadow::Resolve(element, background_color, border_colors, opacity).shadow_list;
		for (const BoxShadow& shadow : shadows)
		{
			if (shadow.blur_radius.number > GeometryBoxShadow::primitive_blur_limit)
				obstacle = "box-shadow blur";
		}
	}
	// Fork (S16, culling): the reach of the outer shadows past the border box (a Gaussian's 3 sigma is 1.5 blur radii), and a
	// pixel of antialiased edge
	ink_reach = 1.f;
	if (has_box_shadow)
	{
		const BoxShadowList& resolved =
			(obstacle || shadows.empty()) ? GeometryBoxShadow::Resolve(element, background_color, border_colors, opacity).shadow_list : shadows;
		for (const BoxShadow& shadow : resolved)
		{
			if (shadow.inset)
				continue;
			const float offset = Math::Max(Math::Absolute(shadow.offset_x.number), Math::Absolute(shadow.offset_y.number));
			ink_reach = Math::Max(ink_reach, offset + Math::Max(shadow.spread_distance.number, 0.f) + 1.5f * shadow.blur_radius.number + 2.f);
		}
	}
	painted_as_primitives = (obstacle == nullptr);
	paint_reason = painted_as_primitives ? "" : obstacle;
	if (painted_as_primitives)
	{
		EraseBackground(BackgroundType::BoxShadowAndBackgroundBorder);
		Background& background = GetOrCreateBackground(BackgroundType::BackgroundBorder);
		background.geometry.Release();
		background.primitives.clear();
		Vector<BoxPrimitive>* border_primitives = &background.primitives;
		if (border_above)
		{
			Background& border = GetOrCreateBackground(BackgroundType::BorderAbove);
			border.geometry.Release();
			border.primitives.clear();
			border_primitives = &border.primitives;
		}
		else
		{
			EraseBackground(BackgroundType::BorderAbove);
		}

		// the inset shadows above the background images and decorators, below the border
		Vector<BoxPrimitive>* inset_primitives = &background.primitives;
		EraseBackground(BackgroundType::BoxShadowInset);
		if (border_above && has_inset_shadow)
		{
			Background& inset = GetOrCreateBackground(BackgroundType::BoxShadowInset);
			inset_primitives = &inset.primitives;
		}

		const int num_boxes = element->GetNumBoxes();
		const ColourbPremultiplied transparent(0, 0);
		auto add_shadows = [&](bool inset) {
			// the first shadow is painted on top: the last one first
			for (int s = (int)shadows.size() - 1; s >= 0; s--)
			{
				const BoxShadow& shadow = shadows[s];
				if (shadow.inset != inset || shadow.color.alpha == 0)
					continue;
				const Vector2f offset(shadow.offset_x.number, shadow.offset_y.number);
				for (int i = 0; i < num_boxes; i++)
				{
					// the shape as the texture draws it: the fill area of the spread box (the padding box's own radii when inset)
					const RenderBox box = element->GetRenderBox(inset ? BoxArea::Padding : BoxArea::Border, i);
					Rectanglef unused_rect, shape_rect, clip_rect;
					CornerSizes2 unused_radii, shape_radii, clip_radii;
					GetBoxShapes(GeometryBoxShadow::SpreadBox(box, shadow.spread_distance.number, inset), unused_rect, unused_radii, shape_rect,
						shape_radii);
					GetBoxShapes(box, unused_rect, unused_radii, clip_rect, clip_radii);
					BoxPrimitive primitive;
					primitive.kind = inset ? BoxPrimitive::Kind::ShadowInset : BoxPrimitive::Kind::ShadowOuter;
					primitive.border_box = shape_rect.Translate(offset);
					primitive.radii = shape_radii;
					primitive.fill = shadow.color;
					primitive.sigma = 0.5f * Math::Max(shadow.blur_radius.number, 0.f);
					primitive.clip_box = clip_rect;
					primitive.clip_radii = clip_radii;
					(inset ? inset_primitives : &background.primitives)->push_back(primitive);
				}
			}
		};

		add_shadows(false);
		// Fork (#273): an opacity leaf's box that paints both its fill and its border (Element::UpdateOpacityLeaf) is the
		// box of opacity 1 with the opacity over both, as the layer it replaces: the colours multiplied by it would differ
		// where the fill runs under the border's inner edge (and under a translucent border)
		ColourbPremultiplied box_fill = background_color;
		Array<ColourbPremultiplied, 4> box_border_colors = border_colors;
		float box_opacity = 1.f;
		if (opacity < 1.f && !border_above && background_color.alpha > 0 && IsGroupBox(element))
		{
			box_fill = computed.background_color().ToPremultiplied();
			box_border_colors = {computed.border_top_color().ToPremultiplied(), computed.border_right_color().ToPremultiplied(),
				computed.border_bottom_color().ToPremultiplied(), computed.border_left_color().ToPremultiplied()};
			box_opacity = opacity;
		}
		for (int i = 0; i < num_boxes; i++)
		{
			const RenderBox padding_box = element->GetRenderBox(BoxArea::Padding, i);
			Rectanglef border_rect, padding_rect;
			CornerSizes2 border_radii, padding_radii;
			GetBoxShapes(padding_box, border_rect, border_radii, padding_rect, padding_radii);
			const EdgeSizes widths = padding_box.GetBorderWidths();
			BoxPrimitive box;
			box.border_box = border_rect;
			box.radii = border_radii;
			box.fill = box_fill;
			box.opacity = box_opacity;
			// the fill stops a pixel inside opaque solid borders, as the mesh path's (GeometryBorderStyles::BackgroundRenderBox)
			const EdgeSizes insets =
				GeometryBorderStyles::BackgroundRenderBox(element->GetRenderBox(BoxArea::Border, i), padding_box, box_border_colors.data()).GetBorderWidths();
			box.fill_insets = Vector4f(insets[0], insets[1], insets[2], insets[3]);
			// the sides that paint: the others are no border at all
			BoxPrimitive border = box;
			border.fill = transparent;
			bool has_border = false;
			for (int side = 0; side < 4; side++)
			{
				const bool painted = widths[side] > 0.f && box_border_colors[side].alpha > 0;
				border.border_widths[side] = widths[side];
				border.border_colors[side] = painted ? box_border_colors[side] : transparent;
				has_border |= painted;
			}
			if (!border_above && has_border)
			{
				box.border_widths = border.border_widths;
				box.border_colors = border.border_colors;
			}
			if (box.fill.alpha > 0 || (!border_above && has_border))
				background.primitives.push_back(box);
			if (border_above && has_border)
				border_primitives->push_back(border);
		}
		add_shadows(true);
		return;
	}
	if (border_above)
	{
		Background& border = GetOrCreateBackground(BackgroundType::BorderAbove);
		border.primitives.clear();
		Geometry& border_geometry = border.geometry;
		Mesh border_mesh = border_geometry.Release(Geometry::ReleaseMode::ClearMesh);
		for (int i = 0; i < element->GetNumBoxes(); i++)
			MeshUtilities::GenerateBackgroundBorder(border_mesh, element->GetRenderBox(BoxArea::Padding, i), ColourbPremultiplied(0, 0),
				border_colors.data(), feather_unit);
		border_geometry = render_manager->MakeGeometry(std::move(border_mesh));
	}
	else
	{
		EraseBackground(BackgroundType::BorderAbove);
	}

	// With images or decorators the inset shadows have a texture of their own, drawn above them (RenderBorder).
	const bool split_inset = border_above && has_inset_shadow;
	if (split_inset)
		GetOrCreateBackground(BackgroundType::BoxShadowInset).box_shadow_and_background_border =
			BoxShadowCache::GetHandle(element, computed, false, BoxShadowPart::Inset);
	else
		EraseBackground(BackgroundType::BoxShadowInset);

	if (has_box_shadow && (!split_inset || has_outer_shadow))
	{
		// The box shadow geometry also includes the element's background and border, thus we can skip the normal background generation.
		EraseBackground(BackgroundType::BackgroundBorder);
		Background& shadow_background = GetOrCreateBackground(BackgroundType::BoxShadowAndBackgroundBorder);
		shadow_background.box_shadow_and_background_border =
			BoxShadowCache::GetHandle(element, computed, !border_above, split_inset ? BoxShadowPart::Outer : BoxShadowPart::All);
		return;
	}

	EraseBackground(BackgroundType::BoxShadowAndBackgroundBorder);

	const ColourbPremultiplied transparent(0, 0);
	const Array<ColourbPremultiplied, 4> no_border = {transparent, transparent, transparent, transparent};
	Background& background = GetOrCreateBackground(BackgroundType::BackgroundBorder);
	background.primitives.clear();
	Geometry& geometry = background.geometry;
	Mesh mesh = geometry.Release(Geometry::ReleaseMode::ClearMesh);

	// The background colour covers the clip box of the bottom layer (CSS Backgrounds 3, 2.10), the border box by default,
	// under the border.
	const BoxArea colour_clip = ElementBackgroundLayers::GetColourClip(element);
	for (int i = 0; i < element->GetNumBoxes(); i++)
	{
		const RenderBox padding_box = element->GetRenderBox(BoxArea::Padding, i);
		RenderBox background_box =
			GeometryBorderStyles::BackgroundRenderBox(element->GetRenderBox(BoxArea::Border, i), padding_box, border_colors.data());
		if (colour_clip != BoxArea::Border)
		{
			// The fill area with the inner curves (no border of its own).
			const RenderBox clip_box = element->GetRenderBox(colour_clip, i);
			const BorderMetrics metrics = GeometryBackgroundBorder::ComputeBorderMetrics(clip_box.GetBorderOffset(), clip_box.GetBorderWidths(),
				clip_box.GetFillSize(), clip_box.GetBorderRadius());
			CornerSizes2 radii = metrics.inner_radii;
			for (Vector2f& radius : radii)
				radius = Math::Max(radius, Vector2f(0.f));
			background_box = RenderBox(clip_box.GetFillSize(), clip_box.GetBorderOffset() + clip_box.GetFillOffset(), EdgeSizes{}, radii);
		}
		MeshUtilities::GenerateBackgroundBorder(mesh, background_box, background_color, no_border.data(), feather_unit);
		if (!border_above)
			MeshUtilities::GenerateBackgroundBorder(mesh, padding_box, transparent, border_colors.data(), feather_unit);
	}

	geometry = render_manager->MakeGeometry(std::move(mesh));
}

} // namespace Rml
