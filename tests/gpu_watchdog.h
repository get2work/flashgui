#pragma once
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <thread>

namespace fgui::tests {
	// the public API can wait internally, including during teardown
	class c_gpu_watchdog {
	public:
		explicit c_gpu_watchdog(const char* context = "GPU lifecycle fixture") : m_thread([context, done = m_done.get_future()] {
			if (done.wait_for(std::chrono::seconds(60)) == std::future_status::timeout) {
				std::fflush(stdout);
				std::fprintf(stderr, "FAIL %s exceeded 60 seconds\n", context);
				std::fflush(stderr);
				std::_Exit(1);
			}
		}) {}

		~c_gpu_watchdog() {
			m_done.set_value();
			m_thread.join();
		}

	private:
		std::promise<void> m_done;
		std::thread m_thread;
	};
}
