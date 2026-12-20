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

	struct DepthGuard
	{
		int &depth;
		bool entered = false;

		explicit DepthGuard(int &d) : depth(d) {}

		bool enter()
		{
			if (depth >= kMaxCallbackDepth)
			{
				MMU_LOG_WARN("A menu callback was skipped: callbacks nested more than %d deep.\n", kMaxCallbackDepth);
				return false;
			}
			depth++;
			entered = true;
			return true;
		}

		~DepthGuard()
		{
			if (entered)
			{
				depth--;
			}
		}
	};

	// The "+N" tab among PlayerMenu::panoramaNav.
	constexpr int kNavMore = -2;

	// Without chat color codes and the other control characters up to 0x10, line breaks too unless `lines`.
	inline std::string StripCodes(const std::string &text, bool lines = false)
	{
		std::string out;
		out.reserve(text.size());
		for (char c : text)
		{
			if (static_cast<unsigned char>(c) > 0x10 || (lines && c == '\n'))
			{
				out += c;
			}
		}
		return out;
	}

	inline bool IsValue(MenuItemKind kind)
	{
		return kind == MenuItemKind::Toggle || kind == MenuItemKind::Stepper || kind == MenuItemKind::Choice;
	}
} // namespace menu_internal

#endif // _INCLUDE_MENU_MANAGER_INTERNAL_H_
