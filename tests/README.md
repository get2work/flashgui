# FlashGUI CPU regressions

These are deterministic **CPU** regressions. The renderer cases (`draw_order`, `renderer_clips`) drive the real `c_renderer` with a **fake recording backend**: they check recorded commands, runs and scissors only. **No GPU device, shader, swapchain or presentation runs**, so they are not rendering, parity or resource-lifetime evidence. `legacy_consumer` checks a C++17 consumer compiles and links without the library PCH. Status and next steps: [handoff](../docs/handoff.md).

Other cases have their own scope and prerequisites: [gpu_tests.md](gpu_tests.md) (external-swapchain WARP cases, which do use real D3D11/D3D12 devices) and [ansi_tests.md](ansi_tests.md) (ANSI window input; also builds `ansi_jp.vcxproj`, with `/t:flashgui_tests,ansi_jp` from the root). Also see [dx11_wait_tests.md](dx11_wait_tests.md) (real-device DX11 blocking waits: `gpu_wait_host_dx11`, `gpu_wait_unload_dx11`), [lifecycle_tests.md](lifecycle_tests.md) (**scripted** failures with a fake backend, plus separate WARP lifetime cases on real devices), [stats_tests.md](stats_tests.md) (frame statistics) [owned_tests.md](owned_tests.md) (library-owned swapchain lifecycle; each case runs in a child process on a private desktop) and [owned_pixels](owned_pixels/README.md) (library-owned pixel readback through a test-only private backend variant, a separate executable). `gpu_watchdog.h`, `owned_process.h` and `desktop_batch.h` support them; all are registered in `flashgui_tests.vcxproj`.

**Current `flashgui_tests` inventory:** 855 selectors, 536 requiring neither window nor device. `owned_pixels` has four separate selectors. Check each executable with `--needs`; inventory is not a run result.

[Managed targets](../docs/hosted_rendering.md#managed-targets): `renderer_target_{abandon,handles,layers,order,retire}` use CPU recording. `hosted_target_dx11` and `hosted_target_dx12` require a WARP device and desktop test permission.

**[December 28 integration](../docs/handoff.md#december-28-integration) (before tables and plots):** Debug passed 451 CPU cases; Release passed 446 with five Debug-heap skips. No window or device cases ran on this source.

**Earlier integrated run (2026-12-21, `5886689` plus local changes; final logs in ignored `_scratch/p01-current/all-*`):** `/t:flashgui_tests,ansi_jp,exe_demo,hosted_demo,flashgui_benchmarks,owned_pixels` with the `flashgui` library (7 projects), Debug and Release x64, locked, 0 warnings and 0 errors. Each configuration ran twice. `flashgui_tests`: 40 cases, 39 pass, 1 skip (`ansi_japanese_layout`, no loaded CP 932 layout). `ansi_jp`: 2 cases, 1 pass, 1 skip (`ansi_layout_fallback`, no loaded layout with ANSI code page zero). Both exit **3** in every run. `owned_pixels`: 3 cases, 3 pass, 0 skips, exit 0 ([README](owned_pixels/README.md)). The skips mean those layouts were not loaded in this session, not that they are uninstalled; no system setting was changed. Not covered: hosted runtime, simulated native faults, CMake, whole solution. Skips exit 3 and are not passes. Benchmarks are measurements, not tests: [benchmarks/README.md](../benchmarks/README.md); diagnostic control studies: [benchmarks/controls](../benchmarks/controls/README.md) (not acceptance).

**Later targeted checks (2026-12-21; the whole suite was not rerun, so the counts above are not updated):** `gpu_wait_host_dx11` and `gpu_wait_unload_dx11` passed twice in Debug and Release; `ansi_decode_932`, `ansi_decode_1252`, `ansi_decode_fallback` (deterministic, `flashgui/ansi_input.h`) and the original `ansi_acp_932` passed; `ansi_japanese_layout` and `ansi_layout_fallback` still skip. A separate [source-copy build check](../tools/verify_clean/README.md) built the seven projects with 0 errors/warnings and ran no tests.

**P02 checks (Debug and Release, 2026-12-28):** [header_checks.py](header_checks.py) is a Python tool, not a registered case. From x64 Native Tools run `python -B tests/header_checks.py <absolute path to flashgui.lib>` (add `--debug` for the Debug library). It compiles each of the 18 public headers alone as C++17 in two modes, checks the source and header inventories, links a standalone consumer, checks in its link map that no part of the optional UI came along and runs nine negative controls (including the UI link map and guide mismatch). The installed-package consumer and CRT-mismatch negative are in [package/README.md](package/README.md); that consumer renders nothing. Image decoding is covered through a recording backend (`image_decoder`, `image_upload`, `image_decode_failure`), so real decoding plus GPU upload is exercised only by the GPU, owned-pixel and demo runs. The counts above predate these and are not updated.

<a id="p08-001-text-guards"></a>**P08-001 text guards (accepted 2026-12-21, local evidence).** Four permanent CPU selectors in `renderer_tests.cpp`, run with the usual `--case`: `utf8_valid`, `utf8_recovery`, `utf8_overlong`, `utf8_invalid_scalars` (strict decoding, one U+FFFD per maximal invalid subpart, draw and measure agree; they use the fake recording backend). [font_initialization.py](font_initialization.py) is a Python harness, not a registered case: from x64 Native Tools run `python -B tests/font_initialization.py`. It builds a private variant of `fonts.cpp` that redirects only the `DWriteCreateFactory` and `GetSystemFontCollection` calls, then runs seven cases against the real renderer with a scripted backend (factory and collection failure, null and non-null results, cached-font guard, cleanup retry). Unchanged production code fails 0 of 7; the fixed code passes 7 of 7. It writes under ignored `_scratch/p08-init`. The counts above predate these cases and are not updated.

**P03 selectors:** `resource_validation`, `resource_capacity`, `resource_generations`, `context_*`, `gpu_recycled_image_{dx11,dx12}`, `gpu_image_lifetime_{dx11,dx12}`, `legacy_consumer` and the model-only `frame_outcomes` (plus `context_external_dx12`; [resource_owners.py](resource_owners.py) is a Python harness, not a registered case: `python -B tests/resource_owners.py` from x64 Native Tools); scope, commands and the pre-P03 failure evidence are in [docs/testing.md](../docs/testing.md#p03-selectors). The counts above predate them.

<a id="hosted-frame-selectors"></a>**Hosted frame selectors (P17 slice A, accepted on 2026-12-22):** `hosted_frames_table`, `hosted_frames_idle`, `hosted_frames_tickets`, `hosted_frames_slots`, `hosted_frames_points`, `hosted_frames_uploads`, `hosted_frames_sequences` in [hosted_frames_tests.cpp](hosted_frames_tests.cpp): CPU only, on the ticket state machine `flashgui/hosted_frames.h`. The points and uploads cases use a stand-in backend, so these cases test no hosted backend, fence proof or upload. The counts above predate them.

<a id="hosted-dx11-selectors"></a>**Hosted DX11 cases (P17, the DX11 half of slice G; hosted slices B and C accepted on 2026-12-22):** 34 `hosted_*_dx11` cases in [hosted_dx11_tests.cpp](hosted_dx11_tests.cpp) on the application side `hosted_fixture.*`: setup and its faults, lifecycle misuse, pixels against external mode, formats and samples, every captured state of [design section 8.2](../docs/hosted_rendering_design.md#82-capture-and-restore-set), hazards, swapped context states, stream output, simulated device loss. WARP with the debug layer, whose warnings fail a case; only `hosted_hardware_dx11` uses a real driver, with `FGUI_HARDWARE=1`, and skips without it. Every case runs in a child of the [batch](#desktop) and is stopped after 65 seconds. **`missing isolated result, exit N` means the child crashed**, whatever the exit code of the runner says; 4 is an abort or CRT assertion. `hosted_out_of_memory_dx11` needs the debug heap and skips in Release. `hosted_parity_dx11` compares with external pictures taken before the first hosted frame and prints `restart N` whenever new glyphs of external mode did not match each other (Windows filling its font cache); its last line has the total. Real device removal, native call rules ([DX11 call tracer](native_hosted/README.md)) and performance are not covered here. The counts above predate these cases.

<a id="hosted-dx12-selectors"></a>**Hosted DX12 cases (P17, the DX12 half of slice G; the findings of two reviews are closed; the last three were checked by the test author only):** 80 `hosted_*_dx12` cases and `combined_hosted_dx12` in [hosted_dx12_tests.cpp](hosted_dx12_tests.cpp) (setup, order of checks, recording, pixels), [hosted_dx12_lifetime_tests.cpp](hosted_dx12_lifetime_tests.cpp) (reports, uploads, custody, loss, bytes, random sequences), [hosted_dx12_recovery_tests.cpp](hosted_dx12_recovery_tests.cpp) (who collects what a dropped context left, a new device after a loss) and [hosted_dx12_limit_tests.cpp](hosted_dx12_limit_tests.cpp) (memory limits, retained bytes, status). `hosted_dx12_fixture.*` is the application and holds an independent model of [design sections 5.2 and 6.2](../docs/hosted_rendering_design.md), which it compares after every call. WARP with the debug layer, whose warnings fail a case; the four `hosted_hardware_*_dx12` cases use a graphics card.

- **Enforcement:** [hosted_dx12_watch.cpp](hosted_dx12_watch.cpp) hooks the COM tables and the import table of the test program and judges every call that returns into it outside of a `c_host_scope`. Any case fails on a forbidden call and on a release or a rewrite of memory that an unresolved frame uses. Newer device and list interfaces are followed. **A method that is not on its list fails, even if a later version of the library may call it for a good reason:** then extend `allowed` and, for a creating method, `creator` and the injected faults.
- **Skips:** only the names in `may_skip` of [hosted_dx12_cases.h](hosted_dx12_cases.h) may skip: the four `hosted_hardware_*_dx12` cases unless `FGUI_HARDWARE=1` is set, and `hosted_out_of_memory_dx12` in Release, which has no debug heap. Any other skip, for example without a debug layer, is a failure with exit 1. Six cases need a second device on the WARP adapter and so a `d3d12.dll` with `ID3D12DeviceFactory`; without it they fail and say that.
- **Removal:** after a real one the host releases its queue before the library shuts down. WARP goes on with queued draws after `RemoveDevice` and can crash when they lose their resources.
- **DLL:** `python -B tests/hosted_module/run.py . Debug _scratch/<new folder>` from x64 Native Tools, also for Release: process exit, `FreeLibrary`, a census of the imports of the hosted sources, and that a crash in the exe or the dll shows no dialog. It runs on a private desktop.
- **Not covered:** hardware beyond the [graphics card runs](../docs/handoff.md#first-graphics-card-run), performance, GPU-based validation, and C++ allocations during setup, which end the process in the debug containers of the compiler.

The counts above predate these cases.

**Graphics card runs (2026-12-23):** the four `hosted_hardware_*_dx12` cases and `hosted_hardware_dx11` passed on one card, first in a Debug build without slice 1b, then with it installed in Debug and Release. `context_wait_timeout_dx12`, `context_recovery_{,error_,reset_}dx12`, `context_limits_modes` and `context_status_close_dx12` passed on it too, in both ([conditions and limits](../docs/handoff.md#first-graphics-card-run)).

<a id="slice-1a-selectors"></a>**Slice 1a selectors** (accepted on 2026-12-22; standalone DX12 on WARP): `context_windows_dx12`, `context_user_data_dx12`, `context_forwarded_dx12`, `context_close_reentered_dx12`, `context_off_thread_dx12`, `context_worker_reset_dx12`, `context_split_reset_dx12`, `context_custody_limit_dx12`, `context_foreign_class_dx12`, `context_unknown_event_dx12`, `context_stopped_dx12`, and the CPU case `font_uploads_stopped`. The unknown-event and stopped cases change bookkeeping; no native call fails. Injected failures are only in `native_standalone --step 5`. No hardware adapter, real device removal, visible window or performance was tested. Since slice 1b an entry of which only the window is left counts as retained, so `context_worker_reset_dx12` and `context_split_reset_dx12` expect one.

<a id="slice-1b-selectors"></a>**Slice 1b selectors** (standalone DX12 on WARP unless named otherwise): `context_config` (every mode), `wait_budget` (CPU only), `context_wait_timeout_dx12` and `context_recovery_dx12` (real clock, a queue that really stands still), `context_recovery_error_dx12`, `context_recovery_reset_dx12`, `context_status_{modes,failures_dx11,failures_dx12,recording_dx12,close_dx12,hosted_loss_dx12}`, `context_limits_modes`, `context_window_alive_dx12` (only the window is left, and somebody still has it). Some of these make a native call fail through a hook. Injected waits and wakes are in `native_standalone --step 5`. Not tested: the other selectors on a graphics card, real hangs and driver resets, a visible window whose `Present` blocks, a debugger that really holds the process.

**Final run of slice 1b (2026-12-23, the installed source, WARP, Windows 26300.10251):** the complete suite without the two cases that open a real adapter by themselves, 256 cases. Debug: 250 passed, 6 skipped. Release: 248 passed, 8 skipped. These totals are from before the Japanese layout was installed, so `ansi_japanese_layout` is among the skips. `native_standalone --step 5`: 268 passed, 27 guarded, 0 red in both.

<a id="input-event-selectors"></a>**Input event selectors** (P10-002.a; `win32_mouse_capture` in [input_tests.cpp](input_tests.cpp) is the real mouse capture, with a hidden window): `input_event_{pointer,keys,text,wheel,focus,lost_release,overflow,overflow_twice,no_event,polled,baseline,order,threads,random,frames,switch,close_dx12,allocations,capture_rule,capture_calls}` in [input_event_tests.cpp](input_event_tests.cpp). Every list also goes through a small consumer, `c_consumer`, that checks the documented guarantees. Messages are sent, not real input. `input_event_frames` uses a real library window and `c_renderer` with an empty backend, `input_event_close_dx12` a real DX12 context, both in a process of their own on the private desktop. `input_event_allocations` needs the debug heap and skips in Release.

<a id="rounded-selectors"></a>**Rounded quads:** `rounded_{corners,fit,borders,colors,edges,rejection,order}_{dx11,dx12}` and `rounded_parity` in [rounded_tests.cpp](rounded_tests.cpp), WARP with the debug layer. The reference counts 32 × 32 samples per pixel against the geometry. Straight edges have to match within one level of 255, arcs within 0.07 coverage, both backends within one level. They draw into textures of an application (hosted contexts), without a window or `Present`; external mode is covered by `gpu_external_*`. The same file pins two older shapes, `shape_image_{dx11,dx12}` (2 × 2 texels on 8 × 8 pixels against a bilinear reference) and `shape_line_{dx11,dx12}` (half a pixel wide), and `shape_flat_inputs` reads the interpolation modes from the DX11 bytecode, whose loss WARP does not show. `descriptor_equal_fade` checks the recorded instance. No hardware adapter.

<a id="draw-batch-selectors"></a>**Draw batches and parts of an image:** [draw_batch_tests.cpp](draw_batch_tests.cpp), on a recording CPU backend, no window and no device: `draw_batch_{image_rotation,nine,nine_edges,nine_invalid,sampling,same,order,clips,culled,changes,shrinks,copies,ids,remove,remove_replay,remove_churn,cleared,offset,scale,resources,owners,frames,values,out_of_memory,allocations,thread}`, `image_part_{values,sampling}`. The oracle is the same content through the draw calls: `draw_batch_same` compares 2,000 random streams of all nine kinds byte for byte, `draw_batch_culled` calculates the coverage of `pixel.hlsl` on the CPU. `shrinks`, `out_of_memory` and `allocations` need the debug heap and skip in Release. With hosted WARP contexts ([draw_batch_pixel_tests.cpp](draw_batch_pixel_tests.cpp)), [Debug at `62802cf`](../docs/handoff.md#draw-batch-checks) passed `draw_batch_pixels_{dx11,dx12}` but failed `draw_batch_uploads_dx12`. Only `draw_batch_uploads_dx12` was rerun on Debug WARP with the fixture fix; it passed. Neither run included `image_part_pixels_{dx11,dx12}`.

`image_part_pixels_sampling_{dx11,dx12}` (Debug and Release WARP, 2026-12-29) checks a green-bordered atlas, fractional sources, rotation, mirrors and two nine-slice sizes at full and half opacity. The 96 × 64 reference allows one byte step only on interpolated channels; green and alpha must match exactly. Batch replay must match immediate drawing. These are separate from `draw_batch_pixels_nine_{dx11,dx12}` and the unchanged legacy image-part checks.

<a id="drawing-modes"></a>**Drawing modes:** see the [matrix and pixel checks](../docs/testing.md#drawing-mode-regressions). Select one approved case from the repository root after building the corresponding executable. Each `--case` below starts a [batch](#desktop) of one on WARP by default; these are alternatives, not a sweep.

```bat
x64\Debug\flashgui_tests.exe --case gpu_mode_parity
x64\Debug\flashgui_tests.exe --case hosted_mode_dx11
x64\Debug\flashgui_tests.exe --case hosted_mode_dx12
```

[External](gpu_tests.md) uses a caller-owned swapchain on both APIs. [Hosted](draw_batch_pixel_tests.cpp) uses an offscreen target; DX12 checks both ordinary recording and a native pass. For the four [owned swapchain commands](owned_pixels/README.md#build-and-run), use `owned_pixels.exe` instead. Its `pixels_hosted` means `caller_window`, not `initialize_hosted`. Only those four of these seven selectors allow [graphics-card opt-in](#graphics-card).

**Private CPU helpers:** [curve_tests.cpp](curve_tests.cpp) has `curve_{reference,arcs,reversal,limits}` for device-space flattening, not tessellation or drawing. [text_units_tests.cpp](text_units_tests.cpp) has `text_units_{boundaries,mixed,malformed,indices,consumption}` for scalar boundaries, malformed input and agreement with the editor and recording renderer, not shaping or visual caret positions. The same file tests standalone DirectWrite layout with `text_layout_{bidi,clusters,lines,wrap,selection,visual,bitmap,limits}`.

<a id="layer-selectors"></a>**Layers, text weight and metrics, cursor:** [layer_tests.cpp](layer_tests.cpp). On a recording CPU backend: `layer_{order,clip,single,many_runs,commands,after_merge,abandon,skipped,streams,out_of_memory,affine_math,affine_draw,affine_input,affine_stack}`, `text_weight`, `text_metrics`; `layer_streams` compares 20,000 random frames with a model of the documented order, `layer_out_of_memory` needs the debug heap and skips in Release. On hosted WARP contexts: `layer_pixels_{dx11,dx12}`, `layer_uploads_dx12`, `renderer_input_dx11`. `window_cursor_dx12` sends `WM_SETCURSOR` and, with a button held, `WM_MOUSEMOVE` to hidden library windows, in a normal build on the graphics card. No real pointer.

<a id="window-selectors"></a>**Windows and pacing.** Without a window: `window_{styles,desc_invalid,hit_test,hit_strip,hit_fixed,hit_live,client_rect,place,limits,thread_dpi,wakes,destroyed,size_kept,shutdown_inside,shutdown_elsewhere,shutdown_drawing,shutdown_waiting,shutdown_hosted,shutdown_hosted_first,shutdown_left_open,resize_rule,resize_retried,resize_rebuilt,resize_remembered,resize_sleeps,resize_told,foreign_owner,findings,needs}` in [window_tests.cpp](window_tests.cpp), `pace_*` in [pacing_tests.cpp](pacing_tests.cpp) (a clock of the test, then the real timer with a recording backend, under 5 seconds). `window_resize_*` runs the real backends on a made up swapchain whose calls fail, without a device, `window_usage` in [window_usage.cpp](window_usage.cpp) (five example programs linked but not started; the Notes page runs on a recording backend with scripted title-bar hits, editing, save and close requests). **Passed hidden on 2026-12-24** ([result](../docs/testing.md#ui-cases)): `window_live_{frames,close,hook,messages,fullscreen,pace,refusals,child,fixed,borrowed}` in [window_live_tests.cpp](window_live_tests.cpp), real windows on the private desktop with a backend that only records ([window_backend.h](window_backend.h)), so without a device. In [window_chain_tests.cpp](window_chain_tests.cpp) the few with a swapchain: `window_chain_{plain,clear}_{dx11,dx12}` and `window_chain_{destroyed,retained,removed}_dx12` hidden, passed on WARP the same day. **Shown on WARP, 2026-12-28 (`9191dd8`):** `window_show_{plain,edges}_dx12`, `window_show_{clear,faint}_{dx11,dx12}` and the original `window_show_title_bar` passed. The redesigned Notes page has only a CPU preview. Graphics-card checks including `window_show_full_dx12` remain open ([shown cases](#shown-cases)).

<a id="ui-selectors"></a>**Optional UI** (353 cases, 334 of them without window or device). [ui_fixture.h](ui_fixture.h) has a real `c_renderer`, `c_input` and `c_ui_context` on a recording backend. Tests push events, run frames and look at results and recorded draws.

| File | `ui_*` cases |
| --- | --- |
| [ui_tests.cpp](ui_tests.cpp), 53 | Frame, ids, scopes, routing, focus, keys, wheel, cancel, limits, painter: `ids`, `same_frame`, `press_owner`, `cancel`, `resume`, `vanish`, `store`, `unwind`, `idle_value`, `tab`, `wheel`, `window_drag`, `quiet_frame` (counts allocations), `output`, `skipped`, `first_frames`, `custom`, `exclusive`, `contract`, `unfinished`, `lost_edit`, `change_ends`, `opened`, `capture`, `limits`, `painter_throws`, `filled`, `natural_width`, `value_boxes`, `paint_outside`, `large_int`, `window_keys`, `held_rescale`, `line_break`, `held_blade`, `slider_tips`, `drag_after_edit`, `problem_text`, `clip_steady`, `page_keys`, `tab_places`, `rescale_drag`, `default_place_next`, `named`, `new_parts`, `check_at`, `fade`; plots: `plot_ranges`, `plot_bars`, `plot_pointer`, `plot_scroll`, `plot_dense`, `plot_cost` (warm allocations and recording time) |
| [ui_control_tests.cpp](ui_control_tests.cpp), 20 | Places and sizes at 100 to 200 %: `drag_steady`, `theme_unfilled`, `group_title`, `scroll_steady`, `scale_change`, `check_row`, `disabled_look`, `slider_narrow`, `value_box`, `value_columns`, `tiny_negative`, `wide_value`, `text_place`, `scroll_shrinks`, `scroll_collapse`, `default_place`, `default_place_small`, `tall_window`, `cut_tips`, `style_quiet` |
| [ui_style_tests.cpp](ui_style_tests.cpp), 28 | Theme changes: `combined_theme`. Overrides: `style_{scopes,unwind,painters,controls,choice_pitch}`. Presets, sizes, and the default look with the formulas of `pixel.hlsl` calculated by the CPU: `style_values`, `style_numbers`, `style_light`, `light_preset`, `style_titles`, `style_contrast`, `style_metrics`, `transitions`, `paint_shapes`, `paint_blade`, `paint_lines`, `paint_colors`, `paint_items`, `paint_states`, `paint_moving`, `paint_odd_values`, `paint_sheet`; pixels on WARP: `look_parts_dx11`, `look_dx11`, `look_blade_dx11`, `look_lines`, `look_dx12` |
| [ui_layout_tests.cpp](ui_layout_tests.cpp), 48 | Rows, columns, areas, space, resizing and controls in areas: `tracks`, `odd_tracks`, `shared_edges`, `too_wide`, `layout_minimized`, `content_width`, `late_sizes`, `space`, `space_quiet`, `layout_settles`, `row_gaps`, `check_rows`, `columns`, `column_limit`, `area_edges`, `area_rest`, `bar_insets`, `bar_appears`, `bar_press`, `bar_none`, `bar_ring`, `bar_low`, `bar_width`, `bar_cells`, `bar_nested`, `bar_after_edit`, `narrow_labels`, `area_named`, `nested_scroll`, `nested_reveal`, `layout_drag`, `layout_scroll`, `layout_resize`, `resize`, `resize_rescale`, `resize_odd`, `filled_edges`, `filled_layout`, `placements`, `narrow_window`, `layout_quiet`, `layout_misuse`, `wrap_scrolls`, `handle_free`, `values_in_areas`, `choices_in_areas`; on WARP `pixels_layout_{dx11,dx12}` |
| [ui_choice_tests.cpp](ui_choice_tests.cpp), 53 | `combined_shortcut`, `combined_table`; variable row heights: `table_variable_{pixel,reference,anchor,million,nested,dense,invalid}`. Prefix lookup: `typeahead_{list,combo,focus,replaced,utf8}`. Keyed tables: `table_{million,anchor,keys,headers,reference,nested}`. Popups, menus, lists, tabs, tree: `popup_outside`, `popup_escape`, `popup_parents`, `popup_limit`, `popup_edit`, `popup_drag`, `drag_release_waits`, `drag_beside`, `popup_reopened`, `popup_step`, `popup_step_ends`, `step_release_waits`, `popup_early`, `popup_wheel`, `popup_focus`, `popup_resume`, `popup_place`, `popup_fits`, `bar_text`, `context`, `menu`, `toggle_radio`, `list_box`, `combo`, `tabs_nav`, `tree`, `choice_quiet`, `hover_returns`, `popup_field`, `popup_rename`, `popup_tooltip`; on WARP `pixels_popup_{dx11,dx12}` |
| [ui_behavior_tests.cpp](ui_behavior_tests.cpp), 35 | `combined_capture`. What an application may rely on when much comes together in one frame: `commit_final`, `one_edit`, `one_edit_each`, `repeat_ends`, `no_font`, `range_lost`, `popup_commits`, `told_right`, `whole_range`, `nav_rules`, `tree_rules`, `modal_keys`, `field_enter`, `list_menu`, `click_after_edit`, `later_input`, `edit_first`, `no_wait`, `wait_once`, `waiting_ends`, `same_in_one_frame`, `key_waited`, `click_keeps_row`, `click_same_row`, `click_before_close`, `waiting_drag_close`, `waiting_caret`, `waiting_popup_end`, `waiting_popup_keys`, `tab_in_order`, `press_moved`, `wait_rescaled`, `tree_leaf`, and `random_input`: two windows, all controls with a value, changing scales. `FGUI_FUZZ_SEEDS=first:count:rounds` for a longer run, `FGUI_FUZZ_TRACE=1` shows it |
| [ui_edit_tests.cpp](ui_edit_tests.cpp), 43 | `field_history`, `field_history_{clipboard,limits,live,reset,order,reused_id,live_limit}`. Text, clipboard through hooks, typed values, range slider, stepper, wrapped labels: `edit_units`, `edit_words`, `edit_line`, `field_keys`, `field_mouse`, `field_clipboard`, `field_limits`, `field_live`, `field_swap`, `field_kept`, `field_then_control`, `field_look`, `password`, `password_wait`, `plain_wait`, `typed_values`, `one_stop`, `drag_and_keys`, `range`, `int_range`, `sign_to_range`, `range_to_sign`, `number_swap`, `number_box_swap`, `stepper`, `form_steady`, `wrap`, `wrap_cache`, `wrap_invalidation`, `edit_quiet`, `edit_rescale`, `edit_width`, `seed_110088`; on WARP `pixels_edit_{dx11,dx12}` |
| [ui_notice_tests.cpp](ui_notice_tests.cpp), 24 | `notice_dismiss`, `notice_dismiss_focus`, `notice_dismiss_painter`. Tooltips, notifications, progress, badge, section: `tip_delay`, `tip_neighbor`, `tip_focus`, `tip_press`, `tip_text`, `tip_edges`, `tip_wrap`, `tip_rescale`, `tip_no_target`, `notices`, `notice_room`, `notice_heading`, `notice_blank`, `notice_hidden`, `notice_input`, `notice_order`, `notice_quiet`, `progress`, `badge`; on WARP `pixels_notices_{dx11,dx12}` |
| [ui_color_tests.cpp](ui_color_tests.cpp), 45 | Color field and shortcut field: `color_place`, `color_drag`, `color_ends`, `color_hue`, `color_bytes`, `color_hex`, `color_hex_twice`, `color_outside`, `color_old`, `color_keys`, `color_both`, `color_touched`, `color_host_bytes`, `color_channel_shown`, `color_moved_press`, `color_reopened`, `color_cancel_final`, `color_release_waits`, `color_alpha_off`, `color_final`, `color_closed_by_host`, `capture_quiet`, `key_text`, `key_capture`, `key_held`, `key_refused_held`, `key_order`, `key_one_report`, `key_slots`, `key_again`, `key_again_elsewhere`, `shortcut_pressed`, `shortcut_modifier`, `shortcut_held`, `shortcut_polled`, `shortcut_repeats`, `shortcut_hides`, `key_signs`, `key_refused_text`, `key_refused`, `key_mouse`, `key_cancel`, `key_two`; on WARP `pixels_color_{dx11,dx12}` |
| [ui_pixel_tests.cpp](ui_pixel_tests.cpp), 4 | Hosted WARP panels: `pixels_dx11`, `pixels_dx12`; combined table, plots, controls and notices: `pixels_tools_{dx11,dx12}` |

**On the 2026-12-23 tree** (WARP, Debug) only `ui_pixels_dx11` and `ui_look_dx11` of `ui_pixels_*` and `ui_look_*` have run. Those of rows, popups, text, notices and color
were not run then. A case with a window or a device runs only when whoever uses the PC agrees. See [testing](../docs/testing.md#ui-cases) for the rest.

The recording UI cases do not cover a visible window, a real mouse and keyboard, the Windows clipboard or a graphics card.

<a id="combined-selectors"></a>**Combined selectors:** six cases in [combination_tests.cpp](combination_tests.cpp) with contexts of different kinds in one process.

| Case | Covers |
| --- | --- |
| `combined_latch_dx12` | a DX12 context stops before or during an open hosted DX11 frame |
| `combined_reuse_dx12` | a stopped context object becomes hosted, then opens a window in each mode, then is hosted again |
| `combined_loss_dx12` | hosted device loss (simulated) beside DX12, and real removal of the DX12 WARP device beside a hosted context |
| `combined_refusal_dx12` | the older initializers and swapchain calls on a hosted context: refused, nothing taken |
| `combined_interleaved_dx11` | two hosted contexts on one device, in every begin and end order |
| `combined_render_mode_dx12` | every way to start a context reports its mode, `none` before and after |

They use WARP in **any** build: each case redirects the library's own device creation, so no option or special build is needed. Build `flashgui_tests` as below, then run them [through the batch](#run), one at a time with

```bat
x64\Debug\flashgui_tests.exe --case combined_latch_dx12
```

The debug layers must be installed, otherwise a case skips (exit 3). The counts above predate these cases.

[Standalone DX12 resize behavior](resize_behavior/README.md) is an opt-in CPU fixture with an intentionally red checkout baseline (P03-003.b).

[P03-003.a DX12 upload recording controls](native_upload/README.md), [P03-003.b DX12 resize controls](native_resize/README.md) and [P03-001.b / P03-004 DX12 completion controls](native_completion/README.md) and [standalone-mode DX12 fault controls](native_standalone/README.md), the [DX11 call tracer](native_hosted/README.md) for refactorings of the DX11 backends and the [DX12 call tracer](native_dx12/README.md) for those of the DX12 backend are separate private WARP workers. The resize and completion controls are red for external swapchains and caller windows until later Phase 3 slices, not passing regression runs. [Retention policy controls](retention_policy.md) are a separate CPU-only simulation with no renderer or GPU.

Captured-frame and clangd analysis is not a test result; see [MCP integrations](../docs/mcp.md). `runner.cpp` and `ansi_tests.cpp` have two compilation database entries because of the `FGUI_ANSI_JP` variant ([compdb](../tools/compdb/README.md#duplicate-tus)).

Build `tests/flashgui_tests.vcxproj` through the solution from the repository root in `cmd.exe`. Use tool-level `lock: "msbuild"` on **every** MSBuild invocation, not as a command-line switch. Follow the [build prerequisites](../docs/build.md). With vcpkg integration and manifest restore on a fresh checkout, use:

```bat
MSBuild.exe flashgui.sln /t:flashgui_tests /p:Configuration=Debug /p:Platform=x64
```

For the local preinstalled dependencies and `_scratch\vcpkg_include.props` shim only:

```bat
"C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" flashgui.sln /t:flashgui_tests /p:Configuration=Debug /p:Platform=x64 /p:VcpkgManifestInstall=false /p:ForceImportAfterCppProps=%CD%\_scratch\vcpkg_include.props
"C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" flashgui.sln /t:flashgui_tests /p:Configuration=Release /p:Platform=x64 /p:VcpkgManifestInstall=false /p:ForceImportAfterCppProps=%CD%\_scratch\vcpkg_include.props
```

## Run

**Windows and devices only through the batch, watched, and only when whoever uses the PC agrees.** Tests that create many windows or devices can disturb the desktop compositor. So a case that needs a window or a graphics device, WARP included, is started by one parent, which [desktop_batch.h](desktop_batch.h) describes and which every command below uses by itself.

```bat
x64\Debug\flashgui_tests.exe
x64\Debug\flashgui_tests.exe --list
x64\Debug\flashgui_tests.exe --case draw_order
x64\Debug\flashgui_tests.exe --batch FILE --out _scratch\<label>\<new> [--max 20]
x64\Debug\flashgui_tests.exe --batch desktop --out _scratch\<label>\<new>
```

| Command | What it does |
| --- | --- |
| no arguments | The cases that need neither a window nor a device, all in this process. Then it says how many others were left out and ends with 3. **It never opens a window** |
| `--cases FILE` | The same for the names in a file. A name that needs more is refused with 2 |
| `--case NAME` | One case. If it needs a window or a device: a batch of one. After 30 of these in ten minutes the next one is refused, because each needs a desktop |
| `--batch FILE` | Each line is one case in its own process. Several names on a line share a process, only without a device |
| `--batch desktop` | Cases needing messages, a device or a window. Defaults to WARP; excludes [shown cases](#shown-cases) and, without opt-in, [card-only cases](#graphics-card) |
| `--needs` | What each case needs: `nothing`, `messages`, `device`, `window` or `shown`. A third word marks those that `FGUI_HARDWARE=1` lets open the card |

Substitute `Release` for `Debug` to test the release build. Each run reports `PASS`, `FAIL` or `SKIP` per case and totals. Check `%ERRORLEVEL%` immediately after the command:

| Exit | Meaning |
| --- | --- |
| 0 | All selected cases passed, or listing succeeded. |
| 1 | A case failed (even if another skipped), or the runner failed. In a batch a crash, a timeout or a refused window counts as well. |
| 2 | Invalid arguments, unknown or missing name, empty registry, or empty or duplicate case name. |
| 3 | At least one skip and no failures, or cases were left out. |
| 4 | The process aborted or hit a CRT assertion. The message is on stderr, no dialog opens. |
| 5 | The case asked for a window or a device that [case_needs.cpp](case_needs.cpp) does not give it. The call never reached Windows. Also: something asked for the [graphics card](#graphics-card). |
| 6 | The batch stopped or did not start: `STOPPED` and the reason. **Not a result of the cases that were not run.** |

**Exit 3 alone is not a skip.** Several threads that abort together can also end with 3, because the CRT resets the abort handler before it calls it. A script may count 3 as skipped only if the output has the case's `SKIP` line; otherwise it is a crash. Results are flushed after each case, so a crash does not lose the earlier ones.

### Desktop

- **One at a time on the whole PC.** The parent holds the mutex `Global\flashgui_desktop_tests` for the whole batch. A second one says so, waits up to `--wait` seconds (600) and then ends with 6. A parent that was killed leaves nothing: its job ends the child, the desktop goes with the last handle, and the next launcher takes the mutex over.
- **One private desktop for all children.** A case without a window is started without one. There `CreateWindowEx`, `CreateDesktop` and `MessageBox` end the process with 5, whoever calls them, so a wrong row never shows a window to the user. Cases that need nothing are refused devices as well.
- **A pause** of 250 ms after each child. `--pause` can only make it longer.
- **It stops at once** with 6 and the name of the last case if
  - the desktop compositor (Desktop Window Manager) has another process id or start time than before the first child, or Windows has a new error report of the desktop or the card (`Critical_DWM*`, `Kernel_141*`, `Kernel_1a8*`, `Kernel_1b8*` below `ProgramData\Microsoft\Windows\WER`): a desktop can freeze without a restart of the compositor. Both are checked after each child and **once a second while it runs**; then the child is ended and has no result. If one of the two report folders cannot be read, the batch does not start. A compositor that hangs without either is **not** seen;
  - a case that did not pass names a `Present` with any other status than `S_OK`, a lost or removed device, or the graphics card. Harnesses that fake such errors say `INJECT` or `synthetic` in their log; only then their codes are not taken for real ones;
  - or at `--max` cases or `--total` seconds (1800). It does not start in the ten minutes after a restart of the compositor. **Then tell whoever uses the PC. Do not start it again.**
- **Progress:** `progress.txt` in the `--out` folder, for single cases `desktop_runs.txt` beside the program. Start time, process and start of the compositor, then every case, on the disk before its process exists. After a system crash the last `case` line without a `done` names the case.
- Cases that share a process only count if its exit code fits its totals: a crash behind the last line is a crash of all.
- Each child has its own process, job, log (`<case>.log`) and time limit (`--limit`, 65 s).

### Shown cases

`window_show_*` (`needs::shown`) open a window on the desktop of whoever sits there, for 3 to 7 seconds, `window_show_title_bar` until it is closed (with `--batch FILE --limit 300`, or the limit of a child ends it after 65 seconds). `--batch desktop` and `all` leave them out. By name they are refused without `FGUI_SHOW=1`, with exit 2 before anything is started:

```bat
set FGUI_SHOW=1
x64\Debug\flashgui_tests.exe --case window_show_plain_dx12
```

Only with the agreement of the person who sits in front of it. One at a time, with a pause. They keep all other rules of the batch, WARP included. Whether what they show is right only a person can tell; what a program can check they check.

### Graphics card

**No test opens the real graphics card by itself, however it was built.** The library asks for the fastest adapter, so [graphics_card.h](graphics_card.h) stands between: every program with `runner.cpp` puts it in front of its own calls before the first case.

1. Whoever asks for the fastest adapter, a hardware device or no adapter in particular gets **WARP**: `EnumAdapterByGpuPreference`, `D3D11CreateDevice`, `D3D11CreateDeviceAndSwapChain`, `D3D12CreateDevice`, `ID3D12DeviceFactory::CreateDevice`. `card_imports` fails if the program gets another import from `d3d11`, `d3d12` or `dxgi`, or one of the other APIs that open a card.
2. A device on any other adapter than WARP is refused before it exists: `REFUSED the graphics card`, exit 5, and the batch stops.
3. If the driver of a card is loaded into the process on some other way, the process ends with the same words before the driver runs. The names of the drivers come from the registry.

Each log begins with `CARD closed, 6 calls redirected, 1 drivers watched` and names the adapter of the first device: `ADAPTER D3D12 Microsoft Basic Render Driver, software`. **The process ends before its first case** if an import of the list cannot be redirected (another program was faster, or the DLL is delay loaded) or if the registry names no driver, as on a PC without a graphics driver. A program with a `main` of its own calls `watch_drivers` and `announce` itself.

**What this changes in the tests:**

- They do not show which adapter the library prefers. `EnumAdapterByGpuPreference` gives WARP whatever is asked for, and both tries of the DX11 backend, hardware and then WARP, arrive as WARP.
- `context_existing_dx12` always skips without `FGUI_HARDWARE=1`, so 3 is the normal exit of `--batch desktop`.
- Known gap: `ID3D12SDKConfiguration1::CreateDeviceFactory`, a second way to a device factory, is not redirected. Nobody uses it. The watch for drivers would end such a process.

**`FGUI_HARDWARE=1`** together with a mark in [case_needs.cpp](case_needs.cpp) opens the card, only with the permission of whoever uses the PC and one case at a time:

| Mark | Cases | Without `FGUI_HARDWARE=1` |
| --- | --- | --- |
| `card_use::needs` | `gpu_wait_host_dx11`, `hosted_hardware_dx11`, `hosted_hardware_{null_descriptor,rgba8,bgra8,rgb10}_dx12`, `window_show_full_dx12` | `SKIP`, left out of `--batch desktop` and `all` |
| `card_use::may` | `context_existing_dx12`, `gpu_{standalone,hosted,composition}_*`, `frame_stats_owned_*`, `window_show_{plain,clear}_dx12`, `pixels_*` of `owned_pixels` | On WARP. `context_existing_dx12` skips there by itself |

The other programs:

| Program | Card before | Now |
| --- | --- | --- |
| `native_dx12`, `native_hosted`, `native_standalone` | Never: their seam gives WARP | The same runner on top. No case is marked |
| `native_resize`, `native_completion`, `native_upload`, `native_recording` | External cases on WARP, the others through edited copies of the library | They link the present runner instead of that of the frozen source. No case is marked |
| `hosted_module` | Never: the DLL asks for WARP | Point 3 only, because the calls are in the DLL |
| `owned_pixels` | **Yes**, all four cases | WARP. `card_use::may` |
| `font_initialization.py`, `retention_policy.py`, the CPU benchmarks `recording` and `conversion` | No device | - |
| `flashgui_benchmarks`, `ab_control`, `ab_ticks` | **Yes** | **Yes, on purpose**, but only with a final `--hardware` |
| Demos | **Yes** | Not tests. Unchanged |

The [card tests](card_tests.cpp) use made up adapters, also below the library's own `initialize`. That a real WARP device is made this way needs a [run with devices](../docs/testing.md#tests-that-touch-the-desktop).

`Present` returns `DXGI_STATUS_OCCLUDED` on a private desktop and the buffers advance all the same. Nothing here proves visible output.

The harnesses `native_*` and `hosted_module` use the same parent through [desktop_batch.py](desktop_batch.py). [test_desktop_batch.py](test_desktop_batch.py) tests it with children that create nothing: results, hang, crash, killed parent, second launcher, changed process, limits. [check_case_needs.py](check_case_needs.py) runs every case with windows and devices refused and compares what each asks for first with the table. Both may run at any time:

```bat
python -B tests\test_desktop_batch.py x64\Debug\flashgui_tests.exe _scratch\<label>\<new>
python -B tests\check_case_needs.py x64\Debug\flashgui_tests.exe _scratch\<label>\<other-new>
```

### Runner

Exercise the runner itself separately. These probes use the normal result path but are never registered, listed or run by default. Expect exits **0**, **1**, **3**, **4**, **4**, respectively (`assert` needs a Debug build to test the assertion itself):

```bat
x64\Debug\flashgui_tests.exe --self-test pass
x64\Debug\flashgui_tests.exe --self-test fail
x64\Debug\flashgui_tests.exe --self-test skip
x64\Debug\flashgui_tests.exe --self-test abort
x64\Debug\flashgui_tests.exe --self-test assert
```

## Add a case

**First its row in [case_needs.cpp](case_needs.cpp)**, unless a pattern there fits. Without a row it gets a private desktop, which is right but slower. A case that calls `owned_worker` or creates a device always has its own process. Draw into a texture (`hosted_fixture.h`, `hosted_dx12_cases.h`) if the case is not about a window or `Present`.

Include `test.h` in a C++17 source compiled directly into the test executable. Register new files in the project and filters. Use a unique bare identifier at namespace scope, one definition per line. For example:

```cpp
#include "test.h"

FGUI_TEST(check_evaluates_once) {
	int calls = 0;
	FGUI_CHECK(++calls == 1);
	FGUI_CHECK(calls == 1);
}
```

`FGUI_CHECK(expression)` evaluates its argument once, even with `NDEBUG`. Parenthesize expressions containing top-level commas. A false check stops the case and reports file, line and expression. Use `FGUI_SKIP("specific missing prerequisite")` only for an unavailable prerequisite, never a known defect. A blank reason fails. Both macros unwind via C++ exceptions; use RAII for cleanup, invoke them on the runner thread and don't intercept them or use them in `noexcept` functions. Other uncaught C++ exceptions fail the case. See [regression acceptance](../docs/testing.md#regression-cases-and-acceptance-gates) for negative controls and coverage requirements.
