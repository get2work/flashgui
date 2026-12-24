#pragma once
#include <cstdint>

#include "backend.h"
#include "include/flashgui.h"
#include "include/flashgui/hosted.h"

namespace fgui {

	// what the hosted backends share. window, target size and presentation are the host's, so calls about them do nothing
	class c_hosted_backend : public c_backend {
	public:
		c_hosted_backend() noexcept { set_mode(render_mode::hosted); }

		void post_present() override {}
		void wait_for_gpu() override {}
		void set_vsync(bool) override {}

		// only the reported size, an open frame keeps its own. 0 makes recreate_swapchain_buffers fail
		void release_resources() override { set_size(0, 0); }
		void resize(uint32_t, uint32_t) override { set_size(0, 0); }

		uint32_t get_width() const override { return m_width; }
		uint32_t get_height() const override { return m_height; }
		bool is_device_lost() const override { return m_device_error != 0; }

		// a loss is final. the device is asked until it names a documented reason itself, a call can report removal before it does
		bool lost() noexcept {
			if (!m_loss_confirmed) {
				const int32_t reason = removed_reason();
				m_loss_confirmed = removal_documented(reason);
				if (m_loss_confirmed || !m_device_error)
					lose(reason);
			}
			return m_device_error != 0;
		}
		int32_t device_error() const noexcept { return m_device_error; }

		// nothing here ever comes back, but the device is asked
		bool recover() noexcept override { return !lost() && !stopped(); }

		s_context_status status() const noexcept override {
			s_context_status result = c_backend::status();
			if (m_device_error) {
				result.m_failure = m_loss_confirmed ? context_failure::device_lost : context_failure::device_unconfirmed;
				result.m_first_failure = result.m_failure;
				result.m_error = m_device_error;
			}
			return result;
		}

		bool recording() const noexcept { return m_recording; }

		// begin failed before it reached the backend
		void disarm() noexcept { m_armed = false; }

		// of the last hosted frame, complete once the renderer ended it
		const s_hosted_result& result() const noexcept { return m_result; }

		// the defaults are what a backend without tickets answers. the caller has handled empty tickets, open frames in
		// report_idle, and a context that is not hosted
		virtual s_hosted_result report_completed(c_hosted_ticket) noexcept { return { hosted_status::invalid_ticket }; }
		virtual s_hosted_result report_discarded(c_hosted_ticket) noexcept { return { hosted_status::invalid_ticket }; }
		virtual s_hosted_result report_idle() noexcept {
			return lost() ? s_hosted_result{ hosted_status::device_lost, m_device_error } : s_hosted_result{ hosted_status::ok };
		}
		// ok if shutdown releases everything, otherwise why not. frees what the gpu has finished
		virtual s_hosted_result check_shutdown() noexcept { return { hosted_status::ok }; }
		virtual s_hosted_info info() const noexcept { return {}; }
		virtual bool upload_pending(texture_handle) const noexcept { return false; }

	protected:
		// HRESULT, S_OK while the device works
		virtual int32_t removed_reason() const noexcept = 0;

		void lose(int32_t error) noexcept {
			if (error >= 0)
				return;
			m_device_error = error;
			set_size(0, 0);
		}

		void set_size(uint32_t width, uint32_t height) noexcept {
			m_width = width;
			m_height = height;
		}

		bool m_armed = false;     // begin_frame_hosted checked a frame that begin_frame is about to open
		bool m_recording = false;
		s_hosted_result m_result{};

	private:
		uint32_t m_width = 0;
		uint32_t m_height = 0;
		int32_t m_device_error = 0;
		bool m_loss_confirmed = false; // by the device, as shutdown_hosted needs it
	};
}
