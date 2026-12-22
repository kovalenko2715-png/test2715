#pragma once

#include "../../Include/RmlUi/Core/ComputedValues.h"
#include "../../Include/RmlUi/Core/PropertyDictionary.h"
#include "../../Include/RmlUi/Core/PropertyIdSet.h"
#include "../../Include/RmlUi/Core/Types.h"
#include <optional>

namespace Rml {

class ElementDefinition;
class FontUnitScope;
class PlainPropertiesIterator;
struct ElementAnimationStyle;
struct TransitionSnapshot;
class AllPropertiesIterator;
enum class RelativeTarget;
enum class RegisteredPropertySyntax : uint8_t;

enum class PseudoClassState : uint8_t { Clear = 0, Set = 1, Override = 2 };
using PseudoClassMap = SmallUnorderedMap<String, PseudoClassState>;

/**
    Manages an element's style and property information.
 */

class ElementStyle {
public:
	/// Constructor
	/// @param[in] element The element this structure belongs to.
	ElementStyle(Element* element);
	~ElementStyle();

	/// Update this definition if required
	void UpdateDefinition();
#ifdef RMLUI_TESTS_ENABLED
	/// The number of UpdateDefinition calls so far, of every element (tests measure selector invalidation with it).
	static int GetNumDefinitionUpdates();
#endif

	/// Sets or removes a pseudo-class on the element.
	/// @param[in] pseudo_class The pseudo class to activate or deactivate.
	/// @param[in] activate True if the pseudo class is to be activated, false to be deactivated.
	/// @param[in] override_class True to activate or deactivate the override state of the pseudo class, for advanced use cases.
	/// @note An overridden pseudo class means that it will act as if activated even when it has been cleared the normal way.
	/// @return True if the pseudo class was changed.
	bool SetPseudoClass(const String& pseudo_class, bool activate, bool override_class = false);
	/// Checks if a specific pseudo-class has been set on the element.
	/// @param[in] pseudo_class The name of the pseudo-class to check for.
	/// @return True if the pseudo-class is set on the element, false if not.
	bool IsPseudoClassSet(const String& pseudo_class) const;
	/// Gets a list of the current active pseudo classes
	const PseudoClassMap& GetActivePseudoClasses() const;

	/// Sets or removes a class on the element.
	/// @param[in] class_name The name of the class to add or remove from the class list.
	/// @param[in] activate True if the class is to be added, false to be removed.
	/// @return True if the class was changed, false otherwise.
	bool SetClass(const String& class_name, bool activate);
	/// Checks if a class is set on the element.
	/// @param[in] class_name The name of the class to check for.
	/// @return True if the class is set on the element, false otherwise.
	bool IsClassSet(const String& class_name) const;
	/// Specifies the entire list of classes for this element. This will replace any others specified.
	/// @param[in] class_names The list of class names to set on the style, separated by spaces.
	void SetClassNames(const String& class_names);
	/// Return the active class list.
	/// @return A string containing all the classes on the element, separated by spaces.
	String GetClassNames() const;
	/// Return the active class list.
	const StringList& GetClassNameList() const;

	/// Sets a local property override on the element to a pre-parsed value.
	/// @param[in] id The ID  of the new property.
	/// @param[in] property The parsed property to set.
	bool SetProperty(PropertyId id, const Property& property);
	/// Sets a local custom property override on the element to a pre-parsed value.
	/// @param[in] name The name of the new property.
	/// @param[in] property The parsed property to set.
	void SetCustomProperty(const String& name, const Property& property);
	/// Sets a local var expression shorthand override on the element to a pre-parsed value.
	/// @param[in] id The shorthand id.
	/// @param[in] property The var shorthand value with Unit::VAR_EXPRESSION.
	void SetVarShorthand(ShorthandId id, const Property& property);
	/// Removes a local property override on the element; its value will revert to that defined in the style sheet.
	/// @param[in] id The ID of the local property definition to remove.
	void RemoveProperty(PropertyId id);
	/// Removes a local custom property override on the element; its value will revert to that defined in the style sheet.
	/// @param[in] name The name of the local custom property to remove.
	void RemoveCustomProperty(const String& name);
	/// Removes a local var shorthand override on the element.
	void RemoveVarShorthand(ShorthandId id);
	/// Replaces the declarations of the element's 'style' attribute (phase 3, CSS semantics): the inline declarations
	/// the previous attribute value set and the new one lacks are removed, the new ones set. Declarations set otherwise
	/// (Element::SetProperty, data bindings) are kept unless the attribute sets the same property.
	void SetStyleAttribute(const PropertyDictionary& properties);
	/// Returns one of this element's properties, with lookup into parents for inherited properties.
	/// @param[in] id The ID of the property to fetch the value for.
	/// @return The value of this property for this element, or the default value if none is declared.
	const Property* GetProperty(PropertyId id) const;
	/// Returns one of this element's properties as GetProperty does, but without the element's own animation layers: the
	/// value its declarations give (CSS's underlying value of an animation).
	const Property* GetUnderlyingProperty(PropertyId id) const;
	/// Returns one of this element's custom properties, with lookup into parents.
	/// @param[in] name The name of the property to fetch the value for (including "--" prefix).
	/// @return The value of this property for this element, or nullptr if no property exists with the given name.
	const Property* GetCustomProperty(const String& name) const;
	/// Returns one of this element's properties.
	/// @param[in] id The ID of the property to fetch the value for.
	/// @return The value of this property for this element, or nullptr if this property has not been explicitly defined for this element.
	const Property* GetLocalProperty(PropertyId id) const;
	/// Returns one of this element's properties, with any variables fully resolved.
	/// @param[in] id The ID of the property to fetch the value for.
	/// @return The value of this property for this element, or nullptr if this property has not been explicitly defined for this element.
	const Property* GetLocalPropertyWithResolvedVariables(PropertyId id) const;
	/// Returns one of this element's custom properties.
	/// @param[in] name The name of the property to fetch the value for (including "--" prefix).
	/// @return The value of this property for this element, or nullptr if this property has not been explicitly defined for this element.
	const Property* GetLocalCustomProperty(const String& name) const;
	/// Returns one of this element's local shorthands.
	/// @param[in]  id The ID of the shorthand to fetch the value for.
	/// @return The value of this property for this element, or nullptr if this property has not been explicitly defined for this element.
	const Property* GetLocalShorthand(ShorthandId id) const;
	/// Returns the local style properties, excluding any properties from local classes.
	const PropertyDictionary& GetLocalStyleProperties() const;

	/// The animation layers (phase 3): the values that running transitions and animations apply over the declared ones
	/// (inline style included), consulted in CSS cascade order: transitions, then animations, then the declarations
	/// (p3-cascade puts !important declarations between transitions and animations). They are set and removed by the
	/// element's animation code, so that it never writes the inline style.
	void SetTransitionProperty(PropertyId id, const Property& property);
	void RemoveTransitionProperty(PropertyId id);
	void SetAnimatedProperty(PropertyId id, const Property& property);
	void RemoveAnimatedProperty(PropertyId id);
	/// The values of the layers, or nullptr when the element has none.
	const PropertyDictionary* GetTransitionProperties() const;
	const PropertyDictionary* GetAnimatedProperties() const;

	/// The computed transition and animation lists (phase 3, p3-animation): built from the transition-* and animation-*
	/// longhands whenever they change; nullptr when the element has no transition or no animation.
	const TransitionList* GetTransitionList() const;
	const AnimationList* GetAnimationList() const;

	/// Called when the element is displayed again after it or an ancestor was 'display: none' (p3-animation): if it has
	/// transitions and @starting-style rules exist, its style is computed again so that it transitions from its starting
	/// style. Returns true if properties were dirtied for that.
	bool RestartTransitionsFromStartingStyle();

	/// Resolves a numeric value with units of number, percentage, length, or angle to their canonical unit (unit-less, 'px', or 'rad').
	/// @param[in] value The value to be resolved.
	/// @param[in] base_value The value that is scaled by the number or percentage value, if applicable.
	/// @return The resolved value in their canonical unit, or zero if it could not be resolved.
	float ResolveNumericValue(NumericValue value, float base_value) const;
	/// Resolves a property with units of number, length, or percentage to a length in 'px' units.
	/// Numbers and percentages are resolved by scaling the size of the specified target.
	float ResolveRelativeLength(NumericValue value, RelativeTarget relative_target) const;

	/// Mark inherited properties dirty.
	/// Inherited properties will automatically be set when parent inherited properties are changed. However,
	/// some operations may require to dirty these manually, such as when moving an element into another.
	void DirtyInheritedProperties();

	// Sets a single property as dirty.
	void DirtyProperty(PropertyId id);

	/// Fork (#275): how many times an element's definition or properties were dirtied, over every document (it wraps).
	/// ElementDocument::UpdateLayoutForRead computes properties only when it moved since its last walk.
	static unsigned int GetStyleChangeCount();
	static void CountStyleChange();

	/// Fork (S93 R31): the computed font size 'text-autosize' fitted, in place of the cascaded one (0: none).
	void SetFontSizeOverride(float size);
	float GetFontSizeOverride() const { return font_size_override; }
	/// Dirties all properties with any of the given units (OR-ed together) on the current element (*not* recursive).
	void DirtyPropertiesWithUnits(Units units);
	/// Dirties all properties with any of the given units (OR-ed together) on the current element and recursively on all children.
	void DirtyPropertiesWithUnitsRecursive(Units units);

	/// Returns true if any properties are dirty such that computed values need to be recomputed
	/// (inline: Element::Update asks for every element on every update)
	bool AnyPropertiesDirty() const { return !dirty_properties.Empty() || !dirty_variables.empty() || !dirty_var_shorthands.empty(); }

	/// Resolves variables and var expression shorthands for a single property taken from a keyframe block.
	/// @param[in] id The property being resolved.
	/// @param[in] property The property value to resolve, sourced from the keyframe block.
	/// @param[in] block_properties The properties of the keyframe block being processed.
	/// @param[in,out] block_substituted_shorthands Lazily populated cache of expanded shorthands for the current block.
	/// @param[out] variable_dependencies The set of variables referenced during resolution. Can be reused to avoid allocations.
	/// @param[out] property_storage Backing storage for a resolved property, the returned result may point to this.
	/// @return The resolved property, or nullptr on failure.
	const Property* ResolveKeyFrameProperty(PropertyId id, const Property* property, const PropertyDictionary& block_properties,
		std::optional<PropertyDictionary>& block_substituted_shorthands, SmallUnorderedSet<String>& variable_dependencies,
		Property& property_storage);

	/// Turns the local and inherited properties into computed values for this element. These values can in turn be used during the layout procedure.
	/// Must be called in correct order, always parent before its children.
	PropertyIdSet ComputeValues(Style::ComputedValues& values, const Style::ComputedValues* parent_values,
		const Style::ComputedValues* document_values, bool values_are_default_initialized, float dp_ratio, Vector2f vp_dimensions);

	const Property* GetSpecifiedProperty(PropertyId id) { return GetSpecifiedProperty(GetPropertySources(), id).property; }
	const Property* GetSpecifiedCustomProperty(const String& name) { return GetSpecifiedCustomProperty(GetPropertySources(), name).property; }
	const Property* GetSpecifiedShorthand(ShorthandId id) { return GetSpecifiedShorthand(GetPropertySources(), id).property; }

	/// Returns an iterator for iterating the plain local properties of this element.
	/// Note: Modifying the element's style invalidates its iterator.
	PlainPropertiesIterator Iterate() const;
	/// Make an iterator for all properties including custom and shorthand properties.
	UniquePtr<AllPropertiesIterator> IterateAll(Element* filter_inherited_by) const;

	static void Initialize();
	static void Shutdown();

private:
	float font_size_override = 0.f;
	struct AnimationLayers {
		PropertyDictionary transition_properties;
		PropertyDictionary animated_properties;
	};
	struct PropertySources {
		Element* element;
		const ElementDefinition* definition;
		const PropertyDictionary& inline_properties;
		const AnimationLayers* animation_layers = nullptr;
	};
	// The custom property where the last var() cycle closed, while custom properties are registered (fork, phase 5): every
	// custom property resolved on the way back to it is in the cycle (a registered one is invalid at computed-value time,
	// an unregistered one the guaranteed-invalid value); it is cleared when the resolution gets there.
	static String registered_cycle_root;
	// While set, the property lookups through ancestors are of their declarations only, without animation layers: the
	// after-change values of transitions (GetDeclaredValue), so that the registered custom properties var() reads are
	// taken without the animation layers of the element's ancestors too (fork, phase 5).
	static bool declared_only;
	struct DirtyPropertiesRef {
		PropertyIdSet& properties;
		const UnorderedSet<String>& variables;
		const UnorderedSet<ShorthandId>& var_shorthands;
	};
	struct PropertyElementPair {
		const Property* property = nullptr;
		Element* element = nullptr;
	};

	PropertySources GetPropertySources() const;
	DirtyPropertiesRef GetDirtyPropertiesRef();

	void DirtyProperties(const PropertyIdSet& properties);

	const Property* ResolveVariables(PropertyId id, const Property* property, SmallUnorderedSet<String>& variable_dependencies,
		Property& property_storage) const;

	void ComputeValue(Style::ComputedValues& values, float dp_ratio, Vector2f vp_dimensions, float font_size, float document_font_size,
		bool& dirty_font_face_handle, PropertyId id, const Property* p);

	// Values (p3-values, ElementStyleValues.cpp): hooks of ComputeValues. Each property's 'currentcolor' is replaced by
	// this element's color (in 'color' itself the parent's), which is computed at the first one ('color_computed'); the
	// properties holding one are reported changed with the color. 'bolder'/'lighter' are replaced by the weight they
	// compute to from the parent's.
	void ComputeColor(Style::ComputedValues& values, const Style::ComputedValues* parent_values);
	const Property* ResolveValueKeywords(PropertyId id, const Property* property, Style::ComputedValues& values,
		const Style::ComputedValues* parent_values, bool& color_computed, Property& current_color_storage);
	// After the font face is known: 'ch' and 'ex' lengths are computed again against it when it changed. Their pass over
	// the properties is made only when one of the properties ComputeValues computed may hold them ('any_font_face_candidates',
	// FontFaceCandidateUnits), or with animation layers (their values may have changed since).
	void ComputeFontRelativeValues(Style::ComputedValues& values, FontUnitScope& font_unit_scope, FontFaceHandle previous_font_face,
		FontFaceHandle loop_font_face, float dp_ratio, Vector2f vp_dimensions, float font_size, float document_font_size,
		Property& property_storage, bool any_font_face_candidates);
	// The units of a specified value that may hold 'ch' or 'ex'.
	static Units FontFaceCandidateUnits()
	{
		return Unit::CH | Unit::EX | Unit::VAR_EXPRESSION | Unit::SHORTHAND_PLACEHOLDER | Unit::STYLE_VALUE
#ifdef RMLUI_MATH_EXPRESSIONS
			| Unit::CALCULATION
#endif
			;
	}

#ifdef RMLUI_MATH_EXPRESSIONS
	Units GetMutableUnitDependencies(const Property& property) const;
	Units GetResolvedUnitDependencies(PropertyId id) const;
	void UpdateResolvedUnitDependencies(PropertyId id, const Property& specified_property, const Property* resolved_property);
	void EraseResolvedUnitDependencies(PropertyId id);
#endif

	static const Property* GetLocalProperty(PropertyId id, const PropertyDictionary& inline_properties, const ElementDefinition* definition,
		const AnimationLayers* animation_layers = nullptr);
	static const Property* GetLocalCustomProperty(const String& name, const PropertyDictionary& inline_properties,
		const ElementDefinition* definition);
	static const Property* GetLocalShorthand(ShorthandId id, const PropertyDictionary& inline_properties, const ElementDefinition* definition);

	// Specified property: The property value before being computed. Includes the cascade, excludes variable substitution.
	static PropertyElementPair GetSpecifiedProperty(const PropertySources& sources, PropertyId id);
	// The declaration a CSS-wide keyword of the element's property stands for (phase 3, cascade): the parent's
	// specified property for 'inherit', the user-agent declaration for 'revert', the property's initial value (with no
	// element) for 'initial'; 'unset' is one of 'inherit' and 'initial'.
	static PropertyElementPair ResolveSpecifiedKeyword(const PropertySources& sources, PropertyId id, const Property& keyword_property);
	// The same for computing values: a null property when the element computes the value as if nothing were declared
	// (the initial value of a non-inherited property, the parent's value of an inherited one); else the declaration to
	// compute and the element whose font size and variables it is computed with (null: this element).
	struct ComputedKeyword {
		const Property* property = nullptr;
		Element* element = nullptr;
		bool explicit_inherit = false; // a non-inherited property set to 'inherit' (directly or through 'unset')
	};
	ComputedKeyword ResolveComputedKeyword(PropertyId id, const Property& keyword_property) const;
	// The local property of an inherited property for the computed-value pre-passes, with its CSS-wide keyword resolved
	// (null: the parent's value).
	const Property* GetLocalPropertyForCompute(PropertyId id) const;
	static PropertyElementPair GetSpecifiedCustomProperty(const PropertySources& sources, const String& name);
	static PropertyElementPair GetSpecifiedShorthand(const PropertySources& sources, ShorthandId id);

	// Registered custom properties (fork, phase 5): var(--name) of a registered name substitutes the computed value of the
	// property on the element of 'sources' (its animated value, else the inherited one for 'inherits: true', else the
	// initial value; a value invalid at computed-value time is 'unset'), serialized: numbers in their shortest form, lengths
	// in px, angles in deg, times in s, colors as #rrggbbaa. False for the guaranteed-invalid value.
	static bool SubstituteRegisteredProperty(const PropertySources& sources, PropertyId id, SmallUnorderedSet<String>& variable_dependencies,
		SmallUnorderedSet<String>& cycle_chain, String& result);
	// A registered property's value in computed form for the element: lengths in px, angles in deg, integers rounded.
	static Property ComputedRegisteredValue(const Property& property, RegisteredPropertySyntax syntax, Element* element);
	static String SerializeRegisteredValue(const Property& computed, RegisteredPropertySyntax syntax);
	// The local property of an element, without animation layers while the lookups are of declarations only.
	static const Property* GetLocalPropertyOf(Element* element, PropertyId id);
	// The property sources of an element, without animation layers while the lookups are of declarations only.
	static PropertySources GetLookupSources(Element* element);

	enum class SubstitutionResult { Substituted, NoVariablesFound, Error };
	static SubstitutionResult SubstituteVariableOnce(const PropertySources& sources, const String& value,
		SmallUnorderedSet<String>& variable_dependencies, SmallUnorderedSet<String>& cycle_chain, String& result);
	static bool SubstituteVariables(const PropertySources& sources, String value, SmallUnorderedSet<String>& variable_dependencies,
		SmallUnorderedSet<String>& cycle_chain, String& result);

	static const Property* ResolveVariables(const PropertySources& sources, const PropertyDictionary& substituted_shorthands, PropertyId id,
		const Property* property, SmallUnorderedSet<String>& variable_dependencies, Property& property_storage);
	static const Property* ResolveVariablesWithShorthandExpansion(const PropertySources& sources, PropertyId id, const Property* property,
		std::optional<PropertyDictionary>& substituted_shorthands, SmallUnorderedSet<String>& variable_dependencies, Property& property_storage);

	static void ExpandVarShorthands(PropertyDictionary& out_substituted_shorthands, const PropertySources& sources,
		std::optional<DirtyPropertiesRef> dirty_properties);

	// Rebuilds the computed transition and animation lists when their longhands are among the dirty properties.
	void UpdateAnimationLists(const PropertyIdSet& dirty);

	// -- Transitions on any change of a computed value (p3-animation, ElementTransitions.cpp) --
	struct ComputeContext {
		Style::ComputedValues& values;
		const Style::ComputedValues* parent_values;
		const Style::ComputedValues* document_values;
		float dp_ratio;
		Vector2f vp_dimensions;
	};
	// Registered custom properties (fork, phase 5), the parts of ComputeValues for them: a dirty registered property is a
	// changed variable of the element (also an em length after a font-size change); after the transitions, the properties
	// whose var() read a registered property a transition applies now are computed again; the names are not passed on.
	void NoteDirtyRegisteredProperties();
	void NoteEmRegisteredProperties();
	void RecomputeRegisteredDependents(const ComputeContext& context, float font_size, float document_font_size, bool& dirty_font_face_handle);
	void ForgetRegisteredDirtyVariables();

	// Pre-pass of 'font-size' or 'line-height': the value to compute instead of the declared one (a transition's start
	// value) if a transition starts or stops, else nullptr.
	const Property* TransitionPrePass(PropertyId id, const ComputeContext& context);
	// After the main loop: starts and updates the transitions of the changed properties, and computes the values they
	// apply now; when registered custom properties are among them (TransitionSnapshot::registered_applied), the properties
	// whose var() read them are computed again (fork, phase 5).
	void TransitionChangedProperties(const ComputeContext& context, const PropertyIdSet& dirty, float font_size, float document_font_size,
		bool& dirty_font_face_handle);
	// Before the definition changes: keeps the before-change values of the changed properties the element has none for.
	void CaptureBeforeChangeValues(const PropertyIdSet& changed_properties, const ElementDefinition* new_definition);
	// One property: compares its declared value with the before-change value and starts, reverses or cancels its
	// transition. Returns true if the computed value is now 'applied'.
	bool TransitionProperty(PropertyId id, bool first_style, bool displayed, const ComputeContext& context, Property& applied);
	// The property's value from the declarations of the element and, for inherited properties, of its ancestors, without
	// any animation layer: the after-change value.
	const Property* GetDeclaredValue(PropertyId id, Property& storage) const;
	// The font size of the element's (and its ancestors') declarations, without their transitions and animations.
	float GetDeclaredFontSize(const ComputeContext& context) const;
	// A property in computed form: relative lengths resolved to px, so that a change of font size or viewport is a change.
	Property ComputedForm(PropertyId id, const Property& property, const ComputeContext& context) const;
	// The value of a property in the element's starting style (@starting-style), or nullptr if it gives none.
	const Property* GetStartingStyleValue(PropertyId id, Property& storage);
	// The element's definition with its @starting-style rules (nullptr if they change nothing), kept in the snapshot.
	const ElementDefinition* GetStartingStyleDefinition();

	// Element these properties belong to
	Element* element;

	// The list of classes applicable to this object.
	StringList classes;
	// This element's current pseudo-classes.
	PseudoClassMap pseudo_classes;

	// The definition of this element, provides applicable properties from the stylesheet.
	SharedPtr<const ElementDefinition> definition;
	// Any properties that have been overridden in this element.
	PropertyDictionary inline_properties;
	// An important declaration was set inline (not cleared when it is removed): the cascade then compares the inline
	// style with the definition by importance (Cascade.h).
	bool inline_important = false;
	// Properties computed from shorthands with variables, here resolved.
	PropertyDictionary expanded_shorthands;
	// Values of running transitions and animations (most elements have none).
	UniquePtr<AnimationLayers> animation_layers;
	// The computed transition and animation lists (p3-animation; elements without transition or animation have none).
	UniquePtr<ElementAnimationStyle> animation_style;
	// The after-change values of the properties the element transitions (p3-animation).
	UniquePtr<TransitionSnapshot> transition_snapshot;

	// What the 'style' attribute declared last (allocated with the first attribute), see SetStyleAttribute.
	struct StyleAttributeDeclarations {
		PropertyIdSet properties;
		StringList custom_properties;
		Vector<ShorthandId> var_shorthands;
	};
	UniquePtr<StyleAttributeDeclarations> style_attribute;

	// The non-inherited properties this element declares as 'inherit' (allocated when there are any): they follow the
	// parent's values when those change (phase 3, cascade).
	UniquePtr<PropertyIdSet> explicit_inherit;

	PropertyIdSet dirty_properties;
	// The element had a themed box when its values were last computed (fork, P4-G12).
	bool themed_box = false;
	// Its font-size, line-height held var() when they were last computed (fork, phase 5): a changed variable then makes
	// the pre-passes compute them.
	bool var_font_size = false;
	bool var_line_height = false;
	UnorderedSet<String> dirty_variables;
	UnorderedSet<ShorthandId> dirty_var_shorthands;
#ifdef RMLUI_MATH_EXPRESSIONS
	UniquePtr<UnorderedMap<PropertyId, Units>> resolved_unit_dependencies;
#endif
};

} // namespace Rml
