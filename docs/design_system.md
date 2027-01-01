# Design system for the optional UI

**Design target.** Built since 2026-12-23 and in development, with nine presets in two densities ([what works today](public_api.md#ui)):

- **Containers:** window, group, row, check row, columns, scroll area, popup, dialog and menu.
- **Controls:** button, check box, toggle, radio, list, keyed table, combo, tabs, navigation list, tree row, menu item, slider, range slider, stepper, text field, color field, shortcut field.
- **Display:** label, section, badge, progress, plot, empty space, tooltip, notification.
- **Colors:** `azure` remains the default, with lighter surfaces and headers than the other seven dark presets. It and `light` keep the palette surfaces (`m_lifted`). Only `light` opts into dark marks and status colors (`m_light`).

This page describes how they should look and behave, not what has been verified ([what has run](testing.md#ui-cases)). The [standalone test card](../exe_demo/winmain.cpp) deliberately shows bright colors, red measurement boxes and clipping boundaries. It is a rendering diagnostic, not the default desktop interface. What is still open is in [P10–P14](roadmap.md).

Offer a restrained modern desktop default, **not a required look**. A caller must be able to use the renderer without any widget, theme, effect or animation code. Preserve the identity of existing applications; do not redesign unrelated screens while improving a control.

## Who decides what

| Responsibility | Contract for the optional UI |
| --- | --- |
| Application | Owns values, labels, editing buffers and actions. Supplies stable keys for repeated, sorted or virtualized items. Can choose a theme, override individual properties, place items manually or replace their drawing entirely. |
| Interaction | A per-context layer uses stable scoped IDs, not visible labels or changing row indices. It resolves eligibility, hit testing, hover, capture, focus, navigation and popup order. Report activation, value changes and input consumption separately from drawing. |
| Layout | Measure, then arrange rows, columns, groups and inline children. Share the resulting rectangles, transforms, scroll offsets and effective clips with input and rendering. Manual placement uses the same routing rules. |
| Appearance | A painter receives bounds, value, interaction state and the resolved style. It draws through FlashGUI. It does not poll input, mutate values, set focus or implement another hit test. A custom control can reuse standard behavior with a completely different painter. |

For example, a volume slider can be painted as a thin track or a segmented meter. Both must expose the same range, current value, drag capture, keyboard step, cancel behavior and focus indication. Replacing the painter must not change the sequence of value changes.

Keep interaction and animation state bounded. Detect ID collisions, remove expired state and cancel capture when a control disappears, becomes disabled or loses its input scope. Interrupted frames and focus loss must not leave a pressed control, pending shortcut or orphaned popup. Contexts must not share active IDs, focus or style stacks.

## Theme and visual hierarchy

Resolve visual properties from the context theme, then enclosing scoped overrides; one item gets its own by a scope around it. Restore the previous style when a scope ends, including on interruption. Make **all** visual choices customizable: color and opacity, type, spacing, density, control metrics, borders, radii, focus marks, state cues, icons, effects and motion. Use semantic roles such as `surface_panel`, `text_primary` and `focus_ring` rather than literal colors in behavior code. These three are roles of `ui_color` in [ui_style.h](../flashgui/include/flashgui/ui_style.h). The measurements below are starting points; `s_ui_metrics` there has the ones in use.

- **Surfaces:** dark canvas, slightly lighter group or panel, inset fields, distinct popup surface. Separate planes with small luminance steps and thin edges rather than stacked shadows. Use one consistent family of rounded corners. Reserve a subtle accent for the primary action, selection, progress and focus; make warning and error meanings distinct from selection.
- **Typography:** establish hierarchy with size, weight, contrast and whitespace. A window title leads, group headings organize, labels and values carry the task, and secondary text explains. Keep units next to values and align numeric columns on a common edge. Use legible type rather than icons for ordinary instructions.
- **Density:** compact, not cramped. Use a common row height and baseline for neighboring controls. Put related controls closer together than unrelated groups. Keep hit areas comfortable even when the visible check or thumb is small.

Suggested starting scale in logical units at 96 DPI, to be evaluated on rendered examples:

| Role | Starting point |
| --- | --- |
| Title / group / label / helper | 18 semibold / 14 semibold / 14 regular / 12 regular; grow line boxes with the actual font metrics |
| Spacing | 4 within a tight pair, 8 between controls, 12 panel inset, 16 between groups |
| Row | 28 minimum height, 8 horizontal padding; allow text and focus marks to expand it |
| Edges | 1 thin border, 4 control radius, 6 container radius; reserve room for a distinct 2-unit focus outline |

Avoid excessive glass, gradients and glow, heavy shadows, oversized controls, inconsistent radii, unnecessary icons, distracting movement, visual clutter and expensive effects with negligible benefit. A default control must remain legible and complete with effects off. A style change must not reset values or focus. Invalidate layout for changed metrics, not a color-only change.

## Layout and inline composition

Use measured content, fixed and flexible columns with explicit minimum and maximum sizes. Align labels to one leading edge, controls to a second and values/actions to a trailing edge. Center small marks against the text line, not a particular glyph's ink. Reserve width for the widest formatted value so neighbors do not move during a drag. Reuse actual text measurement; allow for ascenders, descenders, accents and overhang. The current [text path](rendering_contracts.md) has limited glyph coverage; `?` substitution is not successful localization.

For a compact settings panel, arrange the following as rows, not as one combined button:

```text
Appearance
Tint       [color swatch]  [color value]   [checked]
Opacity    [slider      ]  [75 %]          [checked]
Mode       [Balanced           v]          [checked]
Shortcut   [Ctrl + K]      [Clear]         [checked]
```

**The check box stands at the right end of its row** (owner, 2026-12-23), the label at the left. A row without other controls reacts over its whole width.

The checkbox and its label share one action. The picker, slider, combo, keybind and clear button have their own IDs, focus stops and hit areas. Clicking one must not also toggle the checkbox. If a setting governs its secondary controls, preserve their values while disabled and make that dependency visible. On narrow layouts, wrap secondary controls below their label or stack the row before shrinking the hit areas or hiding the value. Keep the associated label and logical navigation order intact.

Scale logical dimensions and typography together. Keep fractional layout until the pixel boundary, snap shared edges consistently and distribute rounding so the last column meets its container. Apply the same conversion to hits and clips. Today the draw API typically takes integer pixel positions; automatic DPI layout is a goal, not an existing renderer service. Intersect nested clips, scroll focused children into view and pass residual wheel movement to the parent at a scroll limit. Keep keyboard focus attached to item identity across reordering or virtualization.

## State, routing and controls

Selection and validation describe the value. Hover, press and focus describe interaction. They can coexist: a checked box remains checked while pressed, and a focused invalid field needs both cues.

| State | Feedback and behavior |
| --- | --- |
| Rest / selected | Stable surface and border. Indicate a persistent value with a check, filled track, selected marker or text, not hue alone. |
| Hovered | Immediate, modest increase in contrast for the topmost eligible target. No layout shift or stolen keyboard focus. |
| Active / captured | Stronger pressed surface or thumb. Keep routing a drag to its owner outside the bounds; release or cancel exactly once. Press feedback takes precedence over hover. |
| Focused | A distinct outline, shown once the focus was moved or used with the keyboard (2026-12-23). A press sets the focus without it, the next Tab or arrow key shows it. It then remains visible during hover, selection and editing. Do not draw it outside a parent clip or let a border change move the control. |
| Disabled | Suppress interaction, capture and hover/press feedback, skip normal traversal and retain readable labels and values. Move stranded focus to a valid neighbor. |
| Error / pending / success | State the condition in text near its subject with a distinct secondary cue. Preserve focus and explain recovery; don't replace an error with a transient color flash. |

- **Windows and group boxes:** give the active window a clear title and stacking order. Group related rows under a quiet heading with consistent insets and a thin border or subtle surface change. Avoid repeated boxes within boxes. A collapsible heading needs a visible state and keyboard operation.
- **Buttons:** use a short verb label, a restrained accent for the main action and quieter secondary surfaces. Activate once on a valid release or keyboard action (Space/Enter), not on both press and release. Dragging off and releasing cancels a normal button.
- **Checkboxes, toggles and radios:** put the box at the right end of a settings row by default, or use `leading_checkbox` to keep a short option beside its mark. Use an unmistakable mark, distinct mixed state when supported and a clickable label. Space toggles a focused checkbox. Use arrows within a mutually exclusive group. Distinguish a persistent choice from a momentary command.
- **Sliders and fields:** pair a slim track and visible thumb with a readable value and units. Support arrows for steps and Home/End for limits. Clamp to the range; don't require precise pointer dragging for a precise value. For text editing, distinguish selection, caret, composition, commit and cancel. Keep hints separate from persistent labels.
- **Combos and popups:** show the current choice and an opening affordance. Size and place the list within available space; scroll long lists. Distinguish the highlighted candidate from the committed selection. Arrows navigate, Enter commits, Escape cancels and restores focus. Dismiss outside clicks without also activating an obscured control.
- **Color and keybind controls:** pair a swatch with an editable value, not color alone. Make shortcut capture explicit and visible, distinguish a conflict from an accepted binding and let Escape cancel without firing an application shortcut.
- **Navigation:** Tab and Shift+Tab follow logical reading order. Use arrows within lists, tabs and menus. Resolve window order and the top eligible popup before ordinary controls; trap traversal only in the active modal. Escape closes the innermost dismissible surface, restoring the opener or a valid fallback. Report consumed input to the host.
- **Status and help:** keep persistent status in a stable location. Give warnings and errors concise text and a recovery action where useful. Tooltips should work on focus as well as hover and must not carry essential instructions alone. Bound and dismiss notifications without stealing focus.

## Motion and acceptance

Keep transitions short and smooth. For example, start with 100 ms for a hover tint; never delay activation, hit testing or the focus indicator. Use elapsed time, not frame counts. Interrupt or reverse from the displayed value without jumping. A global motion-off setting must settle active transitions immediately, including on reduced-motion configurations. Remove inactive tracks; avoid continuous decorative work on idle frames.

For the proposed default theme, use these **review targets**, not claims of accessibility certification:

1. Measure final composited contrast on each surface and state. Aim for at least 4.5:1 for normal text and 3:1 for marks and focus against adjacent colors. **Borders of fields and lists are exempt**: they are about 1.2 to 1.4:1, and
   the pointer and the keyboard focus make them stand out. Empty check boxes and radio buttons are easier to find: they have about 1.9:1, and more than 3:1 under the pointer. A program that needs more overrides `border_control`, `border_check` and `border_check_hot`. Text of disabled controls has 2.9 to 3.5:1. Inspect a grayscale view and an alternate high-contrast theme; color must not be the only cue.
2. Complete the same task by keyboard alone and by pointer. Verify visible, unobscured focus, no keyboard trap, single activation, cancellation and recovery after focus loss. Check that a custom painter produces the same interaction trace. Verify labels, roles, values and state with any accessibility integration separately; pixels do not prove assistive-technology support.
3. Inspect narrow and wide panels at 100%, 125%, 150% and 200% scaling, increased text size and long labels. Check for clipped focus, cut-off text, drifting baselines, gaps, overlap and hits outside the visible clip. Try disabled and disappearing controls during drag and popup interaction.
4. Compare normal, reversed and disabled motion, including equal elapsed times at different frame rates. Switch themes and unwind nested overrides while a control is focused. Check idle allocations and active transition cost per [performance](performance.md).
5. Follow the [visual test procedure](testing.md) on both backends. Inspect actual window captures with Vision, exercise the controls, correct defects, repeat and close the applications. Use a dedicated UI fixture when the controls exist; a mockup or the current test card alone cannot verify them.
