#include "../../Include/RmlUi/Core/ElementDocument.h"
#include "../../Include/RmlUi/Core/Context.h"
#include "../../Include/RmlUi/Core/Core.h"
#include "../../Include/RmlUi/Core/ElementText.h"
#include "../../Include/RmlUi/Core/Factory.h"
#include "../../Include/RmlUi/Core/Profiling.h"
#include "../../Include/RmlUi/Core/StreamMemory.h"
#include "../../Include/RmlUi/Core/StyleSheet.h"
#include "../../Include/RmlUi/Core/StyleSheetContainer.h"
#include "../../Include/RmlUi/Core/PropertyParser.h"
#include "../../Include/RmlUi/Core/StringUtilities.h"
#include "../../Include/RmlUi/Core/StyleSheetSpecification.h"
#include "../../Include/RmlUi/Core/ComputedValues.h"
#include "../../Include/RmlUi/Core/SystemInterface.h"
#include "Clock.h"
#include "DocumentHeader.h"
#include "ElementCascade.h"
#include "ElementStyle.h"
#include "EventDispatcher.h"
#include "Layout/LayoutDetails.h"
#include "Layout/LayoutEngine.h"
#include "StreamFile.h"
#include "StyleSheetFactory.h"
#include "Template.h"
#include "TemplateCache.h"
#include "XMLParseTools.h"
#include <algorithm>
#include <limits.h>
#include <limits>

namespace Rml {

// Fork (P7-L): how many UpdateLayout calls formatted layout boundaries alone (GetBoundaryLayoutCount).
static int num_boundary_layouts = 0;
// Fork (S93 R31): how many trial layouts the text-autosize fits made (GetTextAutosizeTrialCount).
static int num_text_autosize_trials = 0;

namespace {
	constexpr int Infinite = INT_MAX;

	enum class CanFocus { Yes, No, NoAndNoChildren };

	CanFocus CanFocusElement(Element* element)
	{
		if (!element->IsVisible())
			return CanFocus::NoAndNoChildren;

		const ComputedValues& computed = element->GetComputedValues();

		if (ElementCascade::IsUnfocusable(element))
			return CanFocus::NoAndNoChildren;

		if (computed.tab_index() == Style::TabIndex::Auto)
			return CanFocus::Yes;

		return CanFocus::No;
	}

	bool IsScrollContainer(Element* element)
	{
		const auto& computed = element->GetComputedValues();
		return LayoutDetails::IsScrollContainer(computed.overflow_x(), computed.overflow_y());
	}

	int GetNavigationHeuristic(const Rectanglef& source, const Rectanglef& target, NavigationSearchDirection direction)
	{
		enum Axis { Horizontal = 0, Vertical = 1 };

		auto CalculateHeuristic = [](Axis axis, const Rectanglef& a, const Rectanglef& b) -> int {
			// The heuristic is mainly the distance from the source to the target along the specified direction. In
			// addition, the following factor determines the penalty for being outside the projected area of the element in
			// the given direction, as a multiplier of the cross-axis distance between the target and projected area.
			static constexpr int CrossAxisFactor = 10'000;

			const int main_axis = int(a.p0[axis] - b.p1[axis]);
			if (main_axis < 0)
				return Infinite;

			const Axis cross = Axis((axis + 1) % 2);
			const int cross_axis = Math::Max(0, int(b.p0[cross] - a.p1[cross])) + Math::Max(0, int(a.p0[cross] - b.p1[cross]));

			return main_axis + CrossAxisFactor * cross_axis;
		};

		switch (direction)
		{
		case NavigationSearchDirection::Up: return CalculateHeuristic(Vertical, source, target);
		case NavigationSearchDirection::Down: return CalculateHeuristic(Vertical, target, source);
		case NavigationSearchDirection::Right: return CalculateHeuristic(Horizontal, target, source);
		case NavigationSearchDirection::Left: return CalculateHeuristic(Horizontal, source, target);
		}

		RMLUI_ERROR;
		return Infinite;
	}

	struct SearchNavigationResult {
		Element* element = nullptr;
		int heuristic = Infinite;
	};

	// Search all descendents to determine which element minimizes the navigation heuristic.
	void SearchNavigationTarget(SearchNavigationResult& best_result, Element* element, NavigationSearchDirection direction,
		const Rectanglef& bounding_box, Element* exclude_element)
	{
		const int num_children = element->GetNumChildren();
		for (int child_index = 0; child_index < num_children; child_index++)
		{
			Element* child = element->GetChild(child_index);
			if (child == exclude_element)
				continue;

			const CanFocus can_focus = CanFocusElement(child);
			if (can_focus == CanFocus::Yes)
			{
				const Vector2f position = child->GetAbsoluteOffset(BoxArea::Border);
				const Rectanglef target_box = Rectanglef::FromPositionSize(position, child->GetBox().GetSize(BoxArea::Border));

				const int heuristic = GetNavigationHeuristic(bounding_box, target_box, direction);
				if (heuristic < best_result.heuristic)
				{
					best_result.element = child;
					best_result.heuristic = heuristic;
				}
			}
			else if (can_focus == CanFocus::NoAndNoChildren || IsScrollContainer(child))
			{
				continue;
			}

			SearchNavigationTarget(best_result, child, direction, bounding_box, exclude_element);
		}
	}

	// Spatial navigation of FindNavigationTarget (gamepads): the CSS Spatial Navigation distance between the element
	// navigated from and a candidate in the direction; false when the candidate is not in that direction.
	bool GetSpatialNavigationDistance(const Rectanglef& from, const Rectanglef& to, NavigationSearchDirection direction, float& out_distance)
	{
		const bool horizontal = (direction == NavigationSearchDirection::Left || direction == NavigationSearchDirection::Right);
		const bool forward = (direction == NavigationSearchDirection::Right || direction == NavigationSearchDirection::Down);
		const int axis = horizontal ? 0 : 1;
		const int cross = horizontal ? 1 : 0;

		// in the direction: it ends beyond the source and starts at most halfway into the smaller of the two (so
		// boxes that overlap a little, through negative margins or rounding, still follow each other)
		const float tolerance = 0.5f * Math::Min(from.Size()[axis], to.Size()[axis]);
		float main = 0.f;
		if (forward)
		{
			if (to.p1[axis] <= from.p1[axis] || to.p0[axis] < from.p1[axis] - tolerance)
				return false;
			main = Math::Max(0.f, to.p0[axis] - from.p1[axis]);
		}
		else
		{
			if (to.p0[axis] >= from.p0[axis] || to.p1[axis] > from.p0[axis] + tolerance)
				return false;
			main = Math::Max(0.f, from.p0[axis] - to.p1[axis]);
		}

		const float gap = Math::Max(0.f, Math::Max(to.p0[cross] - from.p1[cross], from.p0[cross] - to.p1[cross]));
		const float overlap = Math::Max(0.f, Math::Min(from.p1[cross], to.p1[cross]) - Math::Max(from.p0[cross], to.p0[cross]));

		// Chromium's weights: a sideways step must stay in its row, a vertical one may drift across columns (a label on
		// the left, its control on the right)
		const float cross_axis_weight = horizontal ? 30.f : 2.f;
		out_distance = Math::SquareRoot(main * main + gap * gap) + main + cross_axis_weight * gap - Math::SquareRoot(overlap);
		return true;
	}

	struct SpatialNavigationResult {
		Element* element = nullptr;
		float distance = 0.f;
	};

	Rectanglef GetBorderRectangle(Element* element)
	{
		return Rectanglef::FromPositionSize(element->GetAbsoluteOffset(BoxArea::Border), element->GetBox().GetSize(BoxArea::Border));
	}

	// The descendants of element that minimize the distance. Unlike SearchNavigationTarget, it goes into scroll
	// containers; a candidate must intersect visible_area, which each scroll container entered narrows to its padding box.
	void SearchSpatialNavigationTarget(SpatialNavigationResult& best_result, Element* element, NavigationSearchDirection direction,
		const Rectanglef& from, Element* exclude_element, const Rectanglef& visible_area)
	{
		const int num_children = element->GetNumChildren();
		for (int child_index = 0; child_index < num_children; child_index++)
		{
			Element* child = element->GetChild(child_index);
			if (child == exclude_element)
				continue;

			const CanFocus can_focus = CanFocusElement(child);
			if (can_focus == CanFocus::NoAndNoChildren)
				continue;

			if (can_focus == CanFocus::Yes)
			{
				const Rectanglef target_box = GetBorderRectangle(child);
				float distance = 0.f;
				if (target_box.Intersects(visible_area) && GetSpatialNavigationDistance(from, target_box, direction, distance) &&
					(!best_result.element || distance < best_result.distance))
				{
					best_result.element = child;
					best_result.distance = distance;
				}
			}

			Rectanglef child_area = visible_area;
			if (IsScrollContainer(child))
			{
				const Rectanglef padding_box =
					Rectanglef::FromPositionSize(child->GetAbsoluteOffset(BoxArea::Padding), child->GetBox().GetSize(BoxArea::Padding));
				child_area = child_area.Intersect(padding_box);
			}

			SearchSpatialNavigationTarget(best_result, child, direction, from, exclude_element, child_area);
		}
	}

} // namespace

RMLUI_RTTI_Define(ElementDocument)

ElementDocument::ElementDocument(const String& tag) : Element(tag)
{
	context = nullptr;

	modal = false;
	focusable_from_modal = false;

	layout_dirty = true;
	position_dirty = false;

	ForceLocalStackingContext();
	SetOwnerDocument(this, true);

	SetProperty(PropertyId::Position, Property(Style::Position::Absolute));
}

ElementDocument::~ElementDocument()
{
	// Once we return from here no further calls should be performed into ElementDocument, even during ~Element. To ensure this,
	// remove this document as owner from this and descendants.
	SetOwnerDocument(nullptr, true);
}

void ElementDocument::ProcessHeader(const DocumentHeader* document_header)
{
	RMLUI_ZoneScoped;

	// Store the source address that we came from
	source_url = document_header->source;
	const size_t fragment = source_url.rfind('#');
	if (fragment != String::npos)
		target = source_url.substr(fragment + 1);

	// Construct a new header and copy the template details across
	DocumentHeader header;
	header.MergePaths(header.template_resources, document_header->template_resources, document_header->source);

	// Merge in any templates, note a merge may cause more templates to merge
	for (size_t i = 0; i < header.template_resources.size(); i++)
	{
		Template* merge_template = TemplateCache::LoadTemplate(URL(header.template_resources[i]).GetURL());

		if (merge_template)
			header.MergeHeader(*merge_template->GetHeader());
		else
			Log::Message(Log::LT_WARNING, "Template %s not found", header.template_resources[i].c_str());
	}

	// Merge the document's header last, as it is the most overriding.
	header.MergeHeader(*document_header);

	// Set the title to the document title.
	title = document_header->title;

	// If a style-sheet (or sheets) has been specified for this element, then we load them and set the combined sheet
	// on the element; all of its children will inherit it by default.
	SharedPtr<StyleSheetContainer> new_style_sheet;

	// Combine any inline sheets.
	for (const DocumentHeader::Resource& rcss : header.rcss)
	{
		if (rcss.is_inline)
		{
			auto inline_sheet = MakeShared<StyleSheetContainer>();
			auto stream = MakeUnique<StreamMemory>((const byte*)rcss.content.c_str(), rcss.content.size());
			stream->SetSourceURL(rcss.path);

			if (inline_sheet->LoadStyleSheetContainer(stream.get(), rcss.line))
			{
				if (new_style_sheet)
					new_style_sheet->MergeStyleSheetContainer(*inline_sheet);
				else
					new_style_sheet = std::move(inline_sheet);
			}

			stream.reset();
		}
		else
		{
			const StyleSheetContainer* sub_sheet = StyleSheetFactory::GetStyleSheetContainer(rcss.path);
			if (sub_sheet && rcss.user_agent)
			{
				// A user-agent sheet (origin="user-agent"): its declarations are tagged for 'revert'.
				SharedPtr<StyleSheetContainer> user_agent_sheet = sub_sheet->CombineStyleSheetContainer(StyleSheetContainer());
				user_agent_sheet->SetOrigin(StyleOrigin::UserAgent);
				if (new_style_sheet)
					new_style_sheet->MergeStyleSheetContainer(*user_agent_sheet);
				else
					new_style_sheet = std::move(user_agent_sheet);
			}
			else if (sub_sheet)
			{
				if (new_style_sheet)
					new_style_sheet->MergeStyleSheetContainer(*sub_sheet);
				else
					new_style_sheet = sub_sheet->CombineStyleSheetContainer(StyleSheetContainer());
			}
			else
				Log::Message(Log::LT_ERROR, "Failed to load style sheet %s.", rcss.path.c_str());
		}
	}

	// If a style sheet is available, set it on the document.
	if (new_style_sheet)
		SetStyleSheetContainer(std::move(new_style_sheet));

	// Load scripts.
	for (const DocumentHeader::Resource& script : header.scripts)
	{
		if (script.is_inline)
		{
			LoadInlineScript(script.content, script.path, script.line);
		}
		else
		{
			LoadExternalScript(script.path);
		}
	}

	// Hide this document.
	SetProperty(PropertyId::Visibility, Property(Style::Visibility::Hidden));

	const float dp_ratio = (context ? context->GetDensityIndependentPixelRatio() : 1.0f);
	const Vector2f vp_dimensions = (context ? Vector2f(context->GetDimensions()) : Vector2f(1.0f));

	// Update properties so that e.g. visibility status can be queried properly immediately.
	UpdateProperties(dp_ratio, vp_dimensions);
}

Context* ElementDocument::GetContext()
{
	return context;
}

void ElementDocument::SetTitle(const String& _title)
{
	title = _title;
}

const String& ElementDocument::GetTitle() const
{
	return title;
}

void ElementDocument::SetTarget(const String& id)
{
	if (id == target)
		return;
	Element* old_target = (target.empty() ? nullptr : GetElementById(target));
	target = id;
	Element* new_target = (target.empty() ? nullptr : GetElementById(target));
	// :target changes for the two elements (and what depends on them through combinators).
	for (Element* element : {old_target, new_target})
	{
		if (element)
			ElementCascade::DirtyDefinition(element, true);
	}
}

const String& ElementDocument::GetTarget() const
{
	return target;
}

const String& ElementDocument::GetSourceURL() const
{
	return source_url;
}

const StyleSheet* ElementDocument::GetStyleSheet() const
{
	if (style_sheet_container)
		return style_sheet_container->GetCompiledStyleSheet();
	return nullptr;
}

const StyleSheetContainer* ElementDocument::GetStyleSheetContainer() const
{
	return style_sheet_container.get();
}

void ElementDocument::SetStyleSheetContainer(SharedPtr<StyleSheetContainer> _style_sheet_container)
{
	RMLUI_ZoneScoped;

	if (style_sheet_container == _style_sheet_container)
		return;

	style_sheet_container = std::move(_style_sheet_container);

	DirtyMediaQueries();
}

void ElementDocument::ReloadStyleSheet()
{
	if (!context)
		return;

	auto stream = MakeUnique<StreamFile>();
	if (!stream->Open(source_url))
	{
		Log::Message(Log::LT_WARNING, "Failed to open file to reload style sheet in document: %s", source_url.c_str());
		return;
	}

	Factory::ClearStyleSheetCache();
	Factory::ClearTemplateCache();
	ElementPtr temp_doc = Factory::InstanceDocumentStream(nullptr, stream.get(), context->GetDocumentsBaseTag());
	if (!temp_doc)
	{
		Log::Message(Log::LT_WARNING, "Failed to reload style sheet, could not instance document: %s", source_url.c_str());
		return;
	}

	SetStyleSheetContainer(rmlui_static_cast<ElementDocument*>(temp_doc.get())->style_sheet_container);
}

void ElementDocument::DirtyMediaQueries()
{
	if (context && style_sheet_container)
	{
		const bool changed_style_sheet = style_sheet_container->UpdateCompiledStyleSheet(context);

		if (changed_style_sheet)
		{
			DirtyDefinition(Element::DirtyNodes::Self);
			OnStyleSheetChangeRecursive();
		}
	}
}

void ElementDocument::PullToFront()
{
	if (context != nullptr)
		context->PullDocumentToFront(this);
}

void ElementDocument::PushToBack()
{
	if (context != nullptr)
		context->PushDocumentToBack(this);
}

void ElementDocument::Show(ModalFlag modal_flag, FocusFlag focus_flag, ScrollFlag scroll_flag)
{
	switch (modal_flag)
	{
	case ModalFlag::None: modal = false; break;
	case ModalFlag::Modal: modal = true; break;
	case ModalFlag::Keep: break;
	}

	bool focus = false;
	bool autofocus = false;
	bool focus_previous = false;

	switch (focus_flag)
	{
	case FocusFlag::None: break;
	case FocusFlag::Document: focus = true; break;
	case FocusFlag::Keep:
		focus = true;
		focus_previous = true;
		break;
	case FocusFlag::Auto:
		focus = true;
		autofocus = true;
		break;
	}

	// Set to visible and switch focus if necessary.
	SetProperty(PropertyId::Visibility, Property(Style::Visibility::Visible));

	// Update the document now, otherwise the focusing methods below do not think we are visible. This is also important
	// to ensure correct layout for any event handlers, such as for focused input fields to submit the proper caret
	// position.
	UpdateDocument();

	if (focus)
	{
		Element* focus_element = this;

		if (autofocus)
		{
			Element* first_element = nullptr;
			Element* element = FindNextTabElement(this, true);

			while (element && element != first_element)
			{
				if (!first_element)
					first_element = element;

				if (element->HasAttribute("autofocus"))
				{
					focus_element = element;
					break;
				}

				element = FindNextTabElement(element, true);
			}
		}
		else if (focus_previous)
		{
			focus_element = GetFocusLeafNode();
		}

		// Focus the window or element
		bool focused = focus_element->Focus(true);
		if (focused && focus_element != this && scroll_flag == ScrollFlag::Auto)
			focus_element->ScrollIntoView(false);
	}

	DispatchEvent(EventId::Show, Dictionary());
}

void ElementDocument::Hide()
{
	SetProperty(PropertyId::Visibility, Property(Style::Visibility::Hidden));

	// We should update the document now, so that the (un)focusing will get the correct visibility
	UpdateDocument();

	DispatchEvent(EventId::Hide, Dictionary());

	if (context)
	{
		context->UnfocusDocument(this);
	}
}

void ElementDocument::Close()
{
	if (context != nullptr)
		context->UnloadDocument(this);
}

ElementPtr ElementDocument::CreateElement(const String& name)
{
	return Factory::InstanceElement(nullptr, name, name, XMLAttributes());
}

ElementPtr ElementDocument::CreateTextNode(const String& text)
{
	// Create the element.
	ElementPtr element = CreateElement("#text");
	if (!element)
	{
		Log::Message(Log::LT_ERROR, "Failed to create text element, instancer returned nullptr.");
		return nullptr;
	}

	// Cast up
	ElementText* element_text = rmlui_dynamic_cast<ElementText*>(element.get());
	if (!element_text)
	{
		Log::Message(Log::LT_ERROR, "Failed to create text element, instancer didn't return a derivative of ElementText.");
		return nullptr;
	}

	// Set the text
	element_text->SetText(text);

	return element;
}

void ElementDocument::SetCanvasBackground(bool enable, const String& body_tag)
{
	canvas_background = enable;
	canvas_body_tag = body_tag;
	// (ElementBackgroundBorder looks the canvas's source up as it renders.)
}

static void ShiftSubtreeAnimationStartTimes(Element* element, double delta)
{
	element->ShiftAnimationStartTimes(delta);
	for (int i = 0; i < element->GetNumChildren(true); i++)
		ShiftSubtreeAnimationStartTimes(element->GetChild(i), delta);
}

void ElementDocument::SetAnimationClock(int clock)
{
	if (clock == animation_clock)
		return;
	const double before = GetAnimationTime();
	animation_clock = clock;
	const double delta = GetAnimationTime() - before;
	if (delta != 0.0)
		ShiftSubtreeAnimationStartTimes(this, delta);
}

double ElementDocument::GetAnimationTime() const
{
	if (animation_clock == 0)
		return Clock::GetElapsedTime();
	SystemInterface* system_interface = GetSystemInterface();
	return system_interface ? system_interface->GetAnimationClockTime(animation_clock) : 0.0;
}

bool ElementDocument::IsModal() const
{
	return modal && IsVisible();
}

void ElementDocument::LoadInlineScript(const String& /*content*/, const String& /*source_path*/, int /*line*/) {}

void ElementDocument::LoadExternalScript(const String& /*source_path*/) {}

void ElementDocument::UpdateDocument()
{
	const float dp_ratio = (context ? context->GetDensityIndependentPixelRatio() : 1.0f);
	const Vector2f vp_dimensions = (context ? Vector2f(context->GetDimensions()) : Vector2f(1.0f));
	Update(dp_ratio, vp_dimensions);
	UpdateLayout();
	UpdatePosition();
}

void ElementDocument::UpdateLayoutForRead()
{
	// (a script a layout runs, such as a resize listener, reads the boxes being made)
	if (in_layout)
		return;
	if (read_style_changes != ElementStyle::GetStyleChangeCount())
	{
		const float dp_ratio = (context ? context->GetDensityIndependentPixelRatio() : 1.0f);
		const Vector2f vp_dimensions = (context ? Vector2f(context->GetDimensions()) : Vector2f(1.0f));
		UpdatePropertiesRecursive(this, dp_ratio, vp_dimensions);
		// (computing properties counts the changes it makes: the count after the walk is the clean state)
		read_style_changes = ElementStyle::GetStyleChangeCount();
	}
	if (layout_dirty || !dirty_layout_boundaries.empty())
	{
		UpdateLayout();
		UpdatePosition();
	}
}

void ElementDocument::UpdateLayout()
{
	// Fork (#275): UpdateLayoutForRead waits for the end of this one.
	in_layout = true;
	struct LayoutScope {
		bool& flag;
		~LayoutScope() { flag = false; }
	} layout_scope{in_layout};
	// CSS counters (phase 3): the texts of the pseudo-elements and list markers that show them, before formatting.
	ElementCascade::ResolveCounters(*this);
	bool laid_out = false;

	// Note: Carefully consider when to call this function for performance reasons.
	// Ideally, only called once per update loop.
	if (layout_dirty)
	{
		RMLUI_ZoneScoped;
		RMLUI_ZoneText(source_url.c_str(), source_url.size());

		Vector2f containing_block(0, 0);
		if (GetParentNode() != nullptr)
			containing_block = GetParentNode()->GetBox().GetSize();

		LayoutEngine::FormatElement(this, containing_block);
		laid_out = true;

		// Ignore dirtied layout during document formatting. Layouting must not require re-iteration.
		// In particular, scrollbars being enabled may set the dirty flag, but this case is already handled within the layout engine.
		layout_dirty = false;
		// (the boundaries were formatted with the document)
		for (const ObserverPtr<Element>& boundary : dirty_layout_boundaries)
		{
			if (Element* element = boundary.get())
				element->layout_boundary_dirty = false;
		}
		dirty_layout_boundaries.clear();
	}
	else if (!dirty_layout_boundaries.empty())
	{
		// Fork (P7-L): only the inside of layout boundaries changed. Each is formatted again in the box its parent's
		// formatting gave it; a boundary inside another dirty one is formatted with it.
		RMLUI_ZoneScopedN("UpdateLayoutBoundaries");
		Vector<ObserverPtr<Element>> boundaries;
		boundaries.swap(dirty_layout_boundaries);
		for (const ObserverPtr<Element>& boundary : boundaries)
		{
			if (Element* element = boundary.get())
				element->layout_boundary_dirty = false;
		}
		for (const ObserverPtr<Element>& boundary : boundaries)
		{
			Element* element = boundary.get();
			if (!element || element->GetOwnerDocument() != this || !element->IsLayoutBoundary() || !element->IsVisible(true))
				continue;
			bool nested = false;
			for (Element* ancestor = element->GetParentNode(); ancestor && ancestor != this && !nested; ancestor = ancestor->GetParentNode())
			{
				for (const ObserverPtr<Element>& other : boundaries)
					nested |= (other.get() == ancestor && ancestor->IsLayoutBoundary());
			}
			if (!nested)
			{
				LayoutEngine::FormatLayoutBoundary(element);
				laid_out = true;
			}
		}
		num_boundary_layouts++;
		// (a boundary formatted alone may still dirty the document, e.g. a scrollbar it enables: formatted fully next time)
	}

	// Fork (S93 R31): after a layout (nothing else changes what the fit reads), or while an element waits for its first
	// fit (registered, or hidden at the last one: a document is laid out hidden, and showing it lays nothing out)
	if ((laid_out || text_autosize_pending) && !text_autosize.empty())
		FitTextAutosize();
}

void ElementDocument::SetTextAutosize(Element* element, bool active)
{
	auto it = std::find_if(text_autosize.begin(), text_autosize.end(), [element](const TextAutosizeEntry& entry) { return entry.element.get() == element; });
	if (active && it == text_autosize.end())
	{
		text_autosize.push_back(TextAutosizeEntry{element->GetObserverPtr(), 0});
		text_autosize_pending = true;
	}
	else if (!active && it != text_autosize.end())
		text_autosize.erase(it);
	if (!active)
		element->GetStyle()->SetFontSizeOverride(0.f);
}

// The two lengths of 'text-autosize' in whole px (lengths in em are the parent's, as the element's font size is the result).
static bool ParseTextAutosize(Element* element, int& min_size, int& max_size)
{
	const Property* property = element->GetProperty(PropertyId::TextAutosize);
	if (!property || property->unit == Unit::KEYWORD)
		return false;
	StringList tokens;
	StringUtilities::ExpandString(tokens, property->Get<String>(), ' ');
	tokens.erase(std::remove(tokens.begin(), tokens.end(), String()), tokens.end());
	PropertyParser* length_parser = StyleSheetSpecification::GetParser("length");
	if (tokens.size() != 2 || !length_parser)
		return false;
	Element* basis = (element->GetParentNode() ? element->GetParentNode() : element);
	float sizes[2] = {};
	for (int i = 0; i < 2; i++)
	{
		Property length;
		if (!length_parser->ParseValue(length, tokens[i], ParameterMap()))
			return false;
		sizes[i] = basis->ResolveLength(length.GetNumericValue());
	}
	min_size = Math::Max(1, int(Math::Round(sizes[0])));
	max_size = Math::Max(min_size, int(Math::Round(sizes[1])));
	return true;
}

// What the fit of an element reads besides its box: its text and the font it starts from.
static void HashTextAutosizeContent(Element* element, size_t& seed)
{
	if (ElementText* text = rmlui_dynamic_cast<ElementText*>(element))
		Utilities::HashCombine(seed, text->GetText());
	const int num_children = element->GetNumChildren(true);
	Utilities::HashCombine(seed, num_children);
	for (int i = 0; i < num_children; i++)
		HashTextAutosizeContent(element->GetChild(i), seed);
}

void ElementDocument::UpdatePropertiesRecursive(Element* element, float dp_ratio, Vector2f vp_dimensions)
{
	element->UpdateProperties(dp_ratio, vp_dimensions);
	const int num_children = element->GetNumChildren(true);
	for (int i = 0; i < num_children; i++)
		UpdatePropertiesRecursive(element->GetChild(i), dp_ratio, vp_dimensions);
}

// The font size of each changed 'text-autosize' element is the largest whole px between its two lengths at which its
// content stays inside its content box, wrapped as laid out (down too when its height is definite): a binary search of
// trial layouts of the element alone in the box the document's layout gave it (D12: at most 7 for 18px..80px). Its em
// descendants follow the size. An element whose height follows its content has the document laid out again with the
// size, in this update: no frame shows another size.
void ElementDocument::FitTextAutosize()
{
	RMLUI_ZoneScoped;
	const float dp_ratio = (context ? context->GetDensityIndependentPixelRatio() : 1.0f);
	const Vector2f vp_dimensions = (context ? Vector2f(context->GetDimensions()) : Vector2f(1.0f));
	bool layout_again = false;
	text_autosize_pending = false;

	for (size_t i = 0; i < text_autosize.size();)
	{
		Element* element = text_autosize[i].element.get();
		if (!element || element->GetOwnerDocument() != this)
		{
			text_autosize.erase(text_autosize.begin() + i);
			continue;
		}
		TextAutosizeEntry& entry = text_autosize[i++];
		int min_size = 0, max_size = 0;
		if (!element->IsVisible(true))
		{
			// (fitted when it shows: its box is not laid out until then)
			text_autosize_pending = true;
			continue;
		}
		if (!ParseTextAutosize(element, min_size, max_size))
			continue;

		const ComputedValues& computed = element->GetComputedValues();
		const bool definite_height = (computed.height().type != Style::Height::Auto);
		const Vector2f content = element->GetBox().GetSize(BoxArea::Content);
		size_t signature = 0;
		Utilities::HashCombine(signature, min_size);
		Utilities::HashCombine(signature, max_size);
		Utilities::HashCombine(signature, content.x);
		Utilities::HashCombine(signature, definite_height ? content.y : -1.f);
		Utilities::HashCombine(signature, computed.font_family());
		Utilities::HashCombine(signature, int(computed.font_weight()));
		Utilities::HashCombine(signature, int(computed.font_style()));
		HashTextAutosizeContent(element, signature);
		if (signature == entry.signature)
			continue;
		entry.signature = signature;

		ElementStyle* style = element->GetStyle();
		const float before = style->GetFontSizeOverride();
		auto fits = [&](int size) {
			num_text_autosize_trials++;
			style->SetFontSizeOverride(float(size));
			UpdatePropertiesRecursive(element, dp_ratio, vp_dimensions);
			return LayoutEngine::FormatInOwnBox(element, definite_height);
		};
		int best = min_size, tried = 0;
		for (int low = min_size, high = max_size; low <= high;)
		{
			const int size = low + (high - low) / 2;
			tried = size;
			if (fits(size))
			{
				best = size;
				low = size + 1;
			}
			else
				high = size - 1;
		}
		if (tried != best)
			fits(best);
		element->ClampScrollOffsetRecursive();
		if (!definite_height && float(best) != before)
			layout_again = true;
	}

	if (layout_again)
	{
		Vector2f containing_block(0, 0);
		if (GetParentNode() != nullptr)
			containing_block = GetParentNode()->GetBox().GetSize();
		LayoutEngine::FormatElement(this, containing_block);
	}
	// (the trial layouts dirtied it: they are the layout)
	layout_dirty = false;
	for (const ObserverPtr<Element>& boundary : dirty_layout_boundaries)
	{
		if (Element* element = boundary.get())
			element->layout_boundary_dirty = false;
	}
	dirty_layout_boundaries.clear();
}

void ElementDocument::DirtyLayoutBoundary(Element* boundary)
{
	if (layout_dirty || boundary->layout_boundary_dirty)
		return;
	boundary->layout_boundary_dirty = true;
	dirty_layout_boundaries.push_back(boundary->GetObserverPtr());
}

int ElementDocument::GetBoundaryLayoutCount()
{
	return num_boundary_layouts;
}

int ElementDocument::GetTextAutosizeTrialCount()
{
	return num_text_autosize_trials;
}

void ElementDocument::UpdatePosition()
{
	if (position_dirty)
	{
		RMLUI_ZoneScoped;

		position_dirty = false;

		Element* root = GetParentNode();

		// We only position ourselves if we are a child of our context's root element. That is, we don't want to proceed
		// if we are unparented or an iframe document.
		if (!root || !context || (root != context->GetRootElement()))
			return;

		// Work out our containing block; relative offsets are calculated against it.
		const Vector2f containing_block = root->GetBox().GetSize();
		auto& computed = GetComputedValues();
		const Box& box = GetBox();

		Vector2f position;

		if (computed.left().type != Style::Left::Auto)
			position.x = ResolveValue(computed.left(), containing_block.x);
		else if (computed.right().type != Style::Right::Auto)
			position.x = containing_block.x - (box.GetSize(BoxArea::Margin).x + ResolveValue(computed.right(), containing_block.x));

		if (computed.top().type != Style::Top::Auto)
			position.y = ResolveValue(computed.top(), containing_block.y);
		else if (computed.bottom().type != Style::Bottom::Auto)
			position.y = containing_block.y - (box.GetSize(BoxArea::Margin).y + ResolveValue(computed.bottom(), containing_block.y));

		// Add the margin edge to the position, since inset properties (top/right/bottom/left) set the margin edge
		// position, while offsets use the border edge.
		position.x += box.GetEdge(BoxArea::Margin, BoxEdge::Left);
		position.y += box.GetEdge(BoxArea::Margin, BoxEdge::Top);

		SetOffset(position, nullptr);
	}
}

void ElementDocument::DirtyPosition()
{
	position_dirty = true;
}

void ElementDocument::DirtyLayout()
{
	layout_dirty = true;
}

bool ElementDocument::IsLayoutDirty()
{
	return layout_dirty;
}

void ElementDocument::DirtyVwAndVhProperties()
{
	GetStyle()->DirtyPropertiesWithUnitsRecursive(Unit::VW | Unit::VH | Unit::VMIN | Unit::VMAX);
}

void ElementDocument::OnPropertyChange(const PropertyIdSet& changed_properties)
{
	Element::OnPropertyChange(changed_properties);

	// If the document's font-size has been changed, we need to dirty all rem properties.
	if (changed_properties.Contains(PropertyId::FontSize))
		GetStyle()->DirtyPropertiesWithUnitsRecursive(Unit::REM);

	if (changed_properties.Contains(PropertyId::Top) ||    //
		changed_properties.Contains(PropertyId::Right) ||  //
		changed_properties.Contains(PropertyId::Bottom) || //
		changed_properties.Contains(PropertyId::Left))
		DirtyPosition();
}

void ElementDocument::ProcessDefaultAction(Event& event)
{
	Element::ProcessDefaultAction(event);

	// Process generic keyboard events for this window in bubble phase
	if (event == EventId::Keydown)
	{
		int key_identifier = event.GetParameter<int>("key_identifier", Input::KI_UNKNOWN);

		// Process TAB
		if (key_identifier == Input::KI_TAB)
		{
			if (Element* element = FindNextTabElement(event.GetTargetElement(), !event.GetParameter<bool>("shift_key", false)))
			{
				if (element->Focus(true))
				{
					element->ScrollIntoView(ScrollAlignment::Adaptive);
					event.StopPropagation();
				}
			}
		}
		// Process direction keys
		else if (key_identifier == Input::KI_LEFT || key_identifier == Input::KI_RIGHT || key_identifier == Input::KI_UP ||
			key_identifier == Input::KI_DOWN)
		{
			NavigationSearchDirection direction = {};
			PropertyId property_id = PropertyId::NavLeft;
			switch (key_identifier)
			{
			case Input::KI_LEFT:
				direction = NavigationSearchDirection::Left;
				property_id = PropertyId::NavLeft;
				break;
			case Input::KI_RIGHT:
				direction = NavigationSearchDirection::Right;
				property_id = PropertyId::NavRight;
				break;
			case Input::KI_UP:
				direction = NavigationSearchDirection::Up;
				property_id = PropertyId::NavUp;
				break;
			case Input::KI_DOWN:
				direction = NavigationSearchDirection::Down;
				property_id = PropertyId::NavDown;
				break;
			}

			auto GetNearestFocusable = [this](Element* focus_node) -> Element* {
				while (focus_node)
				{
					if (CanFocusElement(focus_node) == CanFocus::Yes)
						break;
					focus_node = focus_node->GetParentNode();
				}
				return focus_node ? focus_node : this;
			};
			Element* focus_node = GetNearestFocusable(GetFocusLeafNode());
			if (const Property* nav_property = focus_node->GetLocalProperty(property_id))
			{
				if (Element* next = FindNextNavigationElement(focus_node, direction, *nav_property))
				{
					if (next->Focus(true))
					{
						next->ScrollIntoView(ScrollAlignment::Adaptive);
						event.StopPropagation();
					}
				}
			}
		}
		// Process ENTER being pressed on a focusable object (emulate click)
		else if (key_identifier == Input::KI_RETURN || key_identifier == Input::KI_NUMPADENTER || key_identifier == Input::KI_SPACE)
		{
			Element* focus_node = GetFocusLeafNode();

			if (focus_node && focus_node->GetComputedValues().tab_index() == Style::TabIndex::Auto)
			{
				focus_node->Click();
				event.StopPropagation();
			}
		}
	}
}

void ElementDocument::OnResize()
{
	DirtyPosition();
}

bool ElementDocument::IsFocusableFromModal() const
{
	return focusable_from_modal && IsVisible();
}

void ElementDocument::SetFocusableFromModal(bool focusable)
{
	focusable_from_modal = focusable;
}

Element* ElementDocument::FindNextTabElement(Element* current_element, bool forward, bool wrap_around)
{
	// This algorithm is quite sneaky, I originally thought a depth first search would work, but it appears not. What is
	// required is to cut the tree in half along the nodes from current_element up the root and then either traverse the
	// tree in a clockwise or anticlock wise direction depending if you're searching forward or backward respectively.

	Element* document = current_element->GetOwnerDocument();

	// If we're searching forward, check the immediate children of this node first off. If we're searching backward we
	// only want to consider children if we are the document root.
	if (forward || current_element == document)
	{
		if (Element* result = SearchFocusSubtreeChildren(current_element, forward))
			return result;
	}

	// Now walk up the tree, testing either the bottom or top
	// of the tree, depending on whether we're going forward
	// or backward respectively.
	bool search_enabled = false;
	Element* child = current_element;
	Element* parent = current_element->GetParentNode();
	while (child != document)
	{
		const int num_children = parent->GetNumChildren();
		for (int i = 0; i < num_children; i++)
		{
			// Calculate index into children
			const int child_index = forward ? i : (num_children - i - 1);
			Element* search_child = parent->GetChild(child_index);

			// Do a search if its enabled
			if (search_enabled)
				if (Element* result = SearchFocusSubtree(search_child, forward))
					return result;

			// Enable searching when we reach the child.
			if (search_child == child)
				search_enabled = true;
		}

		// Advance up the tree
		child = parent;
		parent = parent->GetParentNode();
		search_enabled = false;
	}

	// We could not find anything to focus along this direction.
	if (!wrap_around)
		return nullptr;

	// If we can focus the document, then focus that now.
	if (current_element != document && CanFocusElement(document) == CanFocus::Yes)
		return document;

	// Otherwise, search the entire document tree. This way we will wrap around.
	return SearchFocusSubtreeChildren(document, forward);
}

Element* ElementDocument::SearchFocusSubtree(Element* element, bool forward)
{
	CanFocus can_focus = CanFocusElement(element);
	if (can_focus == CanFocus::Yes)
		return element;
	else if (can_focus == CanFocus::NoAndNoChildren)
		return nullptr;

	return SearchFocusSubtreeChildren(element, forward);
}

Element* ElementDocument::SearchFocusSubtreeChildren(Element* element, bool forward)
{
	const int num_children = element->GetNumChildren();
	for (int i = 0; i < num_children; i++)
	{
		const int child_index = (forward ? i : (num_children - i - 1));
		if (Element* result = SearchFocusSubtree(element->GetChild(child_index), forward))
			return result;
	}

	return nullptr;
}

Element* ElementDocument::FindNextNavigationElement(Element* current_element, NavigationSearchDirection direction, const Property& property)
{
	switch (property.unit)
	{
	case Unit::STRING:
	{
		const PropertySource* source = property.source.get();
		const String value = property.Get<String>();
		if (value[0] != '#')
		{
			Log::Message(Log::LT_WARNING,
				"Invalid navigation value '%s': Expected a keyword or a string with an element id prefixed with '#'. Declared at %s:%d",
				value.c_str(), source ? source->path.c_str() : "", source ? source->line_number : -1);
			return nullptr;
		}

		const String id = String(value.begin() + 1, value.end());
		Element* result = GetElementById(id);
		if (!result)
		{
			Log::Message(Log::LT_WARNING, "Trying to navigate to element with id '%s', but could not find element. Declared at %s:%d", id.c_str(),
				source ? source->path.c_str() : "", source ? source->line_number : -1);
		}
		return result;
	}
	break;
	case Unit::KEYWORD:
	{
		const bool direction_is_horizontal = (direction == NavigationSearchDirection::Left || direction == NavigationSearchDirection::Right);
		const bool direction_is_vertical = (direction == NavigationSearchDirection::Up || direction == NavigationSearchDirection::Down);
		const bool direction_is_forward = (direction == NavigationSearchDirection::Down || direction == NavigationSearchDirection::Right);
		switch (static_cast<Style::Nav>(property.value.Get<int>()))
		{
		case Style::Nav::None: return nullptr;
		case Style::Nav::Auto: break;
		case Style::Nav::Horizontal:
			if (!direction_is_horizontal)
				return nullptr;
			break;
		case Style::Nav::Vertical:
			if (!direction_is_vertical)
				return nullptr;
			break;
		case Style::Nav::TreeOrder: return FindNextTabElement(current_element, direction_is_forward, false);
		}

		if (current_element == this)
			return FindNextTabElement(current_element, direction_is_forward);

		const Vector2f position = current_element->GetAbsoluteOffset(BoxArea::Border);
		const Rectanglef bounding_box = Rectanglef::FromPositionSize(position, current_element->GetBox().GetSize(BoxArea::Border));

		auto GetNearestScrollContainer = [this](Element* element) -> Element* {
			for (element = element->GetParentNode(); element; element = element->GetParentNode())
			{
				if (IsScrollContainer(element))
					return element;
			}
			return this;
		};
		Element* start_element = GetNearestScrollContainer(current_element);

		SearchNavigationResult best_result;
		SearchNavigationTarget(best_result, start_element, direction, bounding_box, current_element);
		return best_result.element;
	}
	break;
	default: break;
	}
	return nullptr;
}

Element* ElementDocument::FindNavigationTarget(Element* current_element, NavigationSearchDirection direction)
{
	if (!current_element || current_element->GetOwnerDocument() != this)
		return nullptr;

	PropertyId property_id = PropertyId::NavUp;
	switch (direction)
	{
	case NavigationSearchDirection::Up: property_id = PropertyId::NavUp; break;
	case NavigationSearchDirection::Down: property_id = PropertyId::NavDown; break;
	case NavigationSearchDirection::Left: property_id = PropertyId::NavLeft; break;
	case NavigationSearchDirection::Right: property_id = PropertyId::NavRight; break;
	}

	// a declared nav-* property decides, as for the arrow keys
	if (const Property* nav_property = current_element->GetLocalProperty(property_id))
		return FindNextNavigationElement(current_element, direction, *nav_property);

	if (current_element == this)
		return FindNextTabElement(this, direction == NavigationSearchDirection::Down || direction == NavigationSearchDirection::Right);

	// positions of this frame, also after a change since the last update
	UpdateDocument();

	const Rectanglef from = GetBorderRectangle(current_element);
	const float infinity = std::numeric_limits<float>::max();
	const Rectanglef everywhere = Rectanglef::FromCorners(Vector2f(-infinity), Vector2f(infinity));

	// first inside the nearest scroll container: a list scrolls to its next item before the focus leaves it
	for (Element* ancestor = current_element->GetParentNode(); ancestor && ancestor != this; ancestor = ancestor->GetParentNode())
	{
		if (!IsScrollContainer(ancestor))
			continue;
		SpatialNavigationResult result;
		SearchSpatialNavigationTarget(result, ancestor, direction, from, current_element, everywhere);
		if (result.element)
			return result.element;
		break;
	}

	SpatialNavigationResult result;
	SearchSpatialNavigationTarget(result, this, direction, from, current_element, everywhere);
	return result.element;
}

} // namespace Rml
