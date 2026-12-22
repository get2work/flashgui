#include "bench.h"
#include <cstdlib>
#include <malloc.h>
#include <new>

// replaces the global allocation functions of this executable, which statically links flashgui.lib and the C++ runtime:
// every operator new of the benchmark, the standard library and the renderer lands here. malloc, HeapAlloc, COM, DirectWrite,
// the D3D runtimes and the drivers allocate elsewhere and are not counted

namespace {
	thread_local fgui::bench::s_alloc_counters counters{};

	void* allocate(std::size_t size) {
		++counters.m_count;
		counters.m_bytes += size;
		for (;;) {
			if (void* memory = std::malloc(size ? size : 1))
				return memory;
			const std::new_handler handler = std::get_new_handler();
			if (!handler)
				throw std::bad_alloc();
			handler();
		}
	}

	void* allocate(std::size_t size, std::align_val_t alignment) {
		++counters.m_count;
		counters.m_bytes += size;
		for (;;) {
			if (void* memory = _aligned_malloc(size ? size : 1, static_cast<std::size_t>(alignment)))
				return memory;
			const std::new_handler handler = std::get_new_handler();
			if (!handler)
				throw std::bad_alloc();
			handler();
		}
	}

	template <typename... t_args>
	void* allocate_nothrow(t_args... args) noexcept {
		try {
			return allocate(args...);
		} catch (...) {
			return nullptr;
		}
	}
}

namespace fgui::bench {
	s_alloc_counters alloc_counters() noexcept {
		return counters;
	}
}

void* operator new(std::size_t size) { return allocate(size); }
void* operator new[](std::size_t size) { return allocate(size); }
void* operator new(std::size_t size, const std::nothrow_t&) noexcept { return allocate_nothrow(size); }
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept { return allocate_nothrow(size); }
void* operator new(std::size_t size, std::align_val_t alignment) { return allocate(size, alignment); }
void* operator new[](std::size_t size, std::align_val_t alignment) { return allocate(size, alignment); }
void* operator new(std::size_t size, std::align_val_t alignment, const std::nothrow_t&) noexcept { return allocate_nothrow(size, alignment); }
void* operator new[](std::size_t size, std::align_val_t alignment, const std::nothrow_t&) noexcept { return allocate_nothrow(size, alignment); }

void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }
void operator delete(void* memory, const std::nothrow_t&) noexcept { std::free(memory); }
void operator delete[](void* memory, const std::nothrow_t&) noexcept { std::free(memory); }
void operator delete(void* memory, std::align_val_t) noexcept { _aligned_free(memory); }
void operator delete[](void* memory, std::align_val_t) noexcept { _aligned_free(memory); }
void operator delete(void* memory, std::size_t, std::align_val_t) noexcept { _aligned_free(memory); }
void operator delete[](void* memory, std::size_t, std::align_val_t) noexcept { _aligned_free(memory); }
void operator delete(void* memory, std::align_val_t, const std::nothrow_t&) noexcept { _aligned_free(memory); }
void operator delete[](void* memory, std::align_val_t, const std::nothrow_t&) noexcept { _aligned_free(memory); }
