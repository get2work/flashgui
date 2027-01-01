# The UI guide

`flashgui/ui.h` is an immediate-mode UI above the renderer: you call your controls every frame, your values stay in your
variables, and a program that does not include it links none of it.

**Status: in development.** Tested mainly with a recording backend, on a graphics device only in part
([what has run](testing.md#ui-cases)). The new [keyed tables](#keyed-tables) and [plots](#plots) have recording checks only. Every name and signature is in the
[public API](public_api.md#ui) and in [ui.h](../flashgui/include/flashgui/ui.h);
[ui_demo](../ui_demo/gallery.h) shows all controls. On [Graphics](../ui_demo/page_graphics.cpp), tilt the indexed landscape over a gradient and shadow, or drag the knot to orbit, right-drag or Shift-drag to pan, use the wheel to zoom and hover to identify a face. The effects and model preview produce CPU images, not GPU render targets. The examples assume C++17, a Unicode build and static linking as in
[build](build.md). Functions such as `save` are yours.

- [A settings window](#a-settings-window) · [Inside your own renderer](#inside-your-own-renderer) · [Frame rules](#frame-rules)
- [Keys and ids](#keys-and-ids) · [Results and saving](#results-and-saving) · [Controls](#controls) · [Layout](#layout)
- [Popups, menus and dialogs](#popups-menus-and-dialogs) · [Notices and tooltips](#notices-and-tooltips) · [Keyboard](#keyboard)
- [Custom styles and scale](#themes-scale-and-density) · [Your own controls](#your-own-controls) · [Batches and icons](#batches-and-icons) · [Performance](#performance)
- [Known limits](#known-limits) · [Coming from ImGui](#coming-from-imgui) · [Common mistakes](#common-mistakes)

## A settings window

A complete program: one window of the library, one UI window in it. First the UI. `settings` is all the state there is.

<!--code:settings-->
```cpp
struct s_settings {
	bool m_animate = true;
	bool m_window_open = true;
	float m_volume = 75.f;
	int m_quality = 1;
	std::string m_name = "Ada";
	fgui::s_rectf m_window = fgui::s_rectf::from_extent({ 40.f, 40.f }, { 420.f, 300.f });
};

void save(const s_settings& settings); // yours

static void draw_settings(fgui::c_ui_context& ui, s_settings& settings) {
	fgui::s_ui_window_desc desc;
	desc.m_placement = &settings.m_window;
	desc.m_open = &settings.m_window_open;
	if (auto window = ui.window("settings", "Settings", desc)) {
		if (auto group = ui.group("general", "General")) {
			bool edited = false;
			edited |= ui.text_field("name", "Name", settings.m_name).m_committed;
			edited |= ui.checkbox("animate", "Animate", settings.m_animate).m_committed;
			edited |= ui.slider("volume", "Volume", settings.m_volume, { 0.f, 100.f, 1.f, " %" }).m_committed;
			edited |= ui.combo("quality", "Quality", settings.m_quality, { "Draft", "Normal", "Best" }).m_committed;
			if (edited)
				save(settings);
		}
	}
}
```
<!--/code-->

Then the frame loop. The order is `render->begin_frame`, `ui.begin_frame`, your windows, `ui.end_frame`,
`render->end_frame`.

<!--code:standalone-->
```cpp
static LPCWSTR cursor_id(fgui::ui_cursor cursor) {
	switch (cursor) {
	case fgui::ui_cursor::hand: return IDC_HAND;
	case fgui::ui_cursor::text: return IDC_IBEAM;
	case fgui::ui_cursor::resize: return IDC_SIZENWSE;
	default: return IDC_ARROW;
	}
}

static void run(s_settings& settings) {
	fgui::c_ui_context ui; // one per window, kept across frames
	auto last = std::chrono::steady_clock::now();

	for (;;) {
		MSG msg{};
		while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
			if (msg.message == WM_QUIT)
				return;
			TranslateMessage(&msg);
			DispatchMessageW(&msg); // the library's window feeds fgui::input itself
		}
		if (!fgui::is_window_alive() || fgui::is_device_lost())
			return;

		const auto now = std::chrono::steady_clock::now();
		fgui::render->begin_frame();
		ui.begin_frame(*fgui::render, std::chrono::duration<float>(now - last).count());
		last = now;
		draw_settings(ui, settings);
		ui.end_frame();

		const auto& output = ui.output(); // valid until the next ui.begin_frame
		if (output.m_lost_id)
			save(settings); // an edit ended without m_committed
		fgui::window->set_cursor(cursor_id(output.m_cursor));

		// end_frame then waits until the picture changes or a message comes
		fgui::render->redraw_after(output.m_redraw_after);
		fgui::render->end_frame();

		// after a long wait for the gpu, standalone dx12 draws again only through this call
		if (!fgui::try_recover() && fgui::get_context_status().m_state == fgui::context_state::terminal)
			return;
	}
}

int main() {
	// before the first window, or windows stretches the picture on a scaled monitor
	SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
	if (!fgui::initialize())
		return 1;
	fgui::render->use_window_dpi();

	int result = 0;
	try {
		s_settings settings;
		run(settings);
	} catch (...) {
		fgui::render->abandon_frame();
		result = 1;
	}

	if (fgui::is_device_lost())
		Sleep(1000); // software adapter: queued work may still run
	fgui::render->wait_for_gpu();
	fgui::render.reset();
	fgui::window.reset();
	return result;
}
```
<!--/code-->

- **Input** needs nothing from you here: the library's window pushes its messages into `fgui::input`.
- **Elapsed time** is the real time since the last `ui.begin_frame`, also after a long sleep. It drives fades, tooltips,
  notices and the caret.
- **`m_redraw_after`** says how long the picture stays as it is without input: `0` draw again, positive wait for a message
  but at most that long, negative wait for a message. In a window of the library `redraw_after` does that, and draws three
  frames after each message, because a control can change what lies above it. For a window or loop of your own see
  [frame rate and slowdown](public_api.md#frame-rate-and-slowdown).
- **Draw every frame instead** if you prefer: leave out `redraw_after`. `fgui::set_max_fps` sets a limit.
- What you draw before `ui.begin_frame` lies below the UI, what you draw after `ui.end_frame` above it.

## Inside your own renderer

In [hosted mode](hosted_rendering.md) you own the device, the window and `Present`. This is D3D11; include
`<flashgui_dx11.h>`. You pump your own messages, and `c_win32_input` copies them into the context's input.

<!--code:hosted-->
```cpp
struct s_overlay {
	fgui::c_context m_context;
	fgui::c_ui_context m_ui;
	std::unique_ptr<fgui::c_win32_input> m_input;
	std::chrono::steady_clock::time_point m_last = std::chrono::steady_clock::now();
	s_settings m_settings;
};

bool start_overlay(s_overlay& overlay, ID3D11Device* device, ID3D11DeviceContext* immediate, HWND window) {
	fgui::s_hosted_dx11_config config;
	config.m_device = device;
	config.m_context = immediate;
	if (!fgui::initialize_hosted(overlay.m_context, config))
		return false;

	// no window is bound in hosted mode, so the scale is yours to set
	overlay.m_context.get_renderer()->set_dpi_scale(static_cast<float>(GetDpiForWindow(window)) / 96.f);
	overlay.m_input = std::make_unique<fgui::c_win32_input>(window, overlay.m_context.get_input());
	return overlay.m_input->capture_input(true);
}

// after your scene, before your Present. false: no ui in this frame
bool draw_overlay(s_overlay& overlay, ID3D11RenderTargetView* target, UINT width, UINT height) {
	fgui::s_hosted_dx11_frame frame;
	frame.m_target = target;
	frame.m_width = width;
	frame.m_height = height;
	if (!fgui::begin_frame_hosted(overlay.m_context, frame))
		return false; // skipped or failed: no frame is open, so do not run the ui

	fgui::c_renderer& renderer = *overlay.m_context.get_renderer();
	try {
		const auto now = std::chrono::steady_clock::now();
		overlay.m_ui.begin_frame(renderer, std::chrono::duration<float>(now - overlay.m_last).count());
		overlay.m_last = now;
		draw_settings(overlay.m_ui, overlay.m_settings);
		overlay.m_ui.end_frame();
	} catch (...) {
		renderer.abandon_frame();
		return false;
	}

	const auto& output = overlay.m_ui.output();
	if (output.m_lost_id)
		save(overlay.m_settings);
	// keeps the ui's input away from the host's window procedure
	overlay.m_input->block_input(output.m_wants_mouse, output.m_wants_keyboard);
	return static_cast<bool>(fgui::end_frame_hosted(overlay.m_context));
}

bool stop_overlay(s_overlay& overlay) {
	if (overlay.m_input && !overlay.m_input->capture_input(false))
		return false; // the window can still call into this code: keep it loaded
	overlay.m_input.reset();
	return static_cast<bool>(fgui::shutdown_hosted(overlay.m_context));
}
```
<!--/code-->

- **Skipped frames.** If `begin_frame_hosted` does not return `ok`, no frame is open: do not run the UI. The input waits for
  the next frame.
- **Input.** `output().m_wants_mouse` and `m_wants_keyboard` say what the UI takes. Pass them to `block_input` as above, or,
  if you read `c_input::events()` yourself, ask `ui.event_used(index)` for each event.
- **Mouse capture:** `set_mouse_capture(true)` on your `c_win32_input` keeps the mouse while a button is held. It is off by
  default, and then a drag ends when the mouse comes back without the button. A window that calls `SetCapture` itself keeps
  its own way.
- **Cursor:** answer `WM_SETCURSOR` from `output().m_cursor`.
- **D3D12** uses the same UI calls; the frame has a ticket that you report, see the
  [hosted example](hosted_rendering.md).

## Frame rules

- Run the UI in **every open renderer frame, also in one that draws nothing** (a minimized window), or it misses a release.
- `ui.begin_frame` hands this frame's events to the controls of the **last** frame: a click lands on what the user saw, and a
  new control takes its first press one frame after it appeared.
- `output()` is valid from `ui.end_frame` to the next `ui.begin_frame`.

| `s_ui_output` | Meaning |
| --- | --- |
| `m_wants_mouse` | the pointer is over the UI or held by it, or a popup is open |
| `m_wants_keyboard` | a control has the focus, or a popup is open |
| `m_wants_text` | a text field is being edited |
| `m_cursor` | the cursor to show |
| `m_redraw_after` | seconds until the UI looks different without input |
| `m_lost_id` | not 0: a drag or edit ended because its control was not called |

- Keep one `c_ui_context` per window, for as long as the window. It owns no GPU object and none of your values, and keeps
  neither the renderer nor the input between frames.
- Serialize all calls with the renderer.
- Texts and lists are read during the call only, so temporaries are fine. A painter, its user pointer and the clipboard's
  user pointer must stay valid as long as they are set.
- `ui.end_frame` can throw `std::bad_alloc`. After any exception inside the frame call `renderer.abandon_frame()`; the next
  `ui.begin_frame` cancels what was going on.
- Controls belong inside a window or a popup. Outside they are not drawn and count as a problem.

## Keys and ids

The first argument of a control is its **key**, a text or a number. It names the control inside its scope and is never the
visible text, so the text can change freely. Two controls with one key in one scope: the second is drawn but does not react.

`window`, `group`, `row`, `check_row`, `scroll_area`, `popup` and `push_id` make a new scope. `columns`, `disabled` and the
style overrides do not. Give repeated, sorted or filtered items a key that belongs to the **item**, not to its place.

<!--code:keys-->
```cpp
for (auto& layer : layers) {
	auto id = ui.push_id(layer.m_id); // until the end of this turn
	ui.checkbox("visible", layer.m_name, layer.m_visible);
	if (ui.button("solo", "Show only this one").m_activated)
		for (auto& other : layers)
			other.m_visible = &other == &layer;
}

char text[32];
std::snprintf(text, sizeof(text), "Clicked %d times", clicks);
clicks += ui.button("count", text).m_activated; // the text changes, the key does not
```
<!--/code-->

**Scopes** end with their C++ block, there is no `End` call. Give each a name, as in `if (auto window = ui.window(..))`: a
false scope means skip the content, and a scope that is not kept in a variable closes at once.

Mistakes are counted per frame; debug builds also write them to the debugger output.

<!--code:problems-->
```cpp
// after ui.end_frame
for (size_t i = 0; i < ui.stats().m_problem_count && i < 8; ++i) {
	const fgui::s_ui_problem problem = ui.problem(i);
	std::printf("ui problem %d at '%s'\n", static_cast<int>(problem.m_problem), problem.m_key);
}
```
<!--/code-->

## Results and saving

Controls that do something return an `s_ui_result`. It does not convert to `bool`.

| Field | True when | Use it for |
| --- | --- | --- |
| `m_changed` | the value differs from before this call, also during a drag | live preview |
| `m_committed` | the edit ended and the value stands, once per edit | **saving** |
| `m_cancelled` | the edit ended with the value from before it: Escape, or focus lost or control disabled during a drag | undoing a preview (`m_changed` says whether this call moved the value) |
| `m_activated` | click, Space or Enter; of a text field: Enter | buttons, confirming |
| `m_context` | right click or the menu key on it | [context menus](#popups-menus-and-dialogs) |
| `m_hovered`, `m_focused` | the pointer is on it, it has the focus | your own drawing |

<!--code:results-->
```cpp
const auto volume = ui.slider("volume", "Volume", settings.m_volume, { 0.f, 100.f, 1.f, " %" });
if (volume.m_changed)
	apply_volume(settings.m_volume); // every step of a drag, and when Escape puts it back
if (volume.m_committed)
	save(settings); // once per edit

if (ui.list_box("files", chosen, files).m_context)
	ui.open_popup("file menu");
if (auto menu = ui.popup("file menu"))
	ui.menu_item("open", "Open");
```
<!--/code-->

- A check box, toggle or choice commits in the call that changes it.
- **One call reports one edit.** If a control gets more in one frame, the next edit follows in the next frame.
- **Lost id.** If a control stops being called during a drag or edit (its window or group closed, the list changed),
  there is no `m_committed`. `output().m_lost_id` is then not 0: save after `ui.end_frame`, as the programs above do. A
  slider keeps the last value it wrote. A text field without `m_live` has not written yet, so the typed text is gone. The
  number is internal, only compare it with 0.

## Controls

A labelled control puts its label at the left, or above if there is too little room. An empty label (`{}`) gives the control
the whole width. Check boxes and toggles have their mark at the right end.

### Text, progress, space

<!--code:display-->
```cpp
fgui::s_ui_label_desc note;
note.m_color = fgui::ui_color::text_muted;
note.m_wrap = true;

ui.section("Export");
ui.label("Files are written next to the project.", note);
ui.progress(fraction, "Copying");
ui.badge("Ready", fgui::ui_color::status_success);
ui.space(8.f);
```
<!--/code-->

A label is one line, cut with `..` with the whole text as tooltip, unless `m_wrap` is set.

### Plots

<!--code:plots-->
```cpp
const float readings[]{ -2.f, 5.f, 1.f, -4.f };
ui.plot("trend", readings, std::size(readings));
fgui::s_ui_plot_desc bars;
bars.m_kind = fgui::ui_plot_kind::bars;
bars.m_range = fgui::s_ui_plot_range{ -8.f, 8.f };
const auto sample = ui.plot("changes", readings, std::size(readings), bars);
if (sample.m_hovered) {
	char text[48];
	std::snprintf(text, sizeof(text), "Reading %zu: %g", sample.m_index + 1, sample.m_value);
	ui.tooltip(text);
}
```
<!--/code-->

- Pass a contiguous slice of floats, equally spaced in x. The array is yours, read only during the call.
  `m_height` defaults to 80 logical units, at least one row and at most 4096. Use `section` for a title.
- Automatic y limits cover the finite values and, for bars, zero. A constant line sits in the middle.
  Explicit limits clip the drawing and must be finite and increasing (`bad_range` otherwise).
  NaN and infinity break the line and leave a bar out. No finite samples, null pointer, invalid range or
  no visible plotting area: `m_has_data` is false. Otherwise `m_range` gives the limits used.
- `m_hovered` means a finite sample under the pointer by x, not a hit on the stroke. For a line this is the
  nearest index; for bars it is the slot, including its spacing. The marker stops at the edge for a clipped
  value. `m_index` and `m_value` are from the original data, never an average. More samples than pixels:
  not every index can be pointed at. A plot takes neither Tab nor a drag. Disabled plots show no marker.
- Visible plots scan the slice each frame; auto limits need another pass. No copy or per-sample state.
  At most one column per pixel, up to 2048. A line keeps first, lowest, highest and last in index order
  per column, not every run, and never joins runs separated by missing values. Dense bars show the span
  between extremes in the accent, the part common to both from zero in the deeper accent.

### Buttons and on or off

<!--code:buttons-->
```cpp
fgui::s_ui_button_desc primary;
primary.m_primary = true;
if (ui.button("apply", "Apply", primary).m_activated)
	options.m_live = false;

ui.checkbox("grid", "Show the grid", options.m_grid);
ui.checkbox("all", "All channels", options.m_all); // off, on or mixed
ui.toggle("live", "Live preview", options.m_live);
ui.radio("quality", options.m_quality, { "Draft", "Normal", "Best" });
```
<!--/code-->

For a check on the left use `ui.leading_checkbox("grid", "Show the grid", options.m_grid)` instead of the first checkbox above. It takes a `bool&`. Click anywhere in the row or press Space or Enter with focus. The default `checkbox` still puts the check on the right.

### Choosing from a list

`index` is yours. An index outside the items shows no selection. Items can be a braced list, an array or a
`std::vector` of anything that converts to `std::string_view`.

<!--code:choices-->
```cpp
ui.tabs("tabs", choices.m_tab, { "General", "Display" });

fgui::s_ui_nav_item pages[2];
pages[0].m_label = "Profiles";
pages[0].m_icon = gear; // a white image, the ui tints it
pages[1].m_label = "About";
ui.nav_list("pages", choices.m_page, pages, 2);

ui.combo("unit", "Unit", choices.m_unit, { "Millimeters", "Inches", "Points" });
ui.list_box("font", choices.m_font, choices.m_fonts, 5); // -1: nothing chosen

fgui::s_ui_tree_desc folder;
folder.m_open = &choices.m_open;
ui.tree_row("shapes", "Shapes", folder);
if (choices.m_open) {
	fgui::s_ui_tree_desc file;
	file.m_depth = 1;
	file.m_check = &choices.m_check;
	ui.tree_row("paths", "Paths", file);
}
```
<!--/code-->

`tree_row` opens and closes `*m_open` itself; you decide what to call below it, and `m_depth` indents. `nav_list` icons are
images from `renderer.load_image`, drawn in the theme's color.

### Typeahead

By default a letter cycles through matching initials. For prefix lookup set `config.m_typeahead = true` on an
`fgui::s_ui_config` before constructing `fgui::c_ui_context ui(config);`. Forward text events as usual. This does
not request exclusive text input or filter the rows.

Tab into a list box or open a combo with Down. With Bay, Brick and Brook and no selection, typing `bro` reveals
Bay, then Brick, then Brook. A list changes the index immediately. A combo only highlights: Enter or Space accepts,
Escape dismisses and returns focus to the opener. Typing alone does not open a combo.

- The first character starts after the current row and wraps. Repeat that initial to cycle; longer prefixes try
  the current match first. Space is not part of a prefix. A miss or input beyond 32 Unicode scalars leaves the
  match and timeout alone. The prefix expires 750 ms after the last successful input, by `c_input` event time.
- Matching decodes UTF-8 and folds A–Z and U+00C0 to U+00DE except U+00D7. Other scalars must match exactly;
  there is no normalization. Matching does not extend [glyph coverage](#known-limits).
- One prefix per context. Navigation, a press, focus loss, cancellation or skipping the control clears it, as does
  changing the count, index or matched label. If a different list keeps all three, change its scoped key.
  A lookup can visit every row.

### Keyed tables

Use `table` for a long list with fixed or variable row heights. One model, a million pages, no array of a million labels:

<!--code:table-->
```cpp
struct s_pages {
	uint64_t m_selected = 1;
	fgui::s_ui_table_sort m_sort{ 0, false };
	char m_text[32]{};
};

void draw_pages(fgui::c_ui_context& ui, s_pages& pages) {
	using namespace fgui;
	const s_ui_table_column columns[]{ { "Page", 0.f, ui_align::start, true }, { "Side", 88.f } };
	s_ui_table_source source{ 1000000, &pages };
	source.m_key = [](void* data, int row) {
		return static_cast<uint64_t>(static_cast<s_pages*>(data)->m_sort.m_descending ? 1000000 - row : row + 1);
	};
	source.m_find = [](void* data, uint64_t key) {
		if (!key || key > 1000000)
			return -1;
		const int page = static_cast<int>(key);
		return static_cast<s_pages*>(data)->m_sort.m_descending ? 1000000 - page : page - 1;
	};
	source.m_cell = [](void* data, int row, int column) -> std::string_view {
		auto& book = *static_cast<s_pages*>(data);
		const int page = book.m_sort.m_descending ? 1000000 - row : row + 1;
		if (column)
			return page % 2 ? "Front" : "Back";
		std::snprintf(book.m_text, sizeof(book.m_text), "Page %d", page);
		return book.m_text;
	};
	const auto result = ui.table("pages", pages.m_selected, source, { columns, 2, 5, pages.m_sort });
	if (result.m_request.m_column == 0)
		pages.m_sort = result.m_request; // the new order starts in the next frame
}
```
<!--/code-->

- Keep `s_pages` between frames. Call `draw_pages` inside a window or group. The [Choices page](../ui_demo/page_choices.cpp) sorts on two columns.
- **Keys, not positions.** Use unique, nonzero `uint64_t` keys. Update both lookups before calling `table`, never during it. `m_find` must return -1 for absent **or ambiguous** keys. Use an index, not a linear search. The UI checks the rows it visits, not global uniqueness. Broken mappings report `ui_problem::bad_table`. A missing selection shows none and stays yours until a new choice.
- **Cost.** Only visible cells supply text. One extra key above and below the clipped range is checked, plus the anchor, selection and input targets. The UI keeps no callbacks, labels or cell views. One reusable buffer suffices until the next callback. Supply `m_empty` for your own message while there are no rows.
- **Sizing.** Keep one to eight columns in stable order. Width zero shares the remainder; positive widths request up to 65536 logical units. Crowded columns shrink and clip text. No wrapping or drag resizing. `m_visible_rows` sets viewport height in 1–64 snapped `m_item` units, the default row height.
- **Variable heights.** Supply `m_row_offset(user, edge)` for random access to cumulative logical height at edges 0 through `m_count`, starting at zero. Update the index before each call. Each row must span at least one target pixel and at most 65536 logical units; at most 4096 rows may intersect the clipped viewport. Only sampled offsets are checked. Errors report `bad_table` and suppress body actions.
- **Navigation.** Tab visits sortable headers, then the body as one stop. Click or Space/Enter on a header requests ascending order, or toggles the current direction. A row click chooses and activates. A right click chooses for `m_context`. Up/Down, Page Up/Down and Home/End move and reveal the selection. Enter or Space activates it. Only a release on the same displayed key counts; an input delayed by an edit keeps that key.
- **After changes.** The first call reveals the selection. Then the top row key and fraction scrolled into it survive insertion, reorder, scale and height changes, clamped to the new range. A deleted anchor falls back to its old position. Emptying the source resets the offset. Omitting the table for a frame drops its viewport. Focus stays on the body when the chosen row scrolls away; the next navigation key starts at that key's current position. Keyboard reveal in an enclosing area can take one more frame.

### Numbers

<!--code:sliders-->
```cpp
// range: minimum, maximum, step, unit, decimals
ui.slider("gain", "Gain", values.m_gain, { -12.f, 12.f, 0.5f, " dB" });
ui.slider("columns", "Columns", values.m_columns, { 1, 24 });
ui.range_slider("depth", "Depth", values.m_near, values.m_far, { 0.f, 100.f, 1.f, " m" });
ui.range_slider("pages", "Pages", values.m_first_page, values.m_last_page, { 1, 50 }); // two ints
ui.stepper("copies", "Copies", values.m_copies, { 1, 99 }); // minus, value, plus
```
<!--/code-->

To type a number, press Enter or a digit on a focused slider or stepper; Enter takes it, Escape drops it. It goes to the
nearest step inside the range. A comma is a decimal point, so `1,000` is 1. A value outside the grid is shown on it but only
written when the user moves it.

For a range, drag the nearer thumb, click either value box to type, or press Space to switch ends before using the keys.
The edited end stops at the other. Supply two different variables in ascending order. With two `int` values the last
argument is an `s_ui_int_range` (minimum, maximum, positive step defaulting to 1, optional unit). The minimum must be
less than the maximum. Steps start at the minimum and stop at the last whole step within the bounds. Even at `INT_MIN`
and `INT_MAX` the keys and boxes keep integer precision. A pixel can still cover many steps. If the application changes
the other integer end during a drag, Escape can only restore the starting value as far as that end allows.
Use separate keys for different controls. Replacing a held slider, range or stepper with a different kind or number
type under the same key loses that drag or key step (`m_lost_id`); it does not write into the replacement.

### Text

<!--code:fields-->
```cpp
ui.text_field("name", "Name", fields.m_name);

fgui::s_ui_text_field_desc mail;
mail.m_hint = "name@example.org";
if (!fields.m_mail.empty() && fields.m_mail.find('@') == std::string::npos)
	mail.m_error = "An address has an @.";
ui.text_field("mail", "Mail", fields.m_mail, mail);

fgui::s_ui_text_field_desc search;
search.m_hint = "Search";
search.m_live = true; // writes with every key
ui.text_field("search", {}, fields.m_search, search); // no label: the whole width

fgui::s_ui_text_field_desc password;
password.m_password = true;
ui.text_field("password", "Password", fields.m_password, password);

fgui::s_ui_text_field_desc short_name;
short_name.m_max_bytes = 24;
if (ui.text_field("new", "New profile", fields.m_new, short_name).m_activated) // Enter
	create(fields.m_new);
```
<!--/code-->

- The field edits a **copy**. Enter, Tab or a press elsewhere commits it, Escape drops it. `m_live` writes at every key, and
  Escape still restores.
- One line. Double click selects a word, Ctrl + arrows move by words, Ctrl + A, C, X, V work. The clipboard is Windows' own,
  or your two functions in `s_ui_config`.
- `m_max_bytes` counts UTF-8 bytes, at most 4096. A longer value is shown but cannot be edited. Line breaks paste as spaces; a paste that does not fit is rejected in full.
- Ctrl + Z undoes; Ctrl + Y or Ctrl + Shift + Z redoes. Plain text fields keep up to 32 steps (16 KiB of changes) for the current edit only. A new edit after undo drops redo. Replacing the value externally resets history and the value Escape restores.

**Masking is not secure storage.** Keep `m_password` set on every call for the field. One `*` replaces each code point
(or broken UTF-8 unit) on screen, including in a tooltip for cut text. Copy and cut do nothing, paste still works.
The byte limit, caret, selection and commit rules apply to the original text. A value too long to edit shows at most
4096 stars. The length can be seen. Input events, application strings and edit buffers can contain plain text; they
are not securely erased. Do not repeat the value in keys, labels, hints, error messages or other UI. Switching between
masked and plain fields under one key drops the pending edit and input routed to the old field, not the value you supply.

### Colors and shortcuts

<!--code:colors-->
```cpp
ui.color_field("tint", "Tint", colors.m_tint);           // with alpha
ui.color_field("plain", "No alpha", colors.m_tint, false);
ui.keybind("save", "Save with", colors.m_save);
ui.label(fgui::shortcut_text(colors.m_save)); // "Ctrl + S"
```
<!--/code-->

The color field opens a picker with channels from 0 to 255 and a hex box. One drag or one typed number is one commit,
Escape gives the old color back. While the user drags, the picker overwrites what you write into the value.

`keybind` records the next key or mouse button after a click or Enter, with Ctrl, Shift and Alt. Escape or a second click
cancels, Backspace or Delete alone clears. `s_ui_keybind_desc` can refuse shortcuts. FlashGUI **only stores** them: ask
whether one was pressed, after your `keybind` calls.

<!--code:pressed-->
```cpp
if (ui.shortcut_pressed(colors.m_save)) // once per press, with exactly these modifiers
	save(settings);
```
<!--/code-->

It is false for what the UI has: a key while something is typed or recorded, or that would be typed into what has the focus,
everything behind a dialog, and a mouse button over the UI. A press that it told of counts as used: asked again it is false.

A modifier alone, such as Ctrl, counts when it is **released**, and only if no other key or button was held or pressed and no
wheel turned meanwhile. So it never fires with Ctrl + C or during a drag. It does not count as used.

**A key that hides and shows the UI:** a hidden UI still begins and ends its frame, or nobody sees the press.

<!--code:menu_key-->
```cpp
ui.begin_frame(renderer, seconds); // also while the ui is hidden: only such a frame sees a press
if (shown)
	draw_settings(ui, settings);
if (ui.shortcut_pressed(menu_key))
	shown = !shown;
ui.end_frame();
```
<!--/code-->

- Take a key that types nothing and that the UI does not use itself, such as F1 or Insert. A letter goes to the text field
  that has the focus. Home, End, Page Up and Page Down show the UI but may not hide it again: an area that scrolls takes them.
  Tab, Space, Enter and the arrow keys belong to the control with the focus.
- The key does nothing while something is typed or a dialog is open. If it has to work then too, or if you leave out the UI
  frames, read it from the input: `renderer.input().state().key_pressed[VK_INSERT]`.

**AltGr is Ctrl + Alt** for Windows. A shortcut with Ctrl + Alt also fires where AltGr writes a sign (AltGr + Q is @ on a
German keyboard), and a text field that has the focus opens with that sign. Avoid Ctrl + Alt with letters and digits.

## Layout

Controls go below each other, each on its own line. A window scrolls when its content is higher than itself.

<!--code:layout-->
```cpp
auto columns = ui.columns(2); // one, if the window is too narrow for two

if (auto group = ui.group("document", "Document")) {
	// three cells: fixed, the rest, as wide as its content. further controls start the next line
	if (auto row = ui.row("tools", { fgui::s_ui_track::fixed(72.f), fgui::s_ui_track::flex(), fgui::s_ui_track::content() })) {
		ui.button("new", "New");
		ui.button("open", "Open an existing one");
		ui.button("help", "?");
	}

	// label at the left, check box at the right, your cells in between
	if (auto row = ui.check_row("guides", "Guides every", page.m_guides, { fgui::s_ui_track::fixed(120.f) })) {
		auto off = ui.disabled(!page.m_guides, "Turn on the guides first");
		ui.stepper("distance", {}, page.m_distance, { 4, 64, 4, " px" });
	}
}

fgui::s_ui_group_desc second;
second.m_column = 1;
if (auto group = ui.group("layers", "Layers", second)) {
	if (auto area = ui.scroll_area("list", 188.f))
		for (auto& layer : page.m_layers)
			ui.checkbox(layer.m_id, layer.m_name, layer.m_visible);
}
```
<!--/code-->

- **`row`**: up to 8 tracks, one control per cell. `fixed(units)`, `content(min)` (at most four, sized from what the control
  asked for in the last frame) and `flex(weight, min)`. To cap widths use `content(min, max)` or `flex(weight, min, max)`.
  For example, `s_ui_track::flex(1.f, 80.f, 160.f)` shares spare width but stops at 160 logical units.
  See [width distribution and overflow](public_api.md#rows-columns-and-areas).
- **`columns(n)`**: up to 4, fewer in a narrow window. `group`s choose theirs with `m_column`.
- **`group`**: a titled box that the user can close. A closed one is false; `m_collapsible = false` keeps it open.
- **`scroll_area(key, height)`**: height 0 takes the rest of the window. Its scroll bar lies in the free space
  beside the content, which is as wide with a bar as without one.
- **`space(height)`**: added to the normal gap. In a row it takes one cell.
- **Windows**: `m_placement` is your variable for position and size; store it to restore the layout. Without it the context
  keeps the place. `m_open` adds a close button. `m_fill_target` makes one window the size of the render target.
- Sizes and positions are logical units, scaled with the renderer's DPI scale.

## Popups, menus and dialogs

`open_popup(key)` once, `popup(key)` **every frame**, both in the **same scope** (see [keys](#keys-and-ids)). A popup that is
not called closes, also when the group around it is closed. It takes no cell, so it can stand right after its button, and it
is drawn over all windows wherever you call it.

<!--code:popups-->
```cpp
void draw_files(fgui::c_ui_context& ui, std::vector<std::string>& files, int& chosen) {
	auto group = ui.group("files", "Files");
	if (!group)
		return;

	// the right button has chosen the row already
	if (ui.list_box("list", chosen, files).m_context)
		ui.open_popup("menu");

	bool ask = false;
	fgui::s_ui_popup_desc at_pointer;
	at_pointer.m_at_pointer = true;
	if (auto menu = ui.popup("menu", at_pointer))
		ask = ui.menu_item("delete", "Delete..").m_activated;
	if (ask) // outside of the menu, which is about to close
		ui.open_popup("confirm");

	fgui::s_ui_popup_desc modal;
	modal.m_modal = true;
	modal.m_width = 340.f;
	if (auto dialog = ui.popup("confirm", modal)) {
		ui.label("Delete the file?");
		if (auto row = ui.row("answers", { fgui::s_ui_track::flex(), fgui::s_ui_track::content(80.f), fgui::s_ui_track::content(80.f) })) {
			ui.space(0.f); // an empty cell
			if (ui.button("cancel", "Cancel").m_activated)
				ui.close_popup();
			fgui::s_ui_button_desc primary;
			primary.m_primary = true;
			if (ui.button("delete", "Delete", primary).m_activated) {
				if (chosen >= 0 && chosen < static_cast<int>(files.size()))
					files.erase(files.begin() + chosen);
				ui.close_popup();
			}
		}
	}
}
```
<!--/code-->

- A press outside closes a popup and does nothing else. Escape closes the innermost one.
- A plain popup opens below the control called before `open_popup`, above it if there is no room. `m_at_pointer` opens a
  context menu at the click.
- `menu_item` closes its popup. `m_checked` and `m_shortcut` are only drawn: toggle the value yourself, and the shortcut is
  yours to handle.
- `m_modal` is a centered dialog that dims the rest, stays when pressed outside, and takes every key press.
- A popup can hold any control, also another popup, up to 8. `close_popup` closes the one being drawn and commits what is
  typed in it. A drag or a held arrow key is committed as well, if the control comes after `close_popup`.

## Notices and tooltips

<!--code:notices-->
```cpp
if (ui.button("save", "Save").m_activated) {
	save(settings);
	ui.notify(fgui::ui_level::success, "The settings are saved.");
}
ui.tooltip("Writes the file"); // belongs to the control before it

auto off = ui.disabled(!online, "You are not online"); // the reason is the tooltip
ui.button("upload", "Upload");
```
<!--/code-->

- `tooltip` appears after 350 ms, also for the keyboard focus. Cut texts and `disabled` reasons show by themselves.
- `notify(level, text, seconds, heading)` queues up to four notices for 1 to 10 seconds (default 3.5). The default heading is the level **in English**. Repeating the newest notice (same level, stored heading and text) restarts its timer; adding to a full queue drops the oldest.
- `dismiss_notice()` removes the newest and returns whether it did; `clear_notices()` removes all. Queue changes work between frames too, but are ignored while painting tooltips and notices.
- `disabled` takes a condition first: `ui.disabled(!online, "reason")`.

## Keyboard

| Key | Does |
| --- | --- |
| Tab, Shift + Tab | next, previous control; a text field opens with its text selected |
| Ctrl + Tab | next window |
| Space, Enter | use the control |
| Arrows | one step of a slider; move inside a list, tabs, menu or radio group, which are one Tab stop |
| Page Up, Page Down | ten slider steps; otherwise scroll |
| Home, End | the limits of a slider, the ends of a list; otherwise scroll |
| a letter | next matching initial in a list box or open combo; optional [typeahead](#typeahead) |
| Menu key | `m_context` |
| Escape | drop the edit, else end the drag or press, else close a popup |

A left click outside of the UI takes the focus away, and Tab is the host's until the next press on the UI. Without a focus, Page Up, Page Down, Home and End stay the
host's until the last mouse press was on the UI.

## Themes, scale and density

**Azure is the default.** To try a different look in [the settings window](#a-settings-window), include the functions below
and call `apply_theme(ui);` once after creating the UI context. No control calls or keys change. To return to the defaults,
call `ui.set_style(fgui::s_ui_style{});` between frames. Neither change resets focus or values.

### Copy a style from the demo

In [ui_demo → Settings](../ui_demo/page_settings.cpp), pick a preset under **Palette**. Edit its colors, then try a
different font, density, spacing, corners, border or motion. Try **Flat** or **Outline** under **Buttons**. Changes appear on the next frame.
Each preset keeps its color edits for the session. **Reset the settings** resets the whole page, including all palettes.

If primary text falls below 3:1 contrast on any of the checked surfaces, the demo previews the original palette
and refuses to copy. Adjust Text or the surfaces; your edits are still there. This check does not cover every state.

Choose **Copy C++ style** to replace the Windows clipboard with C++ source. Check the notification and retry if
copying failed. Paste the includes and `my_style()` at file scope in your application, then call `ui.set_style(my_style());`
once before `ui.begin_frame`. The source includes the optional button painter, not the gallery's status bar inset,
scale, frame limit or sleep policy. The demo does not save a file or change FlashGUI's defaults.

### Make your own style

Keep the factory in your application. Start from a palette (`azure`, `slate`, `vermilion`, `basalt`, `cinder`, `tundra`,
`nebula`, `mint` or `light`) or supply your own `s_ui_palette`. Change the palette **before** `make_theme` derives the
color roles. For a single role, assign `style.m_theme[fgui::ui_color::text_header]` afterwards. To turn off transitions,
set `style.m_motion.m_enabled = false;` before returning the style.

Copper uses compact spacing and rounds only button faces. The painter changes the radius just while drawing the face,
so the built-in painter still handles hover, press and disabled colors. Omit `set_painter` to keep the standard shapes.

<!--code:painter-->
```cpp
static void paint_capsule(fgui::c_ui_context& ui, const fgui::s_ui_paint& paint, void*) {
	auto radius = ui.override_metric(&fgui::s_ui_metrics::m_radius_control,
		static_cast<float>(paint.m_bounds.height()) * 0.5f);
	ui.paint_default(paint);
}

fgui::s_ui_style make_copper_style() {
	auto palette = fgui::make_palette(fgui::ui_preset::slate);
	palette.m_accent = fgui::s_color::from_rgba8(221, 137, 86);
	fgui::s_ui_style style;
	style.m_theme = fgui::make_theme(palette);
	style.m_metrics = fgui::make_metrics(fgui::ui_density::compact);
	style.set_painter(fgui::ui_part::button, paint_capsule);
	return style;
}

void apply_theme(fgui::c_ui_context& ui) {
	ui.set_style(make_copper_style()); // once, before ui.begin_frame
}
```
<!--/code-->

FlashGUI first looks for a painter for the part, then `style.m_painter`, then the built-in painter.
`style.set_painter(part, nullptr)` clears just that binding. Inside a painter, delegate with `ui.paint_default(paint)`;
`ui.paint(paint)` would dispatch again. The control draws its text. Leave values, input and focus to the control.
Painter user pointers are borrowed: keep their targets alive while any style can call them.
[ui_style.h](../flashgui/include/flashgui/ui_style.h) describes the parts and [design system](design_system.md) the default look.

### Style a few controls

Inside a window, copy `ui.current_style()` to keep enclosing overrides. `ui.style()` gives the base instead.
With Copper installed, Preview and Compare both use Light, but only Preview keeps the capsule shape. Back uses Copper again.

<!--code:overrides-->
```cpp
{
	auto preview = ui.current_style();
	preview.m_theme = fgui::make_theme(fgui::make_palette(fgui::ui_preset::light));
	auto theme = ui.override_style(preview);
	ui.button("preview", "Preview");

	auto builtin = ui.override_painter(nullptr);
	ui.button("compare", "Compare");
}
ui.button("back", "Back");
```
<!--/code-->

Keep each returned scope alive through the controls it affects. Scopes restore the previous settings in reverse order.
`override_style` replaces everything except the font family; use `set_style` only between frames to change the base,
including the family. Tooltips and notices drawn at `end_frame` use the base. `override_painter` temporarily replaces **all** painter
bindings; `nullptr` forces built-in drawing with the active colors and metrics. For one property use `override_color`
or `override_metric` instead. Metrics are logical units (1/96 inch); choose `normal` or `compact` with `make_metrics`.

### Scale

The UI has no scale of its own, it follows the renderer:

<!--code:scale-->
```cpp
if (follow_monitor)
	fgui::render->use_window_dpi();
else
	fgui::render->set_dpi_scale(1.25f); // 0.25 to 8, from the next frame
```
<!--/code-->

Call `SetProcessDpiAwarenessContext` before the first window, as in the first program. Each new scale needs up to four font
atlases, which stay until the renderer dies.

## Your own controls

`item` takes the next cell and handles focus, pointer and keys for a role. `button_behavior` or `slider_behavior` gives the
result, you draw. Compute everything that decides about sizes also when `m_visible` is false.

<!--code:own-->
```cpp
const fgui::s_ui_item item = ui.item("record", fgui::ui_role::button, { 120.f, 32.f });
if (ui.button_behavior(item).m_activated) // click, Space or Enter
	record = !record;
if (!item.m_visible)
	return;

fgui::s_rounded_quad_desc face;
face.m_bounds = item.m_bounds;
face.m_radii = 16.f;
face.m_color = ui.color(record ? fgui::ui_color::status_error : fgui::ui_color::surface_inset);
ui.renderer().draw_rounded_quad_desc(face);

fgui::s_ui_label_desc text;
text.m_align = fgui::ui_align::center;
ui.draw_text(item.m_bounds, record ? "Recording" : "Record", text);

if (item.m_show_focus) {
	fgui::s_ui_paint ring;
	ring.m_part = fgui::ui_part::focus;
	ring.m_bounds = item.m_bounds;
	ui.paint(ring);
}
```
<!--/code-->

`item.m_hover` and `m_press` fade between 0 and 1; `m_hovered` and `m_active` switch at once.

For manual placement replace `item` with `ui.item_at(key, role, fgui::s_rectf::from_edges(left, top, right, bottom))`.
Measure from the content origin in logical units, **not** from the flow cursor. In a row use the current cell's origin
(the first cell before any flow child). Reserve room separately with `space` or `item`: manual placement takes no cell
and adds no measured extent. Scroll, clipping, disabled state, ID scopes and popup routing still apply.

Call the behavior even when scrolled out. Draw at `item.m_bounds` only if `item.m_visible`. Before `ui.end_frame`, `ui.event_owned(item, i)` checks whether event `i` in `c_input::events()` went to this frame's enabled `item` or `item_at` result, including a captured release outside its bounds. For a drag, use `ui.next_pointer_event(item, cursor, event)` until false before `ui.end_frame`, starting `cursor` at zero per enabled item and frame. Unlike a current input index, this includes delayed events first. Handle mouse down, move and up in client pixels and stop dragging on `cancel` (shared loss or the item's non-repeating Escape press). See [Graphics](../ui_demo/page_graphics.cpp). The host can skip events
for which `ui.event_used(i)` is true. See the draggable, keyboard-adjustable meter in [Values](../ui_demo/page_values.cpp).

Use `ui_role::viewport` for a custom surface like the [Graphics preview](../ui_demo/page_graphics.cpp). Start `cursor` at zero per viewport and frame and call `ui.next_viewport_event(item, cursor, event)` until false before `ui.end_frame`. This single stream includes delayed clicks and navigation keys before fresh input. Do not also apply events by index:

- The first left (`m_button == 0`) or right (`1`) down focuses it and owns the drag. Ignore the button field on moves. The other button does not take over or request a context menu. Capture ends on the matching up, Escape or input cancellation. After processing pointer events, drop an unfinished drag when `!item.m_active`, and also if you stop calling the item. Disabling, fully clipping or blocking the item with a popup ends capture.
- Over the top enabled viewport, a vertical wheel goes to the item instead of scrolling its ancestors. Read `event.m_wheel.y` in notches (including fractions) for `wheel` events. Wheel input acts in the current frame, not on replay. Another drag or an overlaid control does not send wheel input through to the viewport.
- Tab focuses it like a slider. Handle arrow, Home, End and Page keys on `key_down` (including repeats), ignore `key_up` for single steps and draw a focus cue for `m_show_focus`. The role does not change a camera or draw anything.

## Batches and icons

**New, tested with a recording backend only.** The UI records its own controls anew every frame. For **your** content that
stays the same, a log, a table, a map, a `c_draw_batch` keeps the laid out text and `draw_batch` repeats it.

<!--code:batch-->
```cpp
struct s_message_log {
	fgui::c_draw_batch m_batch; // keeps the laid out text
	int m_lines = 0;
};

void add_message(s_message_log& messages, const std::string& text, const fgui::s_color& color) {
	messages.m_batch.add_text(text, { L"Segoe UI", 13.f, { 0.f, 20.f * static_cast<float>(messages.m_lines++) }, color });
}

void draw_messages(fgui::c_ui_context& ui, s_message_log& messages) {
	if (auto area = ui.scroll_area("messages", 200.f)) {
		// room in the layout for all lines, the area does the scrolling and clipping
		const auto item = ui.item("lines", fgui::ui_role::none, { 0.f, 20.f * static_cast<float>(messages.m_lines) });
		ui.renderer().draw_batch(messages.m_batch, { item.m_bounds.m_left, item.m_bounds.m_top });
	}
}
```
<!--/code-->

- `add_...` takes the descriptors of the renderer and returns an id for `set_...` and `set_visible`; `clear` removes all.
- Colors are stored with the items: after a change of the theme, set them again.
- It pays for much text or many shapes that stay. For an ordinary screen nobody will see a difference, and refilling it
  every frame costs more than drawing. See [draw batches](public_api.md#draw-batches).

**A part of an image** (`s_image_desc::m_source`, in the image's pixels) lets many icons share one image.

<!--code:icons-->
```cpp
// icons of 16 x 16 pixels side by side in one image, one transparent pixel between them
bool icon_button(fgui::c_ui_context& ui, fgui::image_handle sheet, int index) {
	const fgui::s_ui_item item = ui.item(index, fgui::ui_role::button, { 24.f, 24.f });
	const bool clicked = ui.button_behavior(item).m_activated;

	fgui::s_image_desc icon;
	icon.m_image = sheet;
	icon.m_bounds = fgui::s_rectf::from_extent({ item.m_bounds.m_left + 4.f, item.m_bounds.m_top + 4.f }, { 16.f, 16.f });
	icon.m_source = fgui::s_rectf::from_extent({ 17.f * static_cast<float>(index), 0.f }, { 16.f, 16.f });
	icon.m_tint = ui.color(item.m_hovered ? fgui::ui_color::text_primary : fgui::ui_color::text_secondary);
	icon.m_snap = fgui::pixel_snap::nearest;
	ui.renderer().draw_image_desc(icon);

	if (item.m_show_focus) {
		fgui::s_ui_paint ring;
		ring.m_part = fgui::ui_part::focus;
		ring.m_bounds = item.m_bounds;
		ui.paint(ring);
	}
	return clicked;
}
```
<!--/code-->

- Leave one transparent pixel between icons, or a trace of the neighbour shows when they are scaled.
- `nav_list` icons are whole images, a part cannot be used there.
- [Parts of an image](public_api.md#image-parts).

## Performance

- A frame in which nothing changed **measures no text and allocates nothing** in the UI. `ui.stats().m_measured` shows the
  measurements of a frame. (Checked by counting C++ allocations with a recording backend; allocations inside Direct3D or a
  driver are not counted.)
- The controls are still called and drawn in every frame you render. To save that, sleep on `m_redraw_after`.
- A text that changes every frame is measured every frame. Strings you build in your own code are your allocations.
- There are no timing figures yet.

## Known limits

**Text**

- Only U+0020 to U+00FF is drawn, in one font family; everything else shows as `?` (the value keeps it).
- Text fields edit one line by code point. Passwords and numeric editors have no undo history.
- **No IME support of its own**: no composition text in the field, and Windows is not told where to put the candidate window.

**Things that take one frame**

- A new control takes its first press in the next frame; a new popup is measured unseen first.
- `content` tracks and group backgrounds use the size of the last frame.
- A change can show in a control further up only in the next frame.
- After an edit ends, input for a control called earlier waits for the next frame. A click in a text field keeps its
  distance from the left edge if you move the field. It is not a bookmark in text that you replace or restyle.
- A slider drag that waits while its popup closes uses the last movement before it closed. If you reopen the popup in
  the same frame, a press still held from the old popup is discarded. [Order and exceptions](public_api.md#ui-order).

**Around recording a shortcut**, when several inputs arrive in one frame:

- `event_used` and `shortcut_pressed` are right only from the `keybind` call on.
- What Tab did after the start stays done; if it opened a text field, the recording is cancelled.
- Escape also closes the popup that the box is in.
- After the recorded shortcut some keys in the same frame do nothing
  ([details](public_api.md#color-and-shortcuts)).
- If the starting click also ends a text edit, recording starts one frame later.
- AltGr is recorded as Ctrl + Alt; Print and keys that Windows keeps (Win + L) cannot be recorded.

**Capacity**: 32 windows, 8 popups in each other, 64 open scopes, 8 tracks, 4 layout columns (8 in a table), `s_ui_config::m_max_entries` (4096)
controls. A tooltip keeps 512 bytes, a notice 512 of text and 128 of heading. The single-value `int` slider and stepper take `float` limits and steps, so
beyond 2^24 the limits and steps can lose precision. Lists size themselves by their first 256 entries.

**Not there**: accessibility interface, docking, variable-height rows in `list_box`. Use [`table`](#keyed-tables) for variable heights.

## Coming from ImGui

| ImGui | FlashGUI |
| --- | --- |
| `NewFrame`, `Render` | `ui.begin_frame(renderer, seconds)`, `ui.end_frame()` |
| `Begin` / `End` | `if (auto window = ui.window(key, title))`, no `End` |
| label is the id, `##` suffix | a key, separate from the label |
| `PushID` / `PopID` | `auto id = ui.push_id(n);` |
| `if (Button(..))` | `ui.button(..).m_activated` |
| `IsItemDeactivatedAfterEdit` | `m_committed` |
| `SliderFloat("x", &v, a, b)` | `ui.slider("x", "X", v, { a, b })` |
| `InputFloat`, `InputInt` | `stepper`, or typing into a slider |
| `InputText` with `char[]` | `text_field` with `std::string`, writes when the edit ends |
| `SameLine` | `row` with tracks |
| `Columns`, `Tables` for a form | `columns` with `group`s for a form; [`table`](#keyed-tables) for keyed data rows |
| `CollapsingHeader` | `group` |
| `TreeNode` / `TreePop` | `tree_row` with `m_depth`, you keep `m_open` |
| `BeginChild` | `scroll_area` |
| `BeginTabBar` | `tabs` returns an index, you draw its content |
| `OpenPopup`, `BeginPopup`, `EndPopup` | `open_popup`, `if (auto menu = ui.popup(..))` |
| `BeginPopupModal` | `s_ui_popup_desc::m_modal` |
| `BeginPopupContextItem` | `m_context`, then `open_popup` with `m_at_pointer` |
| `BeginDisabled` / `EndDisabled` | `auto off = ui.disabled(when, reason);` |
| `IsItemHovered` + `SetTooltip` | `ui.tooltip(text)` |
| `io.WantCaptureMouse` | `ui.output().m_wants_mouse` |
| `imgui.ini` | `m_placement`, stored by you |
| `ImGuiStyle` | `s_ui_style` |
| `GetWindowDrawList` | `ui.renderer()` |

## Common mistakes

| Symptom | Cause | Cure |
| --- | --- | --- |
| Nothing inside a window shows up; a scope closes at once | the scope is not kept: `ui.window(..);` or `ui.disabled(..);` | `auto name = ...`, in an `if` for containers |
| A control shows but does not react | the same key twice in one scope | `push_id` per item, see `ui.problem` |
| Controls missing | called outside a window or popup | move them inside |
| Focus or a drag jumps to another row after sorting | keys made from the row index | key by the item's own id |
| Saving many times during one drag | saving on `m_changed` | save on `m_committed` and on `m_lost_id` |
| A popup never opens | `popup` in another scope than `open_popup`, or not called every frame | call both in the same scope |
| Dialog from a menu vanishes | opened inside the menu, which closes | remember it, `open_popup` outside the menu |
| Clicks get lost | UI skipped in frames that draw nothing | run it in every open frame |
| A fade never ends, the program never sleeps | elapsed time 0 every frame | pass the real time |
| The UI is tiny or blurry on a scaled monitor | no DPI awareness or no scale set | `SetProcessDpiAwarenessContext`, then `use_window_dpi` or `set_dpi_scale` |
| The game reacts to typing in the UI | the output is not used | `block_input` or `event_used` |
| A shortcut fires while typing | read from `c_input::state()` | `shortcut_pressed`, or read events and skip those with `event_used` |
| `?` instead of letters | outside U+0020 to U+00FF | see [known limits](#known-limits) |
| Text of `c_ui_items items{ "a", "b" };` is garbage | it only borrows a braced list | pass the list in the call, or keep an array |
