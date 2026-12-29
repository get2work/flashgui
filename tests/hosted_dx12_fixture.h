#pragma once
#include "gpu_fixture.h"
#include <flashgui_dx12.h>
#include <functional>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <vector>

// the application side of the hosted d3d12 tests, and an independent judge of what the library does natively
namespace fgui::tests {
	enum class native : uint8_t { device, queue, allocator, list, fence, resource, import, count };

	// places in the com tables, fixed by the abi
	enum dx12_slot : UINT {
		get_device = 7,
		create_pipeline = 10, check_feature = 13, create_descriptors = 14, create_root_signature = 16, create_view = 18, create_rtv = 20, create_resource = 27,
		create_heap = 28, create_placed = 29, removed_reason = 37,
		queue_execute = 10, queue_signal = 14, queue_wait = 15,
		allocator_reset = 8,
		import_blob = 0, import_serialize = 1, // free functions of the setup
		list_type = 8, list_close = 9, list_reset = 10, list_draw = 12, list_draw_indexed = 13, list_copy_texture = 16, list_topology = 20,
		list_viewports = 21, list_scissors = 22, list_blend_factor = 23, list_pipeline = 25, list_barrier = 26, list_descriptors = 28,
		list_root = 30, list_table = 32, list_constants = 36, list_indices = 43, list_vertices = 44, list_targets = 46, list_clear_rtv = 48,
		fence_value = 8, fence_event = 9, fence_signal = 10,
		resource_map = 8
	};

	// calls inside of it are the application's, everything else that comes from this executable is judged as the library's
	class c_host_scope {
	public:
		c_host_scope() noexcept;
		~c_host_scope();
		c_host_scope(const c_host_scope&) = delete;
		c_host_scope& operator=(const c_host_scope&) = delete;
	};

	// what the library is allowed to do to a list, and whether it may look at fences
	enum class phase : uint8_t {
		other, begin, uploads, end, native_end,
		load, // calls that have no reason to look at a fence, 5.2
		exit  // no call at all, not even a release
	};

	enum class made : uint8_t { texture, upload, buffer, descriptors, pipeline, root, heap, count };
	enum class target_draws : uint8_t { clear_only, paint_only, sample_only, paint_and_sample };

	/*
	* @brief Sees every method call on device, queue, allocator, list, fence and resource and every free function that waits, creates
	* or presents, if it comes from the library. Follows each object the library makes until it is gone and knows which frame
	* refers to it. A broken rule is noted and reported by check(). Needs the debug layer, which keeps the tables in place.
	*/
	class c_dx12_watch {
	public:
		static c_dx12_watch& get();

		void attach(IUnknown* object, native table);
		void set_phase(phase now) noexcept;
		target_handle create_target(c_renderer& renderer, const s_target_desc& desc);
		void expect_target(UINT frame, target_draws draws); // the one managed target, on this list only

		// frames are named by the test. an open one collects what the library's list calls refer to
		void open(UINT frame, ID3D12GraphicsCommandList* list, D3D12_CPU_DESCRIPTOR_HANDLE target);
		void seal(UINT frame);                 // its memory may not change from here on
		void executed(UINT frame);             // a report said so, its copies may be relied on
		void resolve(UINT frame, bool unsent = false); // whatever it used may go now
		void verify();                         // rereads the sealed memory

		UINT calls(native table, UINT slot) const; // of the library since the last reset_calls
		UINT list_calls(UINT slot) const { return calls(native::list, slot); }
		UINT all_calls(native table) const;
		UINT debug_lines() const;
		void reset_calls();
		UINT live(made kind) const;
		UINT live_total() const;
		UINT created() const { return m_created; }
		UINT64 live_bytes() const; // as docs/dx12_completion_design.md 3.1 counts them
		UINT live_staging() const; // upload buffers that were copied from
		UINT copies(UINT frame) const;
		bool recorded(UINT frame) const; // a list refers to something of it
		size_t violations() const { return m_violations.size(); }
		std::vector<std::string> take_violations();
		void violate(const std::string& text);
		void mute() { m_muted = true; } // the case has failed, its cleanup says nothing about the library
		void check(); // none so far

		// refuses library calls, or changes something just before one happens
		using hook = std::function<bool(void* const* arguments)>;
		UINT add_hook(native table, UINT slot, UINT64 result, hook action);
		void remove_hook(UINT id);

		static bool busy() noexcept; // on this thread, so that an allocation hook can tell the test's own allocations

	private:
		friend struct s_watch_access;
		struct s_object;
		struct s_frame;
		struct s_state;

		c_dx12_watch();
		s_state* m_state;
		std::vector<std::string> m_violations;
		UINT m_created = 0;
		bool m_muted = false;
	};

	// makes the nth library call of a method fail, or all from there on
	class c_dx12_fault {
	public:
		c_dx12_fault(native table, UINT slot, UINT nth, UINT64 result, bool all = false, std::function<bool(void* const*)> filter = {});
		~c_dx12_fault();
		c_dx12_fault(const c_dx12_fault&) = delete;
		c_dx12_fault& operator=(const c_dx12_fault&) = delete;
		UINT calls() const { return m_calls; }

	private:
		UINT m_calls = 0;
		UINT m_id;
	};

	struct s_dx12_target {
		ComPtr<ID3D12Resource> m_texture;
		D3D12_CPU_DESCRIPTOR_HANDLE m_view{};
		UINT m_width = 0;
		UINT m_height = 0;
		DXGI_FORMAT m_format = DXGI_FORMAT_R8G8B8A8_UNORM;
		UINT m_samples = 1;
	};

	struct s_recording {
		ComPtr<ID3D12CommandAllocator> m_allocator;
		ComPtr<ID3D12GraphicsCommandList> m_list;
		ComPtr<ID3D12Resource> m_readback;
		D3D12_PLACED_SUBRESOURCE_FOOTPRINT m_layout{};
		DXGI_FORMAT m_format{};

		ID3D12GraphicsCommandList* list() const { return m_list.Get(); }
	};

	/*
	* @brief An ordinary application with device, queue, fence and lists, on warp. Knows flashgui only through config() and frame().
	* Work can be held back on the queue, so the test decides when the gpu gets to it.
	*/
	class c_dx12_host {
	public:
		enum class kind { warp, independent, hardware }; // independent: another device on the same adapter
		explicit c_dx12_host(kind which = kind::warp);
		~c_dx12_host();
		c_dx12_host(const c_dx12_host&) = delete;
		c_dx12_host& operator=(const c_dx12_host&) = delete;

		ID3D12Device* device() const { return m_device.Get(); }
		ID3D12CommandQueue* queue() const { return m_queue.Get(); }
		ID3D12Fence* fence() const { return m_fence.Get(); }

		s_hosted_dx12_config config(UINT frames = 3, DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM, UINT samples = 1) const;
		static s_hosted_dx12_frame frame(const s_recording& recording, const s_dx12_target& target, hosted_pass pass = hosted_pass::none);

		s_dx12_target make_target(UINT width = 96, UINT height = 64, DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM, UINT samples = 1);
		s_dx12_target adopt(ID3D12Resource* texture); // a view of something else, a back buffer for example
		ComPtr<ID3D12Fence> make_fence(UINT64 value = 0);
		ComPtr<IDXGISwapChain3> make_swapchain(UINT width, UINT height); // on a hidden window, not kept
		s_recording record(D3D12_COMMAND_LIST_TYPE type = D3D12_COMMAND_LIST_TYPE_DIRECT);
		void clear(const s_recording& recording, const s_dx12_target& target, const rgba& color);
		void capture(s_recording& recording, const s_dx12_target& target); // the list copies what is in the target at this point
		void begin_pass(const s_recording& recording, const s_dx12_target& target);
		void end_pass(const s_recording& recording);
		static void barrier(const s_recording& recording, ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after);

		void close(const s_recording& recording);
		void execute(const std::vector<const s_recording*>& recordings, bool closed = false);
		UINT64 signal();
		UINT64 submit(const s_recording& recording); // close, execute, signal
		UINT64 hold();                // nothing executed from here on runs before open(value)
		void open(UINT64 value);
		void open();                  // everything
		void wait(UINT64 value);
		void finish_work();           // open and wait for all of it
		void settle_work();           // waits for what no gate holds back, so that two looks at the fence see the same

		std::vector<UINT> words(const s_recording& recording) const; // after it ran
		pixels read(const s_recording& recording) const;              // rgba8 and bgra8 only

		bool closed(const void* list) const { return !m_open_lists.count(list); } // or released
		void remove_device();
		void release_queue(); // after a removal, before the library lets go of what queued work uses
		bool lost() const;
		std::vector<ULONG> references() const;
		void allow_message(D3D12_MESSAGE_ID id);
		void check(); // debug layer and watch
		void drop_messages();

		bool renders(DXGI_FORMAT format, UINT samples) const; // 9: what the device has to answer for a pair

		// shuts down, checks everything that is left
		void finish();

	private:
		void check_messages();

		ComPtr<ID3D12Device> m_device;
		ComPtr<ID3D12CommandQueue> m_queue;
		ComPtr<ID3D12Fence> m_fence, m_gate;
		ComPtr<ID3D12DescriptorHeap> m_views;
		std::vector<ComPtr<IUnknown>> m_objects;
		std::vector<std::unique_ptr<HWND__, decltype(&DestroyWindow)>> m_windows;
		UINT m_used_views = 0;
		UINT64 m_value = 0, m_held = 0, m_opened = 0;
		std::set<const void*> m_open_lists;
		std::vector<UINT64> m_gates; // by value - 1, the gate that it is behind
	};

	bool dx12_layer(); // enables it once, before the first device

	// a result that c_dx12_ui has already compared, so a test may leave it
	struct s_answer : s_hosted_result {
		s_answer(const s_hosted_result& result) : s_hosted_result(result) {}
	};

	/*
	* @brief Drives one hosted context and keeps its own model of docs/hosted_rendering_design.md, 5.2 and 6.2. Every call is compared with
	* the model: status, tickets, copies, missing draws and counts. Frames and images are named by their index.
	*/
	class c_dx12_ui {
	public:
		struct s_expected { // overrides the model where a test breaks something on purpose
			hosted_status m_status = hosted_status::ok;
			uint32_t m_uploads = 0;
			uint32_t m_missing = 0;
		};

		explicit c_dx12_ui(c_dx12_host& host, UINT frames = 3, DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM, UINT samples = 1,
			const s_context_config& context = {});
		~c_dx12_ui();

		c_context& context() { return m_context; }
		c_renderer& renderer() const { return *m_context.get_renderer(); }
		void start();
		void forget() { m_frames.clear(); m_images.clear(); m_open = none; m_loose = false; } // the context was reused
		void loose() { m_loose = true; } // the test draws and loads by itself, so uploads are only counted

		UINT image(const rgba& color);
		UINT font(int size);
		void unload(UINT image);
		bool pending(UINT image) const;
		image_handle handle(UINT image) const { return m_images[image].m_image; }

		s_answer begin(const s_recording& recording, const s_dx12_target& target, hosted_pass pass = hosted_pass::none,
			std::optional<hosted_status> other = {});
		void draw(UINT image, int x, int y, int width, int height);
		void quad(const rgba& color, int x, int y, int width, int height);
		void text(UINT font, int x, int y);
		void expect_optional_refusal(UINT image);
		s_answer uploads(const s_recording& recording, std::optional<s_expected> other = {});
		void expect_target(target_draws draws, bool retiring = false);
		s_answer end(std::optional<s_expected> other = {});
		void ended(); // the test called end_frame_hosted itself
		void abandon();

		s_answer submitted(UINT frame, ID3D12Fence* fence, UINT64 value);
		s_answer submitted(UINT frame, UINT64 value) { return submitted(frame, m_host.fence(), value); }
		s_answer unknown(UINT frame) { return submitted(frame, nullptr, 0); }
		s_answer completed(UINT frame);
		s_answer discarded(UINT frame);
		s_answer idle();
		s_answer shutdown();
		std::vector<UINT> drop(bool collected = false); // context.shutdown(). collected: nothing may be kept. returns the watch's names of what is

		UINT frame() const { return UINT(m_frames.size()) - 1; } // the newest
		UINT watch_id(UINT frame) const { return m_frames[frame].m_id; }
		c_hosted_ticket ticket(UINT frame) const { return m_frames[frame].m_ticket; }
		void ignore_fence(const ID3D12Fence* fence) { m_unreadable = fence; } // it reads UINT64_MAX for the library
		UINT blocking() const;   // frames that hold up a shutdown
		pixels picture(UINT frame, const rgba& background) const; // 96x64

		enum class state { recording, recorded, submitted, unknown, resolved };
		state get_state(UINT frame) const { return m_frames[frame].m_state; }

	private:
		static constexpr UINT none = UINT_MAX;
		struct s_image {
			image_handle m_image;
			font_handle m_font;
			rgba m_color{};
			bool m_loaded = true;
			bool m_resident = false;
			bool m_deferred = false; // unloaded in the open frame, which still draws it
		};
		struct s_paint {
			UINT m_image = none;
			rgba m_color{};
			int m_x = 0, m_y = 0, m_width = 0, m_height = 0;
			bool m_missing = false;
		};
		struct s_frame {
			UINT m_id = 0; // for the watch, unique in the process
			c_hosted_ticket m_ticket;
			state m_state = state::recording;
			bool m_in_list = false;
			bool m_native = false;
			bool m_producer = false, m_retiring = false;
			ID3D12GraphicsCommandList* m_list = nullptr;
			std::set<const void*> m_lists; // the uploads can be in another one
			D3D12_CPU_DESCRIPTOR_HANDLE m_target{};
			ComPtr<ID3D12Fence> m_fence;
			UINT64 m_value = 0;
			UINT m_refused = none;
			std::set<UINT> m_copied, m_used;
			std::vector<s_paint> m_paints;
		};

		bool proven(const s_frame& frame) const;
		bool settle(); // true if a frame got free by its point
		bool prepare_load(); // true if the table is full, so that the library looks at the fences
		void finish_load();
		void count_calls();
		void check_calls(UINT copies, bool drawn, bool producer = false) const; // what the last call did to the list, by 6.3 and 7.5
		void resolve(s_frame& frame, bool unsent = false);
		void execute(s_frame& frame);
		void check_closed(const s_frame& frame) const; // the host's part before a report that lets memory go
		UINT copy_missing(s_frame& frame);
		void close_frame(s_frame& frame, bool recorded);
		hosted_status blocked() const;
		void compare_info();
		void after(const char* call, const s_hosted_result& result, hosted_status expected) const;
		bool unresolved(const s_frame& frame) const;

		c_dx12_host& m_host;
		s_hosted_dx12_config m_config;
		c_context m_context; // goes before the host
		std::vector<s_image> m_images;
		std::vector<s_frame> m_frames;
		UINT m_open = none;
		const ID3D12Fence* m_unreadable = nullptr;
		bool m_loose = false;
		std::array<UINT, 4> m_calls{}; // before the call that is judged
	};

	bool returns(const s_hosted_result& result, hosted_status status);

	// the library reports refused calls on stderr, which the isolated runner would take for an unexpected error
	class c_quiet {
	public:
		c_quiet();
		~c_quiet();

	private:
		std::stringbuf m_text;
		std::wstringbuf m_wide_text;
		std::streambuf* m_narrow;
		std::wstreambuf* m_wide;
	};
}
