#include "pch.h"
#include "dx12_custody.h"
#include "backend.h"
#include "dx12_hosted_inventory.h"
#include "include/flashgui.h"

using namespace fgui;

// constant initialized and trivially destroyed, no static destructor may release what the gpu still uses
static constinit s_custody_entry entries[custody_capacity];
static_assert(std::is_trivially_destructible_v<s_custody_entry>);

// phases and counters only. never held across a d3d, dxgi, window, module or logging call, those can run code that comes back
static SRWLOCK entries_lock = SRWLOCK_INIT;

struct s_entries_guard {
	s_entries_guard() { AcquireSRWLockExclusive(&entries_lock); }
	~s_entries_guard() { ReleaseSRWLockExclusive(&entries_lock); }
};

// of this linked copy, under the same lock
static UINT64 retained_limit = 1024ull * 1024 * 1024;
static UINT64 peak_retained_bytes = 0;
static UINT64 rejections = 0;
static capacity_limit last_rejection = capacity_limit::none;
static context_failure last_failure = context_failure::none;

static bool is_retained(const s_custody_entry& entry) noexcept {
	return entry.m_phase == custody_phase::detached || entry.m_phase == custody_phase::retained || entry.m_phase == custody_phase::disposing;
}

// the caller holds the lock, as for the next two. summed up whenever it is needed, so no counter can run away
static UINT64 retained_bytes() noexcept {
	UINT64 bytes = 0;
	for (const s_custody_entry& entry : entries) {
		if (is_retained(entry))
			bytes = entry.m_bytes > UINT64_MAX - bytes ? UINT64_MAX : bytes + entry.m_bytes;
	}
	return bytes;
}

static bool retained_full() noexcept {
	return retained_bytes() >= retained_limit;
}

static void count_rejection(capacity_limit limit) noexcept {
	++rejections;
	last_rejection = limit;
}

bool s_byte_account::admit(UINT64 bytes) noexcept {
	if (!m_limit)
		return true;

	auto limit = capacity_limit::none;
	{
		s_entries_guard guard;
		if (retained_full())
			limit = capacity_limit::retained_bytes;
		else if (m_bytes > m_limit || bytes > m_limit - m_bytes)
			limit = capacity_limit::context_bytes;
		if (limit == capacity_limit::none)
			return true;
		count_rejection(limit);
	}

	++m_rejections;
	m_last_rejection = limit;
	if (!std::exchange(m_refusal_logged, true)) {
		char message[240];
		sprintf_s(message, "[flashgui] DX12: refused %llu bytes of new memory, %s. The context holds %llu of %llu bytes (logged once)\n", bytes,
			limit == capacity_limit::retained_bytes ? "earlier contexts retain too much" : "over m_memory_limit", m_bytes, m_limit);
		OutputDebugStringA(message);
	}
	return false;
}

UINT64 s_byte_account::room() const noexcept {
	s_entries_guard guard;
	return retained_full() || m_bytes > m_limit ? 0 : m_limit - m_bytes;
}

void s_byte_account::await_room(UINT64 bytes) noexcept {
	// never the room at this moment, another thread can have raised the limit since the refusal
	bytes = (std::max)(bytes, UINT64(1));
	m_awaited = m_awaited ? (std::min)(m_awaited, bytes) : bytes;
}

uint32_t s_byte_account::retries() const noexcept {
	if (m_awaited && room() >= m_awaited) {
		m_awaited = 0;
		++m_retries;
	}
	return m_retries;
}

// windows reuses thread ids, this value is unique until it restarts
static thread_local uint64_t thread_identity = 0;

static bool acquire_thread_identity() noexcept {
	if (thread_identity)
		return true;

	LUID id{};
	if (!AllocateLocallyUniqueId(&id))
		return false;

	thread_identity = (static_cast<uint64_t>(static_cast<uint32_t>(id.HighPart)) << 32) | id.LowPart;
	return thread_identity != 0;
}

bool fgui::fence_proven(ID3D12Device* device, ID3D12Fence* fence, UINT64 value, UINT64* observed) noexcept {
	// a removed device reports UINT64_MAX
	const UINT64 completed = fence->GetCompletedValue();
	if (observed)
		*observed = completed;
	return value && value <= completed && completed != UINT64_MAX && device->GetDeviceRemovedReason() == S_OK;
}

bool fgui::removal_documented(int32_t reason) noexcept {
	switch (reason) {
	case DXGI_ERROR_DEVICE_HUNG:
	case DXGI_ERROR_DEVICE_REMOVED:
	case DXGI_ERROR_DEVICE_RESET:
	case DXGI_ERROR_DRIVER_INTERNAL_ERROR:
	case DXGI_ERROR_INVALID_CALL:
		return true;
	default:
		return false;
	}
}

bool fgui::loss_confirmed(ID3D12Device* device) noexcept {
	return removal_documented(device->GetDeviceRemovedReason());
}

void s_fence_event::registered(HRESULT hr) noexcept {
	if (m_delivery != delivery::unknown)
		m_delivery = hr == S_OK ? delivery::registered : hr == E_OUTOFMEMORY ? delivery::idle : delivery::unknown;
}

void s_fence_event::woken(bool delivered) noexcept {
	if (m_delivery == delivery::registered)
		m_delivery = delivered ? delivery::idle : delivery::unknown;
}

bool s_fence_event::settle(HRESULT* error) noexcept {
	if (m_delivery == delivery::registered) {
		const DWORD result = WaitForSingleObject(m_handle, 0);
		if (result == WAIT_FAILED && error)
			*error = HRESULT(GetLastError());
		if (result != WAIT_TIMEOUT)
			m_delivery = result == WAIT_OBJECT_0 ? delivery::idle : delivery::unknown;
	}
	return m_delivery == delivery::idle;
}

void s_fence_event::close() noexcept {
	if (m_handle)
		CloseHandle(m_handle);
	m_handle = nullptr;
	m_delivery = delivery::idle;
}

bool s_dx12_inventory::settle_events(HRESULT* error) noexcept {
	bool settled = true;
	each_event([&](s_fence_event& event) { settled = event.settle(error) && settled; });
	return settled;
}

uint32_t s_dx12_inventory::event_count() const noexcept {
	uint32_t count = upload_event.m_handle != nullptr;
	for (const s_frame_resource& fr : frame_resources)
		count += fr.fence_event.m_handle != nullptr;
	return count;
}

uint32_t s_dx12_inventory::resource_count() const noexcept {
	uint32_t count = 0;
	const auto add = [&count](const ComPtr<ID3D12Resource>& resource) { count += resource != nullptr; };
	add(quad_vb);
	add(quad_ib);
	add(m_copy.m_staging);
	if (m_copy.m_destination != quad_vb && m_copy.m_destination != quad_ib)
		add(m_copy.m_destination);
	for (const auto& buffer : back_buffers)
		add(buffer);
	for (const auto& texture : textures)
		add(texture);
	for (const s_gpu_sample& sample : m_gpu_samples)
		add(sample.m_readback);
	for (const s_frame_resource& fr : frame_resources) {
		add(fr.upload_heap);
		count += static_cast<uint32_t>(fr.retired_heaps.size());
	}
	return count;
}

void s_dx12_inventory::release_all() noexcept {
	m_gpu_samples = {};
	textures.clear();
	m_pending_destroy.reset();
	m_copy = {};
	frame_target.Reset();
	back_buffers.clear();

	for (s_frame_resource& fr : frame_resources)
		fr.release();
	upload_event.close();

	quad_ib.Reset();
	quad_vb.Reset();
	upload_fence.Reset();
	upload_list.Reset();
	upload_allocator.Reset();
	srv_heap.Reset();
	rtv_heap.Reset();
	pso_triangle.Reset();
	root_sig.Reset();
	own_swapchain.Reset();
	cmd_queue.Reset();
	device.Reset();

	m_bytes = 0;
	m_descriptor_bytes = 0;
	m_target_bytes = 0;
}

bool s_hosted_inventory::settle() noexcept {
	for (uint32_t i = 0; i < m_slots.size(); ++i) {
		auto& slot = m_slots[i];
		if ((m_listed & (1u << i)) && slot.m_fence && fence_proven(m_device.Get(), slot.m_fence.Get(), slot.m_value)) {
			slot.m_fence.Reset();
			m_listed &= ~(1u << i);
		}
	}
	return !m_listed;
}

uint32_t s_hosted_inventory::resource_count() const noexcept {
	uint32_t count = m_quad != nullptr;
	for (const s_texture& texture : m_textures)
		count += (texture.m_resource != nullptr) + (texture.m_staging != nullptr);
	for (const s_slot& slot : m_slots) {
		count += slot.m_instances.upload_heap != nullptr;
		for (const auto& copy : slot.m_copies)
			count += copy != nullptr;
	}
	return count;
}

void s_hosted_inventory::release_all() noexcept {
	m_slots.clear();
	m_textures.clear();
	m_quad.Reset();
	m_descriptors.Reset();
	m_pipelines = {};
	m_root_signature.Reset();
	m_device.Reset();
	m_listed = 0;
	m_bytes = 0;
}

// once nothing can still use the objects. a handle that may yet be signalled moves to the entry instead
static void release_objects(s_custody_entry& entry, s_dx12_inventory& inventory) noexcept {
	inventory.settle_events();
	auto next = std::begin(entry.m_events);
	inventory.each_event([&](s_fence_event& event) {
		if (!event.m_handle || event.m_delivery == s_fence_event::delivery::idle)
			return;
		while (next != std::end(entry.m_events) && next->m_handle)
			++next;
		// one inventory has at most 17 handles and an entry takes them once
		if (next != std::end(entry.m_events))
			*next = std::move(event);
	});
	inventory.release_all();
}

static void close_settled_events(s_custody_entry& entry) noexcept {
	for (s_fence_event& event : entry.m_events)
		if (event.m_handle && event.settle())
			event.close();
}

static uint32_t count_events(const s_custody_entry& entry) noexcept {
	return static_cast<uint32_t>(std::count_if(std::begin(entry.m_events), std::end(entry.m_events), [](const s_fence_event& event) { return event.m_handle; }));
}

// changes the phase and what the statistics know about the entry in one step. from then on another thread can finish the entry.
// returns whether its window went first
static bool enter_phase(s_custody_entry& entry, custody_phase phase) noexcept {
	const UINT64 bytes = entry.m_inventory ? entry.m_inventory->m_bytes : entry.m_hosted ? entry.m_hosted->m_bytes : 0;
	const uint32_t events = count_events(entry) + (entry.m_inventory ? entry.m_inventory->event_count() : 0);
	const uint32_t resources = entry.m_inventory ? entry.m_inventory->resource_count() : entry.m_hosted ? entry.m_hosted->resource_count() : 0;

	s_entries_guard guard;
	entry.m_bytes = bytes;
	entry.m_event_count = events;
	entry.m_resource_count = resources;
	entry.m_phase = phase;
	peak_retained_bytes = (std::max)(peak_retained_bytes, retained_bytes());
	return entry.m_window_left;
}

static void remember_failure(context_failure failure) noexcept {
	s_entries_guard guard;
	last_failure = failure;
}

static bool holds_objects(const s_custody_entry& entry) noexcept {
	return (entry.m_inventory && entry.m_inventory->device) || (entry.m_hosted && entry.m_hosted->m_device);
}

// whether nothing can still use the objects. never blocks and never signals
static bool disposable(s_dx12_inventory& inventory) noexcept {
	if (loss_confirmed(inventory.device.Get()))
		return true;

	if (inventory.m_last_issue && (inventory.m_committed_issue < inventory.m_last_issue ||
		!fence_proven(inventory.device.Get(), inventory.upload_fence.Get(), inventory.m_committed_value)))
		return false;

	return inventory.settle_events();
}

static bool disposable(s_hosted_inventory& inventory) noexcept {
	return loss_confirmed(inventory.m_device.Get()) || inventory.settle();
}

// owner thread only. foreign code can replace the user data, then nothing proves that the handle is still our window
static bool window_reachable(const s_custody_entry& entry) noexcept {
	const HWND hwnd = entry.m_record.m_hwnd;
	return hwnd && GetWindowLongPtrW(hwnd, GWLP_USERDATA) == reinterpret_cast<LONG_PTR>(&entry.m_record);
}

// a destroyed window would take its owned ones along
static void hide_window(HWND hwnd) noexcept {
	ShowWindow(hwnd, SW_HIDE);
	ShowOwnedPopups(hwnd, FALSE);
}

static void release_window(s_custody_entry& entry) noexcept {
	const HWND hwnd = entry.m_record.m_hwnd;
	if (!holds_objects(entry) && window_reachable(entry))
		DestroyWindow(hwnd);

	// only WM_NCDESTROY clears the record, a hook can veto the destruction
	if (window_reachable(entry))
		hide_window(hwnd);
}

// ends a handover or a collection pass
static void publish(s_custody_entry& entry) noexcept {
	const bool empty = entry.owned_here() && !holds_objects(entry) && !entry.m_record.m_hwnd && !count_events(entry);

	HMODULE module = nullptr;
	if (empty) {
		// a setup that failed still has its scope open, and another thread can take the entry before it ends
		if (entry.m_budget)
			entry.m_budget->close();

		delete std::exchange(entry.m_inventory, nullptr);
		delete std::exchange(entry.m_hosted, nullptr);
		module = std::exchange(entry.m_module, nullptr);
		if (std::exchange(entry.m_module_kept, false))
			module = nullptr;

		// windows keeps a class past its dll, so a class that stays registered keeps the module too
		if (std::exchange(entry.m_record.m_class_owned, false) &&
			!UnregisterClassW(entry.m_record.m_class, GetModuleHandleW(nullptr)) && GetLastError() != ERROR_CLASS_DOES_NOT_EXIST)
			module = nullptr;
	}

	enter_phase(entry, empty ? custody_phase::free : custody_phase::retained);

	// last, the host has to hold its own reference until the flashgui call returned
	if (module)
		FreeLibrary(module);
}

static void finish_handover(s_custody_entry& entry) noexcept {
	if (entry.owned_here())
		release_window(entry);
	publish(entry);
}

void fgui::collect_retained(custody_kind collector) noexcept {
	for (s_custody_entry& entry : entries) {
		{
			// claimed before the first native call, that one can run a hook which initializes another context
			s_entries_guard guard;
			if (entry.m_phase != custody_phase::retained || !entry.owned_here())
				continue;
			if (collector == custody_kind::hosted && entry.m_kind == custody_kind::window)
				continue;
			entry.m_phase = custody_phase::disposing;
		}

		close_settled_events(entry);
		if (entry.m_hosted) {
			if (holds_objects(entry) && disposable(*entry.m_hosted))
				entry.m_hosted->release_all();
		}
		else if (holds_objects(entry) && disposable(*entry.m_inventory))
			release_objects(entry, *entry.m_inventory);

		release_window(entry);
		publish(entry);
	}
}

bool s_custody_entry::owned_here() const noexcept {
	return m_kind == custody_kind::hosted || (thread_identity && m_owner == thread_identity);
}

uint8_t s_custody_entry::slot() const noexcept {
	return static_cast<uint8_t>(this - entries + 1);
}

void s_custody_entry::pin_module() noexcept {
	HMODULE pinned = nullptr;
	if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<LPCWSTR>(entries), &pinned))
		m_module_kept = true;
}

void s_custody_entry::activate() noexcept {
	s_entries_guard guard;
	m_phase = custody_phase::active;
}

void s_custody_entry::detach_backend(s_dx12_inventory& inventory, bool transfer, context_failure failure) noexcept {
	if (transfer) {
		*m_inventory = std::move(inventory);
	}
	else {
		release_objects(*this, inventory);
	}

	if (transfer || count_events(*this))
		remember_failure(failure);

	// once detached, the window's half can finish the entry on its own thread
	const UINT64 bytes = m_inventory->m_bytes;
	const bool window_left = enter_phase(*this, custody_phase::detached);

	if (transfer) {
		char message[160];
		sprintf_s(message, "[flashgui] DX12: gpu work or a fence event is unproven at shutdown, retaining %llu bytes\n", bytes);
		OutputDebugStringA(message);
	}

	if (window_left)
		finish_handover(*this);
}

void s_custody_entry::detach_hosted(s_hosted_inventory& inventory, bool transfer) noexcept {
	if (transfer) {
		*m_hosted = std::move(inventory);
		remember_failure(context_failure::none);
	}
	else {
		inventory.release_all();
	}

	// once retained, a setup on another thread can collect it
	const UINT64 bytes = m_hosted->m_bytes;
	publish(*this);

	if (transfer) {
		char message[160];
		sprintf_s(message, "[flashgui] DX12 hosted: frames are unresolved at shutdown, retaining %llu bytes\n", bytes);
		OutputDebugStringA(message);
	}
}

void s_custody_entry::detach_window() noexcept {
	m_record.m_window = nullptr;

	bool active = false;
	{
		s_entries_guard guard;
		active = m_phase == custody_phase::active;
		m_window_left = active;
		if (!active)
			m_phase = custody_phase::detached;
	}

	if (!active)
		finish_handover(*this);
	else if (owned_here() && window_reachable(*this))
		hide_window(m_record.m_hwnd); // the backend still presents into it and finishes the entry
}

c_custody_guard::~c_custody_guard() {
	if (m_entry)
		m_entry->detach_window();
}

bool c_custody_guard::reserve(custody_kind kind) {
	m_limited = false;
	if (!acquire_thread_identity()) {
		std::cerr << "[flashgui] Could not identify the owner thread" << std::endl;
		return false;
	}

	collect_retained(kind);

	auto limit = capacity_limit::none;
	UINT64 bytes = 0;
	{
		s_entries_guard guard;
		const auto entry = std::find_if(std::begin(entries), std::end(entries), [](const s_custody_entry& e) { return e.m_phase == custody_phase::free; });
		if (retained_full()) {
			limit = capacity_limit::retained_bytes;
			bytes = retained_bytes();
		}
		else if (entry == std::end(entries))
			limit = capacity_limit::contexts;

		if (limit != capacity_limit::none) {
			count_rejection(limit);
		}
		else {
			m_entry = entry;
			m_entry->m_phase = custody_phase::reserved;
			m_entry->m_kind = kind;
			m_entry->m_owner = thread_identity;
			m_entry->m_window_left = false;
		}
	}
	if (!m_entry) {
		m_limited = true;
		if (limit == capacity_limit::contexts)
			std::cerr << "[flashgui] All " << custody_capacity << " D3D12 contexts of this library copy are in use or retained" << std::endl;
		else
			std::cerr << "[flashgui] Earlier D3D12 contexts of this library copy still retain " << bytes << " bytes, see set_retention_limit" << std::endl;
		return false;
	}

	s_window_record& record = m_entry->m_record;
	record.m_window = nullptr;
	record.m_issued = false;
	record.m_closed = false;
	record.m_destroyed = false;
	if (kind == custody_kind::window)
		swprintf_s(record.m_class, L"FlashGUIWindowClass.%p", static_cast<const void*>(&record));

	// the window class outlives a dll that unloads, so its procedure has to stay mapped. what a hosted context leaves is
	// collected by this copy only
	m_entry->m_exiting = nullptr;
	if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(entries), &m_entry->m_module)) {
		m_entry->m_module = nullptr;
		std::cerr << "[flashgui] Could not reference the module that owns the window procedure" << std::endl;
		return false;
	}

	if (m_entry->m_module != GetModuleHandleW(nullptr)) {
		m_entry->m_exiting = reinterpret_cast<decltype(m_entry->m_exiting)>(
			GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlDllShutdownInProgress"));
		if (!m_entry->m_exiting) {
			std::cerr << "[flashgui] Could not resolve RtlDllShutdownInProgress" << std::endl;
			return false;
		}
	}

	if (kind == custody_kind::hosted)
		m_entry->m_hosted = std::make_unique<s_hosted_inventory>().release();
	else
		m_entry->m_inventory = std::make_unique<s_dx12_inventory>().release();
	return true;
}

s_custody_entry* fgui::custody_entry(size_t slot) noexcept {
	return slot ? &entries[slot - 1] : nullptr;
}

s_retention_stats fgui::get_retention_stats() noexcept {
	s_retention_stats stats;
	stats.m_entry_limit = custody_capacity;

	// only what the entries themselves hold, see s_custody_entry
	s_entries_guard guard;
	for (const s_custody_entry& entry : entries) {
		stats.m_entries += entry.m_phase != custody_phase::free;
		if (is_retained(entry)) {
			++stats.m_retained_entries;
			stats.m_retained_events += entry.m_event_count;
			stats.m_retained_resources += entry.m_resource_count;
		}
	}
	stats.m_retained_bytes = retained_bytes();
	stats.m_peak_retained_bytes = peak_retained_bytes;
	stats.m_retained_limit = retained_limit;
	stats.m_rejections = rejections;
	stats.m_last_rejection = last_rejection;
	stats.m_last_failure = last_failure;
	return stats;
}

bool fgui::set_retention_limit(uint64_t bytes) noexcept {
	if (!bytes)
		return false;

	s_entries_guard guard;
	retained_limit = bytes;
	return true;
}
