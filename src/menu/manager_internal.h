#ifndef _INCLUDE_MENU_MANAGER_INTERNAL_H_
#define _INCLUDE_MENU_MANAGER_INTERNAL_H_

// What manager.cpp, view.cpp and input.cpp share.

#include "manager.h"
#include "utils/log.h"

#include <initializer_list>
#include <mutex>
#include <string>
#include <utility>

namespace menu_internal
{
	// Recursive so a callback can re-enter the API on the same thread.
	using ScopedLock = std::lock_guard<std::recursive_mutex>;

	// Substitute "{name}" placeholders in a template string. Unknown tokens are left untouched,
	// and a value is never re-scanned, so a value containing "{...}" can't trigger further replacement.
	inline std::string FillTemplate(const std::string &tmpl, std::initializer_list<std::pair<const char *, std::string>> vars)
	{
		std::string out = tmpl;
		for (const auto &kv : vars)
		{
			const std::string token = std::string("{") + kv.first + "}";
			size_t pos = out.find(token);
			while (pos != std::string::npos)
			{
				out.replace(pos, token.size(), kv.second);
				pos = out.find(token, pos + kv.second.size());
			}
		}
		return out;
	}

	// Cap on nested menu callbacks,
	// so a consumer that re-displays a menu inside its own onSelect/onEnd can't recurse the server into a stack overflow.
	constexpr int kMaxCallbackDepth = 16;

	// The "+N" tab among PlayerMenu::panoramaNav.
	constexpr int kNavMore = -2;

	// Without chat color codes and the other control characters up to 0x10. A line break is a space unless `lines`.
	inline std::string StripCodes(const std::string &text, bool lines = false)
	{
		std::string out;
		out.reserve(text.size());
		for (char c : text)
		{
			if (static_cast<unsigned char>(c) > 0x10 || c == '\n')
			{
				out += c == '\n' && !lines ? ' ' : c;
			}
		}
		return out;
	}

	inline bool IsValue(MenuItemKind kind)
	{
		return kind == MenuItemKind::Toggle || kind == MenuItemKind::Stepper || kind == MenuItemKind::Choice;
	}
} // namespace menu_internal

template<typename... P, typename... A>
bool MenuManager::Call(std::function<void(P...)> callback, A... args)
{
	if (!callback)
	{
		return false;
	}
	if (m_callbackDepth >= menu_internal::kMaxCallbackDepth)
	{
		MMU_LOG_WARN("A menu callback was skipped: callbacks nested more than %d deep.\n", menu_internal::kMaxCallbackDepth);
		return false;
	}
	m_callbackDepth++;
	callback(args...);
	m_callbackDepth--;
	return true;
}

template<typename... P, typename... A>
void MenuManager::CallFromWindow(int slot, const std::function<void(P...)> &callback, A... args)
{
	PlayerMenu &pm = m_players[slot];
	if (!callback)
	{
		return;
	}
	const MenuHandle handle = pm.handle;
	const bool hadPopup = pm.popup.kind != Popup::Kind::None;
	pm.popup = {};
	Call(callback, handle, slot, args...);
	if (hadPopup)
	{
		RenderIfShown(slot, handle);
	}
}

#endif // _INCLUDE_MENU_MANAGER_INTERNAL_H_
