#pragma once
#include <Windows.h>
#include <d3d11_1.h>
#include <cstdint>

namespace fgui::tests::hosted {
	// hosted ends the case before the first call that a hosted context may not make
	enum class rules { native, hosted };

	// a public library call. native calls are observed only inside of one, and only if they return into this executable
	class c_scope {
	public:
		explicit c_scope(const char* name, rules rule = rules::native) noexcept;
		~c_scope();
		c_scope(const c_scope&) = delete;
		c_scope& operator=(const c_scope&) = delete;
	private:
		const char* m_name;
		rules m_rule;
	};

	void start(const char* name);
	void finish() noexcept;
	[[noreturn]] void stop(const char* site) noexcept;
	void require(bool ok, const char* site) noexcept;
	void checked(HRESULT hr, const char* site) noexcept;
	void note(const char* format, ...) noexcept; // one line of the trace

	// names what the test owns. the library's own references to it are counted like all others
	void name_host(const char* name, IUnknown* object, const IID& iid) noexcept;
	template <typename t>
	void name_host(const char* name, t* object) noexcept {
		name_host(name, object, __uuidof(t));
	}
	void name_host(const char* name, HWND hwnd) noexcept;
	void forget_host(IUnknown* object) noexcept; // before its release, the address can come back as something else

	// the nth library call of that method from now returns hr without reaching the runtime. nullptr counts every call
	void arm(const char* method, UINT nth, HRESULT hr) noexcept;
	bool fired() noexcept; // and disarms

	void hold_queries(UINT polls) noexcept; // so many GetData calls see S_FALSE, after that each one sees a finished query
	void advance_clock(ULONGLONG ms) noexcept;
	int held() noexcept; // references the library has not released

	size_t pixels(ID3D11Texture2D* target) noexcept; // logs a digest, returns the number of different colors
	size_t last_colors() noexcept; // of the last owned Present
	void state(ID3D11DeviceContext* context) noexcept;
	void messages(IUnknown* device) noexcept; // ends the case if the debug layer complained
}
