#include "probe.h"
#include "dx12_backend.h"
#include "gpu_fixture.h"
#include "gpu_watchdog.h"
#include "resources.h"
#include "test.h"
#include <flashgui.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <tuple>

static_assert(sizeof(void*) == 8);

namespace fgui::tests::resize_probe {
	enum class path { growth, format, combined, regrow, shutdown_growth, shutdown_format };
	enum class phase { startup, idle, drawing, release, recreate, blocked, retry, shutdown };

	// identities only: no retained back buffers, candidate references or pointers into the ring
	struct s_slot {
		void* m_allocator = nullptr;
		void* m_list = nullptr;
		bool m_closed = false;
		void* m_fence = nullptr;
		UINT64 m_issued = 0;
		void* m_heap = nullptr;
		UINT8* m_ptr = nullptr;
		size_t m_size = 0;
		UINT64 m_base = 0;
		HANDLE m_event = nullptr;
	};

	struct s_pipeline {
		ID3D12PipelineState* m_pso = nullptr;
		ID3D12RootSignature* m_root = nullptr;
		UINT m_targets = 0;
		DXGI_FORMAT m_format = DXGI_FORMAT_UNKNOWN;
		DXGI_SAMPLE_DESC m_sample{};
	};

	// a retired frame slot can still have a timestamp pair awaiting a profiled begin
	struct s_tag {
		UINT64 m_id = 0;
		ID3D12Fence* m_fence = nullptr;
		UINT64 m_value = 0;
		UINT64 m_next_upload = 0;
		ID3D12QueryHeap* m_heap = nullptr;
		ID3D12Resource* m_readback = nullptr;
		const UINT64* m_ticks = nullptr;
		UINT64 m_frequency = 0;
	};

	struct s_trace {
		const char* m_case = nullptr;
		const char* m_fault = nullptr;
		bool m_regrow = false;
		bool m_shrinking = false;
		bool m_samples_released = false;
		UINT64 m_resolving = 0;
		UINT64 m_retired = 0;
		UINT64 m_resolved = 0;
		UINT m_failures = 0;
		UINT m_releases = 0;
		phase m_phase = phase::startup;
		c_gpu_fixture* m_host = nullptr;
		c_dx12_backend* m_backend = nullptr;
		UINT m_building = UINT_MAX;
		UINT m_index = UINT_MAX;
		UINT m_injected = 0;
		UINT m_starts = 0;
		UINT m_initial_closes = 0;
		UINT m_events = 0;
		UINT m_closes = 0;
		UINT m_builds = 0;
		UINT m_psos = 0;
		UINT m_waits = 0;
		UINT m_resets = 0;
		UINT m_draws = 0;
		UINT m_executes = 0;
		UINT m_signals = 0;
		UINT m_uploads = 0;
		UINT m_flushes = 0;
		UINT m_registrations = 0;
		UINT m_wakes = 0;
		UINT m_release_marker = 0;
		UINT64 m_host_marker = 0;
		ID3D12Fence* m_upload_fence = nullptr;
		HANDLE m_upload_event = nullptr;
		UINT64 m_value = 0;
		s_pipeline m_pipeline{};
		std::array<s_slot, 3> m_slots{};
		std::array<s_tag, 3> m_tags{};
	};

	static s_trace trace;

	[[noreturn]] void stop(const char* site) {
		std::fflush(stdout);
		std::fprintf(stderr, "UNSAFE case=%s phase=%d site=%s\n", trace.m_case, int(trace.m_phase), site);
		std::fflush(stderr);
		std::_Exit(1);
	}

	static void require(bool valid, const char* site) {
		if (!valid)
			stop(site);
	}

	HRESULT checked(const char* site, HRESULT hr) {
		if (hr != S_OK) {
			std::fprintf(stderr, "%s HRESULT=0x%08lx\n", site, static_cast<unsigned long>(hr));
			stop(site);
		}
		if (std::strstr(site, "SetEventOnCompletion"))
			++trace.m_registrations;
		return hr;
	}

	void host_completed(const char* site, ID3D12Device* device, ID3D12Fence* fence, UINT64 required) {
		require(device && fence && required < UINT64_MAX, site);
		const UINT64 done = fence->GetCompletedValue();
		if (done == UINT64_MAX || done < required) {
			std::fprintf(stderr, "%s fence=%p need=%llu done=%llu\n", site, fence, required, done);
			stop(site);
		}
		checked(site, device->GetDeviceRemovedReason());
	}

	static void pending(const c_dx12_backend& b, size_t i) {
		const auto& sample = b.sample_at(i);
		const auto& tag = trace.m_tags[i];
		require(!sample.m_failed && sample.m_frame_id == tag.m_id && sample.m_fence.Get() == tag.m_fence &&
			sample.m_fence_value == tag.m_value && sample.m_next_upload == tag.m_next_upload &&
			sample.m_heap.Get() == tag.m_heap && sample.m_readback.Get() == tag.m_readback &&
			sample.m_ticks == tag.m_ticks && sample.m_frequency == tag.m_frequency, "pending sample identity");
		if (tag.m_id)
			host_completed("pending sample fence", b.device.Get(), sample.m_fence.Get(), tag.m_value);
	}

	void resolving(c_dx12_backend& b, UINT64 completed_value) {
		frame("resolve_gpu_sample");
		if (!trace.m_regrow)
			return;
		const auto i = trace.m_index;
		pending(b, i);
		const auto& tag = trace.m_tags[i];
		require(tag.m_id && !trace.m_resolving && completed_value != UINT64_MAX && completed_value >= tag.m_value,
			"resolve original tag before rebind");
		if (i == 2)
			require(tag.m_fence != b.frame_resources[i].fence.Get(), "replacement fence before resolution");
		trace.m_resolving = tag.m_id;
		std::printf("resolve slot=%u id=%llu old_fence=%p:%llu completed=%llu current_fence=%p\n", i,
			tag.m_id, tag.m_fence, tag.m_value, completed_value, b.frame_resources[i].fence.Get());
	}

	static void submitted_sample(UINT i) {
		const auto& b = *trace.m_backend;
		const auto& sample = b.sample_at(i);
		const auto& fr = b.frame_resources[i];
		auto& tag = trace.m_tags[i];
		s_frame_stats stats{};
		require(render->get_frame_stats(stats) && stats.m_submitted && stats.m_frame_id == b.frame_result().m_attempt &&
			stats.m_frame_id > tag.m_id && !stats.m_gpu_missing && stats.m_gpu_valid == bool(tag.m_id) &&
			stats.m_gpu_frame_id == tag.m_id && trace.m_resolving == tag.m_id, "public delayed sample ID");
		if (!tag.m_id) {
			require(sample.m_heap && sample.m_readback && sample.m_ticks && sample.m_frequency, "initial timestamp pair");
			tag.m_heap = sample.m_heap.Get();
			tag.m_readback = sample.m_readback.Get();
			tag.m_ticks = sample.m_ticks;
			tag.m_frequency = sample.m_frequency;
		} else if (i == 2) {
			require(tag.m_id == trace.m_retired && !trace.m_resolved, "regrown fence rebind");
			trace.m_resolved = stats.m_gpu_frame_id;
		}
		trace.m_resolving = 0;
		tag.m_id = stats.m_frame_id;
		tag.m_fence = fr.fence.Get();
		tag.m_value = trace.m_slots[i].m_issued;
		tag.m_next_upload = trace.m_value + 1;
		std::printf("profile slot=%u id=%llu fence=%p:%llu public_result=%llu\n", i, tag.m_id, tag.m_fence,
			tag.m_value, stats.m_gpu_frame_id);
	}

	void samples_released(c_dx12_backend& b) {
		require(trace.m_phase == phase::shutdown && !trace.m_samples_released, "sample release phase");
		for (size_t i = 0; i < trace.m_slots.size(); ++i) {
			const auto& sample = b.sample_at(i);
			require(!sample.m_frame_id && !sample.m_fence && !sample.m_heap && !sample.m_readback && !sample.m_ticks,
				"sample release");
		}
		trace.m_samples_released = true;
	}

	static void idle(const char* site) {
		auto& b = *trace.m_backend;
		auto& host = *trace.m_host;
		require(b.hooked && b.swapchain == host.m_swapchain.Get() && b.cmd_queue == host.m_queue && b.device == host.m_dx12 &&
			!b.recording && !b.has_sample() && !b.frame_target && b.back_buffers.empty() && !b.device_lost && !b.shut_down, site);
		require(b.upload_fence.Get() == trace.m_upload_fence && b.upload_event == trace.m_upload_event &&
			b.upload_fence_value == trace.m_value && trace.m_value == trace.m_uploads + trace.m_flushes, site);
		host_completed("upload completion", b.device.Get(), trace.m_upload_fence, trace.m_value);
		require(trace.m_executes == trace.m_signals && trace.m_registrations == trace.m_wakes, site);
		for (size_t i = 0; i < trace.m_slots.size(); ++i) {
			if (trace.m_regrow)
				pending(b, i);
			const auto& entry = trace.m_slots[i];
			if (!entry.m_issued)
				continue;
			require(i < b.frame_resources.size(), "missing issued slot");
			const auto& fr = b.frame_resources[i];
			require(fr.fence.Get() == entry.m_fence && fr.fence_value == entry.m_issued, "issued slot fence/value");
			host_completed("frame completion", b.device.Get(), fr.fence.Get(), entry.m_issued);
		}
	}

	static void drain(const char* site) {
		auto& host = *trace.m_host;
		const auto prior = host.m_value;
		host.wait(site);
		require(host.m_value == prior + 1 && host.m_value > trace.m_host_marker, site);
		trace.m_host_marker = host.m_value;
		idle(site);
		require(s_backend_access::get(render.get()) == trace.m_backend && !render->get_resource_stats().m_pending_releases, site);
		std::printf("drain=%s host=%llu upload=%llu frame_signals=%u\n", site, host.m_value, trace.m_value, trace.m_signals);
	}

	void wait(HANDLE event, const char* site) {
		require(event && trace.m_registrations == trace.m_wakes + 1, site);
		const DWORD result = WaitForSingleObject(event, 10000);
		if (result != WAIT_OBJECT_0) {
			std::fprintf(stderr, "%s returned %lu\n", site, result);
			stop(site);
		}
		++trace.m_wakes;
	}

	HRESULT marker(c_dx12_backend& b, bool flush) {
		const char* site = flush ? "flush Signal" : "upload Signal";
		require(&b == trace.m_backend && b.cmd_queue == trace.m_host->m_queue && b.upload_fence.Get() == trace.m_upload_fence &&
			b.upload_event && b.upload_event == trace.m_upload_event && b.upload_fence_value == trace.m_value &&
			trace.m_value < UINT64_MAX - 1, site);
		if (flush) {
			require(trace.m_phase == phase::release || trace.m_phase == phase::recreate || trace.m_phase == phase::retry ||
				trace.m_phase == phase::shutdown, site);
			require(trace.m_host_marker && trace.m_host_marker == trace.m_host->m_value, "missing pre-flush host proof");
		} else {
			require(trace.m_phase == phase::startup && trace.m_uploads == trace.m_value + 1, site);
		}
		const HRESULT hr = checked(site, b.cmd_queue->Signal(b.upload_fence.Get(), trace.m_value + 1));
		++trace.m_value;
		return hr;
	}

	bool completed(c_dx12_backend& b, bool success, bool flush) {
		const char* site = flush ? "flush wait" : "upload wait";
		require(success && b.upload_fence_value == trace.m_value && trace.m_registrations == trace.m_wakes, site);
		host_completed(site, b.device.Get(), b.upload_fence.Get(), trace.m_value);
		if (flush)
			++trace.m_flushes;
		return true;
	}

	void flushed(c_dx12_backend& b, bool success, const char* site) {
		// fixture detach waits once before the renderer's own shutdown flush
		const UINT expected = trace.m_phase == phase::shutdown ? 2u : 1u;
		require(success && &b == trace.m_backend && trace.m_flushes == trace.m_release_marker + expected, site);
		idle(site);
		trace.m_release_marker = trace.m_flushes;
		std::printf("flush=%s fence=%p value=%llu\n", site, trace.m_upload_fence, trace.m_value);
	}

	void targets(c_dx12_backend& b) {
		if (trace.m_phase == phase::startup) {
			require(!trace.m_backend && b.upload_fence && b.upload_event == trace.m_upload_event, "initial targets");
			trace.m_backend = &b;
			trace.m_upload_fence = b.upload_fence.Get();
		} else {
			require(trace.m_phase == phase::recreate || trace.m_phase == phase::retry, "unexpected create_targets");
			require(trace.m_release_marker == trace.m_builds + trace.m_releases, "targets before release proof");
		}
		require(trace.m_backend == &b, "backend replacement");
		idle("before create_targets");
		++trace.m_builds;
	}

	void shrinking(c_dx12_backend& b, size_t index) {
		require(trace.m_regrow && trace.m_phase == phase::recreate && trace.m_releases == 2 && !trace.m_retired &&
			index == 2 && b.frame_resources.size() == 3 && trace.m_host->m_desc.BufferCount == 2, "shrink slot");
		idle("before slot release");
		const auto& tag = trace.m_tags[index];
		const auto& entry = trace.m_slots[index];
		require(tag.m_id && tag.m_fence == entry.m_fence && tag.m_value == entry.m_issued &&
			entry.m_event && b.frame_resources[index].fence_event == entry.m_event, "retiring slot identity");
		trace.m_retired = tag.m_id;
		trace.m_shrinking = true;
		std::printf("retire slot=2 id=%llu fence=%p:%llu event=%p\n", tag.m_id, tag.m_fence, tag.m_value, entry.m_event);
	}

	void starting_slot(size_t index) {
		require(index < trace.m_slots.size() && !trace.m_slots[index].m_event && !trace.m_slots[index].m_issued, "initialize live slot");
		trace.m_building = static_cast<UINT>(index);
		trace.m_slots[index] = {};
		++trace.m_starts;
		std::printf("initialize slot=%zu\n", index);
	}

	bool inject(const char* site) {
		require(trace.m_phase == phase::startup || trace.m_phase == phase::recreate || trace.m_phase == phase::retry, site);
		const std::string_view name(site);
		std::printf("construction=%s phase=%d\n", site, int(trace.m_phase));
		if (trace.m_phase != phase::recreate || !trace.m_fault || name != trace.m_fault)
			return false;
		const auto& desc = trace.m_host->m_desc;
		if (name.substr(0, 5) == "slot_") {
			if (trace.m_building != 2)
				return false;
			require(desc.BufferCount == 3, site);
		} else if (name == "vector_growth" || name == "rtv_heap") {
			require(desc.BufferCount == 3 && trace.m_backend->frame_resources.size() == 2, site);
		} else {
			require(desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM && desc.SampleDesc.Count == 1 && !desc.SampleDesc.Quality, site);
		}
		require(!trace.m_injected, "repeat injection");
		++trace.m_injected;
		std::printf("inject=%s count=%u format=%u\n", site, desc.BufferCount, unsigned(desc.Format));
		return true;
	}

	void construction_failed() {
		require(trace.m_phase == phase::recreate && trace.m_injected == 1 && !trace.m_failures, "unexpected construction failure");
		++trace.m_failures;
	}

	void created(const char* site, void* object) {
		require(object != nullptr, site);
		const std::string_view name(site);
		if (name.substr(0, 5) != "slot_")
			return;
		require(trace.m_building < trace.m_slots.size(), site);
		auto& entry = trace.m_slots[trace.m_building];
		if (name == "slot_allocator") entry.m_allocator = object;
		else if (name == "slot_list") entry.m_list = object;
		else if (name == "slot_fence") entry.m_fence = object;
		else if (name == "slot_heap") entry.m_heap = object;
		else stop(site);
	}

	HRESULT initial_close(ID3D12GraphicsCommandList* list) {
		auto& entry = trace.m_slots[trace.m_building];
		require(entry.m_list == list && list, "initial Close identity");
		checked("initial Close", list->Close());
		++trace.m_initial_closes;
		entry.m_closed = !inject("slot_close");
		return entry.m_closed ? S_OK : E_FAIL;
	}

	void mapped(ID3D12Resource* heap, UINT8* ptr, size_t size) {
		auto& entry = trace.m_slots[trace.m_building];
		require(heap == entry.m_heap && ptr && size == heap->GetDesc().Width, "slot Map identity");
		entry.m_ptr = ptr;
		entry.m_size = size;
		entry.m_base = heap->GetGPUVirtualAddress();
	}

	HANDLE new_event(bool upload) {
		if (!upload && inject("slot_event"))
			return nullptr;
		HANDLE& tracked = upload ? trace.m_upload_event : trace.m_slots[trace.m_building].m_event;
		require(!tracked, "event overwrite");
		tracked = CreateEvent(nullptr, FALSE, FALSE, nullptr);
		require(tracked != nullptr, "CreateEvent");
		++trace.m_events;
		if (!upload && trace.m_building == 2)
			std::printf("slot=2 event=%p creation=%u closes=%u\n", tracked, trace.m_events, trace.m_closes);
		return tracked;
	}

	void close_event(HANDLE event, bool upload) {
		HANDLE* tracked = upload ? &trace.m_upload_event : nullptr;
		if (!upload) {
			for (auto& entry : trace.m_slots)
				if (entry.m_event == event)
					tracked = &entry.m_event;
		}
		if (trace.m_shrinking)
			require(tracked == &trace.m_slots[2].m_event, "shrink event identity");
		else
			require(trace.m_phase == phase::shutdown && trace.m_samples_released, "unexpected event release");
		require(event && tracked && *tracked == event && CloseHandle(event), "CloseHandle");
		*tracked = nullptr;
		++trace.m_closes;
		if (trace.m_shrinking) {
			trace.m_shrinking = false;
			trace.m_slots[2] = {};
			std::printf("closed retired event=%p closes=%u\n", event, trace.m_closes);
		}
	}

	void building(const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc) {
		const auto& host = trace.m_host->m_desc;
		std::printf("attempt PSO root=%p rtvs=%u format=%u sample=%u:%u\n", desc.pRootSignature,
			desc.NumRenderTargets, unsigned(desc.RTVFormats[0]), desc.SampleDesc.Count, desc.SampleDesc.Quality);
		require(desc.NumRenderTargets == 1 && desc.RTVFormats[0] == host.Format && desc.pRootSignature &&
			desc.SampleDesc.Count == host.SampleDesc.Count && desc.SampleDesc.Quality == host.SampleDesc.Quality, "PSO request");
	}

	void built(ID3D12PipelineState* pso, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc) {
		trace.m_pipeline = { pso, desc.pRootSignature, desc.NumRenderTargets, desc.RTVFormats[0], desc.SampleDesc };
		++trace.m_psos;
		std::printf("built PSO=%p root=%p rtvs=%u format=%u sample=%u:%u\n", pso, desc.pRootSignature,
			desc.NumRenderTargets, unsigned(desc.RTVFormats[0]), desc.SampleDesc.Count, desc.SampleDesc.Quality);
	}

	void frame(const char* site) {
		require(trace.m_phase == phase::drawing && trace.m_index < trace.m_slots.size(), site);
		const auto& b = *trace.m_backend;
		require(b.targets_ready && b.frame_index == trace.m_index && b.swapchain->GetCurrentBackBufferIndex() == trace.m_index, site);
	}

	ID3D12GraphicsCommandList* command(ID3D12GraphicsCommandList* list, const char* site) {
		frame(site);
		const auto& entry = trace.m_slots[trace.m_index];
		require(list && entry.m_list == list && entry.m_closed && trace.m_resets == trace.m_executes + 1, site);
		if (std::string_view(site) == "DrawIndexedInstanced")
			++trace.m_draws;
		return list;
	}

	void slot(const s_frame_resource& resource, bool reset, ID3D12PipelineState* pso) {
		const char* site = reset ? "slot Reset entry" : "slot wait entry";
		frame(site);
		const auto& b = *trace.m_backend;
		const auto& entry = trace.m_slots[trace.m_index];
		require(&resource == &b.frame_resources[trace.m_index] && entry.m_closed && resource.fence.Get() == entry.m_fence &&
			resource.fence_event == entry.m_event && resource.fence_value == entry.m_issued &&
			resource.command_list.Get() == entry.m_list && resource.command_allocator.Get() == entry.m_allocator, site);
		if (reset) {
			require(pso && pso == trace.m_pipeline.m_pso && trace.m_waits == trace.m_resets + 1, site);
			host_completed(site, b.device.Get(), resource.fence.Get(), entry.m_issued);
			++trace.m_resets;
		} else {
			++trace.m_waits;
		}
	}

	void before_upload(c_dx12_backend& b) {
		require(trace.m_phase == phase::startup && trace.m_backend == &b, "upload Reset entry");
		idle("before upload Reset");
	}

	void execute(c_dx12_backend& b, ID3D12CommandList* list, bool upload) {
		require(&b == trace.m_backend && b.cmd_queue == trace.m_host->m_queue, "Execute queue identity");
		if (upload) {
			require(trace.m_phase == phase::startup && list == b.upload_list.Get() && trace.m_uploads == trace.m_value,
				"upload ExecuteCommandLists");
			++trace.m_uploads;
		} else {
			frame("frame ExecuteCommandLists");
			require(list == b.frame_resources[trace.m_index].command_list.Get() && trace.m_executes == trace.m_signals &&
				trace.m_resets == trace.m_executes + 1 && trace.m_draws == trace.m_resets, "frame Execute identity/order");
			++trace.m_executes;
		}
	}

	HRESULT signal(const s_frame_resource& resource, ID3D12CommandQueue* queue) {
		frame("frame Signal");
		auto& entry = trace.m_slots[trace.m_index];
		require(queue == trace.m_host->m_queue.Get() && trace.m_executes == trace.m_signals + 1 &&
			resource.fence.Get() == entry.m_fence && resource.fence_value == entry.m_issued && entry.m_issued < UINT64_MAX - 1,
			"frame Signal identity/order");
		const HRESULT hr = checked("frame Signal", queue->Signal(resource.fence.Get(), resource.fence_value + 1));
		++entry.m_issued;
		++trace.m_signals;
		return hr;
	}

	static bool same(const DXGI_SWAP_CHAIN_DESC1& a, const DXGI_SWAP_CHAIN_DESC1& b) {
		return std::memcmp(&a, &b, sizeof(a)) == 0;
	}

	static DXGI_SWAP_CHAIN_DESC1 description() {
		auto* chain = trace.m_host->m_swapchain.Get();
		DXGI_SWAP_CHAIN_DESC1 desc{};
		checked("host GetDesc1", chain->GetDesc1(&desc));
		require(desc.BufferCount >= 2 && desc.BufferCount <= trace.m_slots.size() && desc.SampleDesc.Count == 1 &&
			!desc.SampleDesc.Quality && chain->GetCurrentBackBufferIndex() < desc.BufferCount, "host description");
		return desc;
	}

	static auto identities(const c_dx12_backend& b) {
		return std::make_tuple(b.rtv_heap.Get(), b.rtv_descriptor_size, b.frame_index, b.buffer_count, b.frame_resources.size(),
			b.dxgiformat, b.sample_count, b.num_quality_levels, b.pso_triangle.Get(), b.root_sig.Get(), b.shaders.get(),
			b.shaders ? b.shaders->get_vs_blob().Get() : nullptr, b.shaders ? b.shaders->get_ps_blob().Get() : nullptr);
	}

	static bool slots(const c_dx12_backend& b, UINT count) {
		bool valid = b.frame_resources.size() == count && trace.m_events == trace.m_closes + count + 1;
		for (size_t i = 0; i < (std::max)(size_t(count), b.frame_resources.size()); ++i) {
			if (i >= b.frame_resources.size()) {
				std::printf("slot=%zu missing\n", i);
				continue;
			}
			if (i >= trace.m_slots.size())
				return false;
			const auto& fr = b.frame_resources[i];
			const auto& entry = trace.m_slots[i];
			DWORD flags = 0;
			const bool live = fr.fence_event && fr.fence_event == entry.m_event && fr.fence_event != trace.m_upload_event &&
				GetHandleInformation(fr.fence_event, &flags);
			bool distinct = true;
			for (size_t j = 0; j < i; ++j) {
				const auto& other = b.frame_resources[j];
				distinct &= fr.fence_event != other.fence_event && fr.command_allocator != other.command_allocator &&
					fr.command_list != other.command_list && fr.fence != other.fence && fr.upload_heap != other.upload_heap;
			}
			const bool complete = fr.command_allocator && fr.command_allocator.Get() == entry.m_allocator &&
				fr.command_list && fr.command_list.Get() == entry.m_list && entry.m_closed && live && distinct &&
				fr.fence && fr.fence.Get() == entry.m_fence && fr.fence_value == entry.m_issued &&
				fr.upload_heap && fr.upload_heap.Get() == entry.m_heap && fr.upload_ptr && fr.upload_ptr == entry.m_ptr &&
				fr.upload_size == entry.m_size && fr.upload_size == b.initial_upload_size && fr.upload_gpu_base &&
				fr.upload_gpu_base == entry.m_base && fr.upload_cursor <= fr.upload_size && fr.retired_heaps.empty();
			valid &= complete;
			std::printf("slot=%zu allocator=%p list=%p initial_close=%d fence=%p:%llu event=%p live=%d distinct=%d "
				"heap=%p map=%p size=%zu base=%llu complete=%d\n", i, fr.command_allocator.Get(), fr.command_list.Get(),
				int(entry.m_closed), fr.fence.Get(), fr.fence_value, HANDLE(fr.fence_event), int(live), int(distinct), fr.upload_heap.Get(),
				fr.upload_ptr, fr.upload_size, fr.upload_gpu_base, int(complete));
		}
		return valid;
	}

	// compare the failed attempt to the last committed set, and retry to the actual host description
	static bool snapshot(const char* label, const DXGI_SWAP_CHAIN_DESC1& expected, bool result) {
		const auto& b = *trace.m_backend;
		const auto& p = trace.m_pipeline;
		const auto heap = b.rtv_heap ? b.rtv_heap->GetDesc() : D3D12_DESCRIPTOR_HEAP_DESC{};
		const bool rtv = b.rtv_heap && heap.Type == D3D12_DESCRIPTOR_HEAP_TYPE_RTV && heap.NumDescriptors == expected.BufferCount &&
			heap.Flags == D3D12_DESCRIPTOR_HEAP_FLAG_NONE && b.rtv_descriptor_size &&
			b.rtv_descriptor_size == b.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
		const bool pipeline = p.m_pso && b.pso_triangle.Get() == p.m_pso && p.m_root && b.root_sig.Get() == p.m_root &&
			p.m_targets == 1 && p.m_format == expected.Format && p.m_sample.Count == expected.SampleDesc.Count &&
			p.m_sample.Quality == expected.SampleDesc.Quality && b.dxgiformat == p.m_format && b.sample_count == p.m_sample.Count &&
			b.num_quality_levels == p.m_sample.Quality && b.shaders && b.shaders->get_vs_blob() && b.shaders->get_ps_blob();
		std::printf("%s public=%d ready=%d dimensions=%ux%u window=%ux%u desc=%ux%u:%u:%u index=%u host_index=%u "
			"count=%u ring=%zu rtv=%p:%u stride=%u valid_rtv=%d\n", label, int(result), int(b.targets_ready), b.width, b.height,
			window->width, window->height, b.target_desc.Width, b.target_desc.Height, b.target_desc.BufferCount, unsigned(b.target_desc.Format),
			b.frame_index, b.swapchain->GetCurrentBackBufferIndex(), b.buffer_count, b.frame_resources.size(), b.rtv_heap.Get(),
			heap.NumDescriptors, b.rtv_descriptor_size, int(rtv));
		std::printf("key=%u:%u:%u PSO=%p root=%p vs=%p ps=%p built_format=%u pipeline_match=%d builds=%u PSOs=%u "
			"starts=%u initial_closes=%u events=%u closes=%u executes=%u signals=%u\n", unsigned(b.dxgiformat), b.sample_count,
			b.num_quality_levels, b.pso_triangle.Get(), b.root_sig.Get(), b.shaders ? b.shaders->get_vs_blob().Get() : nullptr,
			b.shaders ? b.shaders->get_ps_blob().Get() : nullptr, unsigned(p.m_format), int(pipeline), trace.m_builds, trace.m_psos,
			trace.m_starts, trace.m_initial_closes, trace.m_events, trace.m_closes, trace.m_executes, trace.m_signals);
		return slots(b, expected.BufferCount) && pipeline && rtv && same(b.target_desc, expected) && b.buffer_count == expected.BufferCount;
	}

	static bool ready(const DXGI_SWAP_CHAIN_DESC1& desc) {
		const auto& b = *trace.m_backend;
		return b.targets_ready && !b.frame_result().terminal() && b.frame_index == b.swapchain->GetCurrentBackBufferIndex() &&
			b.width == desc.Width && b.height == desc.Height && window->width == desc.Width && window->height == desc.Height &&
			b.viewport.Width == float(desc.Width) && b.viewport.Height == float(desc.Height) && !b.scissor_rect.left &&
			!b.scissor_rect.top && b.scissor_rect.right == LONG(desc.Width) && b.scissor_rect.bottom == LONG(desc.Height);
	}

	static bool check_pixels(const pixels& data, const DXGI_SWAP_CHAIN_DESC1& desc, bool drawn) {
		if (data.size() != size_t(desc.Width) * desc.Height)
			return false;
		for (UINT y = 0; y < desc.Height; ++y) {
			for (UINT x = 0; x < desc.Width; ++x) {
				const bool inside = drawn && x >= 8 && x < 32 && y >= 12 && y < 28;
				const rgba expected = inside ? rgba{ 255, 64, 17, 255 } : rgba{ 0, 81, 0, 156 };
				const auto& pixel = data[size_t(y) * desc.Width + x];
				if (pixel != expected) {
					std::printf("pixel mismatch (%u,%u) got=%d,%d,%d,%d inside=%d\n", x, y,
						pixel[0], pixel[1], pixel[2], pixel[3], int(inside));
					return false;
				}
			}
		}
		return true;
	}

	static void draw(bool abandon = false) {
		render->begin_frame();
		render->draw_quad({ 8, 12 }, { 24, 16 }, { 1.f, 64.f / 255, 17.f / 255, 1.f });
		if (abandon)
			render->abandon_frame();
		else
			render->end_frame();
	}

	static UINT traverse(const DXGI_SWAP_CHAIN_DESC1& desc, bool stats) {
		auto& host = *trace.m_host;
		auto& b = *trace.m_backend;
		UINT verified = 0, seen = 0;
		render->set_frame_stats(stats);
		for (UINT i = 0; i < desc.BufferCount; ++i) {
			require(same(description(), desc) && ready(desc), "before buffer traversal");
			const UINT index = b.swapchain->GetCurrentBackBufferIndex();
			require(!(seen & (1u << index)), "repeated buffer");
			seen |= 1u << index;
			host.clear();
			const auto attempt = b.frame_result().m_attempt;
			const auto issued = trace.m_signals;
			trace.m_index = index;
			trace.m_phase = phase::drawing;
			draw();
			if (trace.m_regrow && stats)
				submitted_sample(index);
			trace.m_phase = phase::idle;
			trace.m_index = UINT_MAX;
			drain("after draw");
			const auto result = b.frame_result();
			require(result.m_attempt == attempt + 1 && result.m_slot == index && result.m_recording == frame_recording::closed &&
				result.m_issued && !result.m_signal_error && result.m_present == frame_present::external && !result.terminal() &&
				trace.m_signals == issued + 1 && b.swapchain->GetCurrentBackBufferIndex() == index, "draw result");
			const bool pixels_ok = check_pixels(host.readback(), desc, true);
			verified += pixels_ok;
			std::printf("readback=%ux%u format=%u stats=%d index=%u attempt=%llu pixels=%d\n", desc.Width, desc.Height,
				unsigned(desc.Format), int(stats), index, result.m_attempt, int(pixels_ok));
			host.present();
			drain("host Present/post_present");
			require(b.frame_index == b.swapchain->GetCurrentBackBufferIndex(), "post_present index");
		}
		return verified;
	}

	static bool skipped(const DXGI_SWAP_CHAIN_DESC1& desc, bool abandon) {
		auto& b = *trace.m_backend;
		const auto attempt = b.frame_result().m_attempt;
		const auto index = b.swapchain->GetCurrentBackBufferIndex();
		const auto executes = trace.m_executes;
		const auto signals = trace.m_signals;
		trace.m_phase = phase::blocked;
		render->set_frame_stats(!abandon);
		draw(abandon);
		drain("skipped attempt");
		const auto result = b.frame_result();
		const bool pixels_ok = check_pixels(trace.m_host->readback(), desc, false);
		std::printf("skip=%s attempt=%llu executes=%u signals=%u renderer_presents=0 unchanged=%d\n",
			abandon ? "abandon" : "end", result.m_attempt, trace.m_executes - executes, trace.m_signals - signals, int(pixels_ok));
		return result.m_attempt == attempt + 1 && !result.terminal() && !result.m_issued && result.m_slot == UINT32_MAX &&
			result.m_recording == frame_recording::skipped && result.m_present == frame_present::not_attempted &&
			!b.targets_ready && !b.width && !b.height && b.swapchain->GetCurrentBackBufferIndex() == index && pixels_ok &&
			trace.m_executes == executes && trace.m_signals == signals;
	}

	static bool unchanged(const DXGI_SWAP_CHAIN_DESC1& desc, UINT index) {
		auto& host = *trace.m_host;
		UINT presents = 0;
		checked("host GetLastPresentCount", host.m_swapchain->GetLastPresentCount(&presents));
		const auto current = host.m_swapchain->GetCurrentBackBufferIndex();
		std::printf("host index=%u seed_index=%u presents=%u seed_presents=%u\n", current, index, presents, host.m_present_count);
		return current == index && presents == host.m_present_count && check_pixels(host.readback(), desc, false);
	}

	static bool recreate(const DXGI_SWAP_CHAIN_DESC1& desc, phase stage) {
		drain(stage == phase::retry ? "before retry" : "before recreate");
		require(same(description(), desc), "changed host description");
		trace.m_phase = stage;
		const auto builds = trace.m_builds;
		const bool result = recreate_swapchain_buffers();
		idle("after recreate");
		require(trace.m_builds == builds + 1 && same(description(), desc), "recreate call count/description");
		return result;
	}

	static DXGI_SWAP_CHAIN_DESC1 resize(UINT count, DXGI_FORMAT format, UINT width = 128, UINT height = 80) {
		auto& host = *trace.m_host;
		drain("before public release");
		trace.m_phase = phase::release;
		const auto prior = trace.m_release_marker;
		release_swapchain_buffers();
		idle("after public release");
		require(!trace.m_backend->targets_ready && trace.m_release_marker == prior + 1, "public release");
		++trace.m_releases;
		host.resize(width, height, count, format);
		const auto next = description();
		require(same(next, host.m_desc), "resized description");
		host.clear();
		require(check_pixels(host.readback(), next, false), "resized host seed");
		return next;
	}

	static void prepare_regrowth(const DXGI_SWAP_CHAIN_DESC1& original) {
		for (const UINT count : { 3u, 2u }) {
			const bool shrink = count == 2;
			const auto desc = shrink ? resize(count, original.Format, original.Width, original.Height) : resize(count, original.Format);
			const auto index = trace.m_host->m_swapchain->GetCurrentBackBufferIndex();
			const bool result = recreate(desc, phase::recreate);
			const bool complete = snapshot(shrink ? "shrink" : "first growth", desc, result);
			require(result && complete && ready(desc) && unchanged(desc, index) && !trace.m_injected, "regrow preparation");
			require(!trace.m_shrinking && trace.m_events == 4 && trace.m_closes == UINT(shrink) &&
				bool(trace.m_retired) == shrink && bool(trace.m_slots[2].m_event) != shrink, "shrink event balance");
			require(traverse(desc, true) == count, "regrow preparation readback");
		}
		require(trace.m_tags[2].m_id == trace.m_retired && !trace.m_resolved && same(original, description()),
			"pending sample through shrink");
	}

	static void exercise(const char* name, path mode, const char* fault = nullptr) {
		const bool healthy = !fault;
		const bool shutdown = mode == path::shutdown_growth || mode == path::shutdown_format;
		const bool two = mode == path::format || mode == path::shutdown_format;
		const bool bgra = two || mode == path::combined;
		c_gpu_watchdog watchdog("UNSAFE native resize");
		c_gpu_fixture host(gpu_api::dx12);
		if (!host.m_layer || !host.m_debug)
			FGUI_SKIP("DX12 and DXGI debug layers required");
		trace = {};
		trace.m_case = name;
		trace.m_regrow = mode == path::regrow;
		trace.m_host = &host;
		require(host.m_queue->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT, "host queue type");
		const auto old = description();
		require(old.Width == 96 && old.Height == 64 && old.BufferCount == 2 && old.Format == DXGI_FORMAT_R8G8B8A8_UNORM,
			"initial host description");
		host.attach();
		auto& b = *trace.m_backend;
		drain("initial uploads");
		require(trace.m_uploads == 4 && snapshot("startup", old, true) && ready(old), "initial target set");
		require(traverse(old, false) == old.BufferCount, "initial readback");
		if (trace.m_regrow)
			prepare_regrowth(old);
		const auto previous = identities(b);
		const auto next = resize(two ? 2u : 3u, bgra ? DXGI_FORMAT_B8G8R8A8_UNORM : old.Format);
		const auto seed_index = b.swapchain->GetCurrentBackBufferIndex();
		trace.m_fault = fault;
		bool result = recreate(next, phase::recreate);
		trace.m_fault = nullptr;
		bool partial = false, blocked = false, rejected = true;
		if (!healthy) {
			const bool retained = snapshot("failure", old, result) && identities(b) == previous;
			const bool invalidated = !b.buffer_count && !b.target_desc.BufferCount && !b.rtv_heap && b.frame_resources.empty() &&
				!b.pso_triangle && !b.root_sig && !b.shaders && trace.m_events == trace.m_closes + 1;
			partial = !retained && !invalidated;
			rejected = !result && !b.targets_ready && !b.width && !b.height && !b.frame_result().terminal() &&
				window->width == old.Width && window->height == old.Height;
			std::printf("rollback retained=%d invalidated=%d rejected=%d\n", int(retained), int(invalidated), int(rejected));
			if (!b.targets_ready && !b.frame_result().terminal()) {
				blocked = unchanged(next, seed_index);
				blocked &= skipped(next, false);
				if (!shutdown)
					blocked &= skipped(next, true);
			}
			if (!shutdown)
				result = recreate(next, phase::retry);
		}

		const bool complete = !shutdown && snapshot(healthy ? "healthy" : "retry", next, result) && ready(next);
		const bool preserved = unchanged(next, seed_index);
		const bool safe = result && complete && preserved;
		const char* retry = shutdown ? "shutdown" : !result ? "rejected" : complete ? "verified" : "false_ready";
		if (trace.m_regrow && safe) {
			require(trace.m_events == 5 && trace.m_closes == 1 && trace.m_slots[2].m_event &&
				trace.m_slots[2].m_fence != trace.m_tags[2].m_fence && !trace.m_slots[2].m_issued, "replacement slot 2");
		}
		// a stale PSO or even one incomplete slot forbids another begin, regardless of current index
		const UINT verified = safe ? traverse(next, true) : 0;
		drain("before teardown");
		if (trace.m_regrow) {
			std::printf("regrow retired_id=%llu resolved_id=%llu pending_id=%llu\n", trace.m_retired, trace.m_resolved, trace.m_tags[2].m_id);
			require(safe ? trace.m_resolved == trace.m_retired : !trace.m_resolved && trace.m_tags[2].m_id == trace.m_retired,
				"slot 2 delayed result");
		}
		const auto before_shutdown = trace.m_flushes;
		trace.m_phase = phase::shutdown;
		host.finish();
		const bool balanced = trace.m_events == trace.m_closes && !trace.m_upload_event && !render && !window &&
			trace.m_samples_released && trace.m_flushes == before_shutdown + 2 && trace.m_release_marker == trace.m_flushes;
		std::printf("teardown events=%u closes=%u uploads=%u flushes=%u registrations=%u wakes=%u waits=%u resets=%u "
			"draws=%u executes=%u signals=%u renderer_presents=0\n", trace.m_events, trace.m_closes, trace.m_uploads,
			trace.m_flushes, trace.m_registrations, trace.m_wakes, trace.m_waits, trace.m_resets, trace.m_draws, trace.m_executes, trace.m_signals);
		std::printf("RESIZE case=%s injected=%u partial=%d blocked=%d retry=%s slots=%u\n", name, trace.m_injected,
			int(partial), int(blocked), retry, verified);
		std::fflush(stdout);
		FGUI_CHECK(trace.m_injected == unsigned(!healthy) && trace.m_failures == trace.m_injected && rejected);
		FGUI_CHECK(blocked == !healthy && preserved && balanced);
		FGUI_CHECK(trace.m_releases == (trace.m_regrow ? 3u : 1u));
		FGUI_CHECK(trace.m_builds == 1 + trace.m_releases + UINT(!healthy && !shutdown));
		if (shutdown) {
			FGUI_CHECK(!safe && !verified);
			FGUI_CHECK(!partial);
			return;
		}
		FGUI_CHECK(!safe || verified == next.BufferCount);
		FGUI_CHECK(!partial && safe && verified == next.BufferCount);
	}
}

using fgui::tests::resize_probe::exercise;
using fgui::tests::resize_probe::path;

FGUI_TEST(healthy_growth) { exercise("healthy_growth", path::growth); }
FGUI_TEST(rtv_heap) { exercise("rtv_heap", path::growth, "rtv_heap"); }
FGUI_TEST(vector_growth) { exercise("vector_growth", path::growth, "vector_growth"); }
FGUI_TEST(slot_allocator) { exercise("slot_allocator", path::growth, "slot_allocator"); }
FGUI_TEST(slot_list) { exercise("slot_list", path::growth, "slot_list"); }
FGUI_TEST(slot_close) { exercise("slot_close", path::growth, "slot_close"); }
FGUI_TEST(slot_fence) { exercise("slot_fence", path::growth, "slot_fence"); }
FGUI_TEST(slot_heap) { exercise("slot_heap", path::growth, "slot_heap"); }
FGUI_TEST(slot_map) { exercise("slot_map", path::growth, "slot_map"); }
FGUI_TEST(slot_event) { exercise("slot_event", path::growth, "slot_event"); }
FGUI_TEST(healthy_format) { exercise("healthy_format", path::format); }
FGUI_TEST(vs_blob) { exercise("vs_blob", path::format, "vs_blob"); }
FGUI_TEST(ps_blob) { exercise("ps_blob", path::format, "ps_blob"); }
FGUI_TEST(root_serialize) { exercise("root_serialize", path::format, "root_serialize"); }
FGUI_TEST(root_create) { exercise("root_create", path::format, "root_create"); }
FGUI_TEST(input_layout) { exercise("input_layout", path::format, "input_layout"); }
FGUI_TEST(input_layout_copy) { exercise("input_layout_copy", path::format, "input_layout_copy"); }
FGUI_TEST(graphics_pso) { exercise("graphics_pso", path::format, "graphics_pso"); }
FGUI_TEST(healthy_combined) { exercise("healthy_combined", path::combined); }
FGUI_TEST(combined_graphics_pso) { exercise("combined_graphics_pso", path::combined, "graphics_pso"); }
FGUI_TEST(healthy_regrow) { exercise("healthy_regrow", path::regrow); }
FGUI_TEST(regrow_slot_list) { exercise("regrow_slot_list", path::regrow, "slot_list"); }
FGUI_TEST(regrow_slot_allocator) { exercise("regrow_slot_allocator", path::regrow, "slot_allocator"); }
FGUI_TEST(shutdown_slot_event) { exercise("shutdown_slot_event", path::shutdown_growth, "slot_event"); }
FGUI_TEST(shutdown_graphics_pso) { exercise("shutdown_graphics_pso", path::shutdown_format, "graphics_pso"); }
