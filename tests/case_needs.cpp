#include "test.h"
#include <iterator>

// what each case of flashgui_tests, ansi_jp and owned_pixels asks windows for. a case without a row gets a private desktop, which is always
// right, only slower. one that asks for more than its row ends with exit 5 before it happens. check_case_needs.py shows what each asks for first
namespace fgui::tests {
	static constexpr s_need rows[] = {
		// calculations, and drawing for a backend that records. all of them share one process
		{ "ansi_decode_*", needs::nothing }, { "batch_*", needs::nothing }, { "card_*", needs::nothing }, { "descriptor_values", needs::nothing }, { "draw_batch_*", needs::nothing }, { "frame_outcomes", needs::nothing },
		{ "curve_reference", needs::nothing }, { "curve_arcs", needs::nothing }, { "curve_reversal", needs::nothing }, { "curve_limits", needs::nothing },
		{ "curve_fill", needs::nothing }, { "curve_winding", needs::nothing }, { "curve_topology", needs::nothing },
		{ "curve_caps", needs::nothing }, { "curve_joins", needs::nothing }, { "curve_mesh_limits", needs::nothing },
		{ "effect_*", needs::nothing }, { "preview_*", needs::nothing },
		{ "frame_stats_samples", needs::nothing }, { "hosted_frames_*", needs::nothing }, { "image_decoder", needs::nothing }, { "image_part_*", needs::nothing },
		{ "input_click_long_press", needs::nothing }, { "input_event_*", needs::nothing }, { "layer_*", needs::nothing }, { "legacy_consumer", needs::nothing },
		{ "renderer_target_*", needs::nothing }, { "resource_generations", needs::nothing }, { "retention_*", needs::nothing }, { "shape_flat_inputs", needs::nothing },
		{ "text_*", needs::nothing }, { "ui_*", needs::nothing }, { "wait_budget", needs::nothing },
		{ "pace_*", needs::nothing }, { "window_styles", needs::nothing }, { "window_desc_invalid", needs::nothing }, { "window_hit_*", needs::nothing },
		{ "window_client_rect", needs::nothing }, { "window_place", needs::nothing }, { "window_limits", needs::nothing }, { "window_wakes", needs::nothing }, { "window_thread_dpi", needs::nothing },
		{ "window_destroyed", needs::nothing }, { "window_size_kept", needs::nothing }, { "window_shutdown_*", needs::nothing }, { "window_resize_*", needs::nothing },
		{ "window_foreign_owner", needs::nothing }, { "window_needs", needs::nothing }, { "window_findings", needs::nothing },
		{ "window_usage", needs::nothing },

		// hidden windows for messages, no device. they share a process as well
		{ "ansi_*", needs::messages }, { "descriptor_*", needs::messages }, { "dpi_*", needs::messages }, { "draw_order", needs::messages },
		{ "font_uploads_stopped", needs::messages }, { "frame_stats_lifecycle", needs::messages }, { "image_decode_failure", needs::messages },
		{ "image_upload", needs::messages }, { "input_*", needs::messages }, { "input_event_focus", needs::messages },
		{ "input_event_keys", needs::messages }, { "input_event_lost_release", needs::messages },
		{ "input_event_pointer", needs::messages }, { "input_event_text", needs::messages },
		{ "input_event_wheel", needs::messages }, { "lifecycle_*", needs::messages }, { "outline_arguments", needs::messages },
		{ "renderer_clips", needs::messages }, { "resource_capacity", needs::messages }, { "resource_validation", needs::messages },
		{ "utf8_*", needs::messages },

		// a device and textures
		{ "combined_interleaved_dx11", needs::device }, { "draw_batch_pixels_*", needs::device }, { "draw_batch_uploads_dx12", needs::device },
		{ "hosted_*", needs::device }, { "image_part_pixels_*", needs::device }, { "layer_pixels_*", needs::device },
		{ "layer_uploads_dx12", needs::device }, { "renderer_input_dx11", needs::device }, { "rounded_*", needs::device }, { "shape_*", needs::device },
		{ "ui_look_*", needs::device }, { "ui_pixels_*", needs::device },

		// of those with a longer row above. the first two need no device, but a process of their own
		{ "input_event_frames", needs::window }, { "input_event_switch", needs::window }, { "input_event_close_dx12", needs::window },
		{ "hosted_beside_window_dx12", needs::window }, { "hosted_collectors_dx12", needs::window },
		{ "hosted_contexts_dx11", needs::window }, { "hosted_custody_dx12", needs::window }, { "hosted_exhaustion_dx12", needs::window },
		{ "hosted_lifecycle_dx11", needs::window }, { "hosted_lost_beside_window_dx12", needs::window }, { "hosted_parity_dx11", needs::window },
		{ "hosted_parity_dx12", needs::window }, { "hosted_retained_limit_dx12", needs::window }, { "hosted_retained_window_dx12", needs::window },
		{ "hosted_rules_dx12", needs::window }, { "hosted_standalone_dx11", needs::window }, { "hosted_swapchain_dx11", needs::window },
		{ "hosted_swapchain_dx12", needs::window }, { "hosted_wrong_mode_dx11", needs::window }, { "hosted_wrong_mode_dx12", needs::window },

		// library windows with a descriptor. few have a swapchain, and those for eyes open on the desktop of the user
		{ "window_live_*", needs::messages }, { "window_chain_*", needs::window }, { "window_show_*", needs::shown },
		{ "window_show_plain_dx12", needs::shown, card_use::may }, { "window_show_clear_dx12", needs::shown, card_use::may },
		{ "window_show_full_dx12", needs::shown, card_use::needs },

		// the only ones that FGUI_HARDWARE=1 lets open the graphics card
		{ "context_existing_dx12", needs::window, card_use::may }, { "frame_stats_owned_*", needs::window, card_use::may },
		{ "gpu_composition_*", needs::window, card_use::may }, { "gpu_hosted_*", needs::window, card_use::may },
		{ "gpu_standalone_*", needs::window, card_use::may }, { "pixels_*", needs::window, card_use::may }, // of owned_pixels
		{ "gpu_wait_host_dx11", needs::window, card_use::needs }, { "hosted_hardware_*", needs::device, card_use::needs }
	};

	static const s_needs_table table(rows, std::size(rows));
}
