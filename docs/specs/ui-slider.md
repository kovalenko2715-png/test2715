# UI Slider (#1004)

## Goal

The component UI had Scrollbar and Progressbar but no Slider. A port of a Unity game built one from a
Scrollbar and a fill Image and had to find the Scrollbar's `step` and its internal
`needUpdateScrollbar` flag. This spec adds Unity's Slider with Unity's names and value rules. It also
makes a Scrollbar or Progressbar field written from Lua take effect without that flag.

## Scope

In scope:
- a `SliderComponent` with its own GameObject > UI > Slider hierarchy;
- the drag, through the Scrollbar's per-pointer path;
- the editor, Lua, C++ and MCP surfaces;
- the Scrollbar's value API in the guide.

Out of scope (Deviations): keyboard, gamepad and TV navigation (only Buttons are navigation targets,
`docs/mcp/guide/ui.md`) and the Selectable state tints of the Handle.

## Reference

Unity's manual page for the Slider (com.unity.ugui, script-Slider) and the `UnityEngine.UI.Slider`
scripting API: `value`, `minValue`, `maxValue`, `wholeNumbers`, `direction`, `normalizedValue`,
`fillRect`, `handleRect`, `onValueChanged`, `SetValueWithoutNotify`, `interactable`. No code is
copied.

## Requirements

- R1. `SliderComponent` (`engine/core/component/SliderComponent.h`) stores `fillRect`, `handleRect`,
  `direction` (Left To Right, Right To Left, Bottom To Top, Top To Bottom), `minValue` 0,
  `maxValue` 1, `wholeNumbers` false, `value` 0 and `interactable` true. The event
  `onValueChanged(float)` is never saved. It is a new component, so old projects load unchanged and
  there is no version bump.
- R2. Value rules (Unity's `Slider.Set`):
  - the value is clamped to [min, max] (minimum first) and rounded half to even when
    `wholeNumbers` is set;
  - `Slider.value`, `normalizedValue`, `minValue`, `maxValue` and `wholeNumbers` from Lua call
    `onValueChanged` once when the value changed;
  - `setValueWithoutNotify` never calls it;
  - a handler that sets the value again stops when the value is equal.
- R3. Raw writes (the Inspector, `set_properties`, `set_runtime_property`, animation clips,
  `SliderComponent.value` from Lua) are clamped by the next UI update and call nothing. This is
  Unity's `OnValidate`.
- R4. The UI update writes only the anchors of `fillRect` and `handleRect` along the axis, from the
  start to the value and at the value. The other axis spans 0 to 1.
- R5. GameObject > UI > Slider, `create_entity type=slider`, `create_ui type=slider` and Lua
  `Slider(scene)` make Unity's children:
  - Background (Image, the middle half across);
  - Fill Area > Fill (inset 5 at the start and 15 at the end; 10 wide around the value);
  - Handle Slide Area > Handle (inset 10; 20 wide).
  A vertical direction given at creation turns them. Every child leaves the pointer to the Slider
  (`ignoreEvents`).
- R6. Drag: the Slider root takes the press even though it has no Image (`raycastHit`).
  - The drag shares the Scrollbar's per-pointer gesture slot (`UIPointerState::trackDrag`), so a
    mouse and every finger behave the same on every platform. A second pointer cannot take a
    Slider that one already drags.
  - A press on the Handle keeps its offset from the Handle's centre. A press elsewhere jumps the
    value under the pointer.
  - The value maps the pointer over the Handle Slide Area (else the Fill Area, else the root),
    reversed for Right To Left and Bottom To Top.
  - A non-interactable Slider (its own flag or a Canvas Group) takes no drag, and a drag in progress
    stops changing the value when it turns non-interactable.
- R7. Surfaces:
  - the reflection rows (Inspector with undo, `set_properties`, `get_entity`, prefab overrides,
    copy and paste, the cooked format);
  - an animation binding `slider.value` (Unity's `m_Value`);
  - Lua `Slider` and `SliderComponent`, and `SliderDirection`;
  - C++ `REGISTER_SLIDER_EVENT`;
  - the Add Component entry;
  - the Hierarchy menu and icon;
  - the script events list;
  - `create_ui` keys `value`, `min`, `max`, `whole_numbers` and `direction`. A value outside the
    range is refused. The result names `fill` and `handle`.
- R8. Cost when unused: nothing on the GPU. On the CPU, a bit test per UI element in the update and
  in the raycast; the Slider array is never walked.
- R9. The Lua field setters of `ScrollbarComponent` and `ProgressbarComponent` (and of
  `SliderComponent`) raise the component's update flag, and so does an edit of their fields from
  `set_properties`, `set_runtime_property` or undo (`UpdateFlags_UI_Widget`; before, only the
  Inspector did). `needUpdate*` stays readable and writable
  for old scripts, and the guide says it is never needed.

## Acceptance

- AC1 (R2, R3): `UIComponentsTest.SliderValueClampsAndRoundsWholeNumbers` and
  `UIComponentsTest.SliderLuaValueNotifiesOnChangeOnly`.
- AC2 (R4): `UIComponentsTest.SliderDirectionsPlaceFillAndHandle`.
- AC3 (R6): `UIComponentsTest.SliderDragMapsThePointerToTheValue`.
- AC4 (R9): `UIComponentsTest.ScrollbarComponentStepFromLuaMovesTheBar`.
- AC5 (R5, R7): `test_ui_buttons.py::test_slider_created_set_and_dragged_in_play`, with
  screenshots. Also the reflection fixtures (`AllComponents.scene`, the catalog snapshot, the
  re-save goldens) and `RuntimeFields.gen.inc`.

## Deviations

- No navigation and no Handle transitions (Scope).
- Setting `direction` after creation does not turn the children's layout. Unity's Inspector flips it.
  Here a vertical slider is made with its direction.
- The whole Slider rect takes the press. Unity's raycast hits only its graphics, and on touch screens
  the larger target is the better one.
