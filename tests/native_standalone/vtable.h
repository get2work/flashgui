#pragma once
#include <cstddef>

namespace fgui::tests::standalone {
	struct s_slots {
		size_t m_get_device;
		struct {
			size_t m_queue, m_allocator, m_list, m_fence, m_resource, m_heap, m_root, m_pso, m_srv, m_queries, m_removed;
		} m_device;
		struct {
			size_t m_execute, m_signal, m_wait;
		} m_queue;
		size_t m_allocator_reset;
		struct {
			size_t m_close, m_reset, m_barrier, m_copy_buffer, m_copy_texture, m_pso, m_root, m_heaps, m_table, m_vertices, m_indices, m_draw, m_query, m_resolve;
		} m_list;
		struct {
			size_t m_completed, m_register;
		} m_fence;
		struct {
			size_t m_map, m_unmap;
		} m_resource;
		struct {
			size_t m_gpu_adapter, m_hwnd_chain;
		} m_factory;
		struct {
			size_t m_present, m_buffer, m_resize, m_desc, m_index;
		} m_chain;
	};

	extern const s_slots slots;
}
