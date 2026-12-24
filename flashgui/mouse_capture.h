#pragma once
#include <Windows.h>

// when a window keeps the mouse, so that a drag goes on outside of it. only decides: SetCapture and ReleaseCapture send WM_CAPTURECHANGED to
// the window before they return, so whoever holds a lock lets go of it first
namespace fgui::detail {
	enum class capture_change { none, take, release };

	inline bool any_button(WPARAM wparam) noexcept {
		return (GET_KEYSTATE_WPARAM(wparam) & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON | MK_XBUTTON1 | MK_XBUTTON2)) != 0;
	}

	// for a window of our own. released only if it has the mouse
	inline capture_change capture_for(UINT msg, WPARAM wparam) noexcept {
		switch (msg) {
		case WM_LBUTTONDOWN:
		case WM_LBUTTONDBLCLK: // replaces the second down on CS_DBLCLKS classes
		case WM_RBUTTONDOWN:
		case WM_RBUTTONDBLCLK:
		case WM_MBUTTONDOWN:
		case WM_MBUTTONDBLCLK:
		case WM_XBUTTONDOWN:
		case WM_XBUTTONDBLCLK:
			return capture_change::take;
		case WM_LBUTTONUP:
		case WM_RBUTTONUP:
		case WM_MBUTTONUP:
		case WM_XBUTTONUP: // its wparam has the buttons still held
			return any_button(wparam) ? capture_change::none : capture_change::release;
		case WM_KILLFOCUS:
			return capture_change::release;
		default:
			return capture_change::none;
		}
	}

	/*
	* @param ours - the mouse was taken by this rule. Kept from message to message.
	* @param holder - GetCapture().
	* @brief For a window of somebody else, who can take the mouse as well: that is neither disturbed nor released.
	*/
	inline capture_change capture_for_host(bool& ours, bool enabled, HWND hwnd, HWND holder, UINT msg, WPARAM wparam) noexcept {
		auto change = capture_for(msg, wparam);
		if (msg == WM_CAPTURECHANGED || msg == WM_DESTROY) {
			ours = false; // also when the host takes it for itself from here on
			return capture_change::none;
		}
		if ((msg == WM_ACTIVATE && LOWORD(wparam) == WA_INACTIVE) || (msg == WM_MOUSEMOVE && !any_button(wparam)))
			change = capture_change::release; // the focus can be in a child, and an up can get lost

		if (change == capture_change::take) {
			if (!enabled || holder)
				return capture_change::none;
			ours = true;
		} else if (change == capture_change::release) {
			if (!ours)
				return capture_change::none;
			ours = false;
			if (holder != hwnd)
				return capture_change::none;
		}
		return change;
	}
}
