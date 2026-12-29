#include "pch.h"
#include "include/flashgui_dx11.h"
#include "include/flashgui_dx12.h"
#include "dx11_hosted_backend.h"
#include "dx12_hosted_backend.h"
#include "resources.h"

namespace fgui {
	std::unique_ptr<c_renderer> s_backend_access::make_renderer(std::unique_ptr<c_backend> backend, c_input& source, s_context_config config) {
		return std::unique_ptr<c_renderer>(new c_renderer(std::move(backend), nullptr, source, config));
	}

	struct s_hosted_access {
		static bool active(c_context& context) noexcept {
			if (context.m_shutdown_asked)
				context.shutdown();
			return context.m_render || context.m_window;
		}

		static const s_context_config& config(const c_context& context) noexcept { return context.m_config; }

		static void start(c_context& context, std::unique_ptr<c_backend> backend) {
			auto renderer = s_backend_access::make_renderer(std::move(backend), context.m_input, context.m_config);
			renderer->initialize();
			context.m_render = std::move(renderer);
		}
	};

	// not_initialized, wrong_mode, or ok and the backend
	template <typename t_backend>
	static hosted_status find_backend(const c_context& context, t_backend*& backend) noexcept {
		if (!context.get_renderer())
			return hosted_status::not_initialized;

		backend = dynamic_cast<t_backend*>(s_backend_access::get(context.get_renderer()));
		return backend ? hosted_status::ok : hosted_status::wrong_mode;
	}

	static void log_failure(const char* what, const char* why) noexcept {
		char message[400];
		_snprintf_s(message, _TRUNCATE, "[flashgui] Hosted %s failed: %s\n", what, why);
		OutputDebugStringA(message);
	}

	// only inside a catch block
	static s_hosted_result caught(const char* what) noexcept {
		s_hosted_result result{ hosted_status::failed, E_FAIL };
		try {
			throw;
		} catch (const s_dx11_failure& ex) {
			result.m_error = ex.m_error;
			log_failure(what, ex.what());
		} catch (const s_dx12_failure& ex) {
			result.m_error = ex.m_error;
			log_failure(what, ex.what());
		} catch (const s_dx12_refusal& ex) {
			result = { hosted_status::limit_reached };
			log_failure(what, ex.what());
		} catch (const std::bad_alloc& ex) {
			result.m_error = E_OUTOFMEMORY;
			log_failure(what, ex.what());
		} catch (const std::exception& ex) {
			log_failure(what, ex.what());
		} catch (...) {
			log_failure(what, "unknown exception");
		}
		return result;
	}

	template <typename t_backend, typename t_config>
	static s_hosted_result initialize_backend(c_context& context, const t_config& config) noexcept {
		if (s_hosted_access::active(context))
			return { hosted_status::already_initialized };
		if (!valid_config(s_hosted_access::config(context)))
			return { hosted_status::invalid_argument };

		try {
			std::unique_ptr<t_backend> backend;
			if constexpr (std::is_constructible_v<t_backend, const s_context_config&>)
				backend = std::make_unique<t_backend>(s_hosted_access::config(context));
			else
				backend = std::make_unique<t_backend>();
			const auto result = backend->initialize(config);
			if (result)
				s_hosted_access::start(context, std::move(backend));
			return result;
		} catch (...) {
			auto result = caught("initialization");
			if (const HRESULT reason = config.m_device ? config.m_device->GetDeviceRemovedReason() : S_OK; FAILED(reason))
				result = { hosted_status::device_lost, reason };
			return result;
		}
	}

	s_hosted_result initialize_hosted(c_context& context, const s_hosted_dx11_config& config) noexcept {
		return initialize_backend<c_dx11_hosted_backend>(context, config);
	}

	s_hosted_result initialize_hosted(c_context& context, const s_hosted_dx12_config& config) noexcept {
		return initialize_backend<c_dx12_hosted_backend>(context, config);
	}

	s_hosted_result begin_frame_hosted(c_context& context, const s_hosted_dx11_frame& frame) noexcept {
		c_dx11_hosted_backend* backend = nullptr;
		if (const auto status = find_backend(context, backend); status != hosted_status::ok)
			return { status };

		auto& renderer = *context.get_renderer();
		if (s_backend_access::frame_open(renderer))
			return { hosted_status::frame_open };
		if (backend->lost())
			return { hosted_status::device_lost, backend->device_error() };
		if (!frame.m_width || !frame.m_height)
			return { hosted_status::skipped };
		if (const auto result = backend->arm(frame); !result)
			return result;

		try {
			renderer.begin_frame();
			return backend->result();
		} catch (...) {
			backend->disarm();
			return caught("begin");
		}
	}

	s_hosted_result begin_frame_hosted(c_context& context, const s_hosted_dx12_frame& frame) noexcept {
		c_dx12_hosted_backend* backend = nullptr;
		if (const auto status = find_backend(context, backend); status != hosted_status::ok)
			return { status };

		auto& renderer = *context.get_renderer();
		if (s_backend_access::frame_open(renderer))
			return { hosted_status::frame_open };
		if (backend->lost())
			return { hosted_status::device_lost, backend->device_error() };
		backend->collect();
		if (!frame.m_width || !frame.m_height)
			return { hosted_status::skipped };

		try {
			if (const auto result = backend->arm(frame); !result)
				return result;
			renderer.begin_frame();
			return backend->result();
		} catch (...) {
			backend->disarm();
			const auto result = caught("begin");
			return backend->lost() ? s_hosted_result{ hosted_status::device_lost, backend->device_error() } : result;
		}
	}

	s_hosted_result record_uploads_hosted(c_context& context, ID3D12GraphicsCommandList* list) noexcept {
		c_dx12_hosted_backend* backend = nullptr;
		if (const auto status = find_backend(context, backend); status != hosted_status::ok)
			return { status };

		const auto& renderer = *context.get_renderer();
		if (!s_backend_access::frame_open(renderer) || !backend->recording())
			return { hosted_status::no_frame };
		return backend->record_uploads(list, s_backend_access::root_draws(renderer), s_backend_access::producer_draws(renderer));
	}

	s_hosted_result end_frame_hosted(c_context& context) noexcept {
		c_hosted_backend* backend = nullptr;
		if (const auto status = find_backend(context, backend); status != hosted_status::ok)
			return { status };

		auto& renderer = *context.get_renderer();
		if (!s_backend_access::frame_open(renderer))
			return { hosted_status::no_frame };

		// render->begin_frame() opened a skipped frame, close that one too
		const bool hosted = backend->recording();
		const bool upload_failed = hosted && !backend->result();
		try {
			if (upload_failed)
				renderer.abandon_frame();
			else
				renderer.end_frame();
			return hosted ? backend->result() : s_hosted_result{ hosted_status::no_frame };
		} catch (...) {
			const auto failure = caught("end");
			try {
				renderer.abandon_frame(); // resumes the interrupted cleanup
			} catch (...) {
				(void)caught("abandon");
			}
			if (upload_failed)
				return backend->result();
			auto result = backend->result();
			result.m_status = failure.m_status;
			result.m_error = failure.m_error;
			return result;
		}
	}

	s_hosted_result report_submitted(c_context& context, c_hosted_ticket ticket, ID3D12Fence* fence, UINT64 value) noexcept {
		if (!ticket)
			return { hosted_status::ok };

		c_hosted_backend* backend = nullptr;
		if (const auto status = find_backend(context, backend); status != hosted_status::ok)
			return { status };

		// d3d11 issues no tickets
		const auto dx12 = dynamic_cast<c_dx12_hosted_backend*>(backend);
		return dx12 ? dx12->report_submitted(ticket, fence, value) : s_hosted_result{ hosted_status::invalid_ticket };
	}

	s_hosted_result report_completed(c_context& context, c_hosted_ticket ticket) noexcept {
		if (!ticket)
			return { hosted_status::ok };

		c_hosted_backend* backend = nullptr;
		const auto status = find_backend(context, backend);
		return status == hosted_status::ok ? backend->report_completed(ticket) : s_hosted_result{ status };
	}

	s_hosted_result report_discarded(c_context& context, c_hosted_ticket ticket) noexcept {
		if (!ticket)
			return { hosted_status::ok };

		c_hosted_backend* backend = nullptr;
		const auto status = find_backend(context, backend);
		return status == hosted_status::ok ? backend->report_discarded(ticket) : s_hosted_result{ status };
	}

	s_hosted_result report_idle(c_context& context) noexcept {
		c_hosted_backend* backend = nullptr;
		if (const auto status = find_backend(context, backend); status != hosted_status::ok)
			return { status };
		if (s_backend_access::frame_open(*context.get_renderer()))
			return { hosted_status::frame_open };
		return backend->report_idle();
	}

	s_hosted_result shutdown_hosted(c_context& context) noexcept {
		if (!s_hosted_access::active(context))
			return { hosted_status::ok };

		c_hosted_backend* backend = nullptr;
		if (find_backend(context, backend) != hosted_status::ok)
			return { hosted_status::wrong_mode };
		if (s_backend_access::frame_open(*context.get_renderer()))
			return { hosted_status::frame_open };

		// first: the check below frees what the other thread may use
		if (s_backend_access::refuses_shutdown(*context.get_renderer()))
			return { hosted_status::busy };
		if (const auto result = backend->check_shutdown(); !result)
			return result;
		context.shutdown();
		return { context.get_renderer() ? hosted_status::busy : hosted_status::ok }; // it asks again
	}

	s_hosted_info get_hosted_info(const c_context& context) noexcept {
		c_hosted_backend* backend = nullptr;
		return find_backend(context, backend) == hosted_status::ok ? backend->info() : s_hosted_info{};
	}

	template <typename t_handle>
	static bool upload_pending(const c_context& context, t_handle handle) noexcept {
		c_hosted_backend* backend = nullptr;
		if (find_backend(context, backend) != hosted_status::ok)
			return false;

		const auto texture = s_backend_access::resources(*context.get_renderer()).resolve(handle);
		return texture && backend->upload_pending(texture);
	}

	bool is_upload_pending(const c_context& context, image_handle image) noexcept {
		return upload_pending(context, image);
	}

	bool is_upload_pending(const c_context& context, font_handle font) noexcept {
		return upload_pending(context, font);
	}
}
