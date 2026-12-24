# Input

FlashGUI reads no device itself. The library's own window feeds `fgui::input` from its messages; for every other window
you push. Fields, events and the Win32 provider in full: [public API](public_api.md#input-and-windows).

## Pushing input

- Input (`<flashgui/input.h>`): the library takes mouse/keyboard state from whatever you have, window messages, a polled key state (`GetAsyncKeyState`, a kernel key state reader) or a game's input manager. You push into `fgui::input`, the UI reads `fgui::input.state()`.
- Push: `set_mouse_position(vec2i)` (a `vec2f` rounds), `add_mouse_delta(vec2i)` (raw movement for a locked cursor, added to `mouse_delta` on top of any position change), `set_mouse_button(0..4, down)`, `add_scroll(notches)` (float, fractions carry over), `set_key(vk, down)`, `set_keys(const bool (&)[256])`, `set_keys_from_bits(const uint8_t* bits)`, `add_text(wchar_t / std::wstring_view)`, `set_long_press_threshold(ms)`, `clear()` on focus loss.
- `set_keys_from_bits` takes 64 bytes in the windows async key state layout (win32k's `gafAsyncKeyState`): key `vk` in byte `vk / 4`, bit `(vk % 4) * 2` is down, the bit above it (toggled) is ignored. A block read from there goes in as is. The mouse buttons in it (`VK_LBUTTON`, ...) only land in `key_down`, push them to `set_mouse_button` as well.
- Anything not pushed keeps its last state: a polled source pushes everything every frame, a message source only what changed. A device nothing was pushed for stays absent (`has_mouse` / `has_keyboard` false, the mouse sits at 0, 0 with no button down).
- `render->begin_frame()` publishes once per frame and derives the rest from consecutive snapshots: `mouse_delta`, `mouse_pressed` / `mouse_released`, `mouse_clicked` (released within `long_press_threshold`), `mouse_long_pressed` (once per hold, at the latest in the frame of its release, which is then no click), `key_pressed` / `key_released`, whole `scroll_delta` notches. Per-frame fields last one frame, a press and release between two frames still shows as both edges and a click.
- Threading: push from any thread at any time before `begin_frame`, each call takes a small lock. Read `state()` on the render thread only, between `begin_frame` and `end_frame`, without a lock.

## Win32 provider

- Win32 provider (`<flashgui/win32_input.h>`): `win32_input_translate(fgui::input, msg, wparam, lparam)` from any window procedure you own. It reads `WM_CHAR` as UTF-16, so the window has to be a Unicode one (the standalone window is). A host that pumps messages with the A functions (`GetMessageA` / `PeekMessageA` / `DispatchMessageA`, the default of a multi-byte build) gets a Unicode window's `WM_CHAR` narrowed to ANSI on the way, anything outside the code page arrives as `?`.
- The standalone window feeds it on its own. `window->set_window_input(false)` stops that for a source of your own.
- A host's window: `c_win32_input`, created with the hwnd after initialise. `capture_input(true)` subclasses the window, `capture_input(false)` before the renderer and window are destroyed. That returns false when the subclass could not be released cleanly (a later subclass still forwards through ours, or a call did not return in time), an injected DLL must then stay loaded.
- `block_input(mouse, keyboard)` on it, called every frame it is wanted, hides those messages from the host window from the call until the end of the frame after the last call. Button and key ups always pass. On an ANSI host window `WM_CHAR` is converted from the code page of the keyboard layout of the window's thread, which is what Windows narrowed it with (`CP_ACP` for a layout without one). Double-byte characters are taken packed in one message or as lead then trail byte, a UTF-8 character split over several messages is not.

Ordered [input events](public_api.md#input-events) are available beside the per-frame state.
