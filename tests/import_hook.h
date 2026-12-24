#pragma once
#include <Windows.h>

namespace fgui::tests {
	// while it lives, calls through this entry of the import table go to the replacement. the statically linked library shares the table.
	// declare the entry as extern "C" void* __imp_ and the name of the function
	class c_import_hook {
	public:
		c_import_hook(void*& entry, void* replacement) : m_entry(entry), m_original(entry) { write(replacement); }
		~c_import_hook() { write(m_original); }
		c_import_hook(const c_import_hook&) = delete;
		c_import_hook& operator=(const c_import_hook&) = delete;

		void* original() const { return m_original; }

	private:
		void write(void* value) const {
			DWORD access = 0;
			if (VirtualProtect(&m_entry, sizeof(void*), PAGE_READWRITE, &access)) {
				m_entry = value;
				VirtualProtect(&m_entry, sizeof(void*), access, &access);
			}
		}

		void*& m_entry;
		void* m_original;
	};
}
