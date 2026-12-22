#include "manager_internal.h"
#include "config/config.h"
#include "lang/translations.h"
#include "utils/print.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <new>

using namespace menu_internal;

MenuManager g_MenuManager;

namespace
{
	// Lowercase letters, digits and dashes, so a rarity or tag can go into a class name.
	std::string ClassToken(const char *text)
	{
		std::string token;
		for (const char *c = text ? text : ""; *c; c++)
		{
			if (std::isalnum(static_cast<unsigned char>(*c)) || *c == '-')
			{
				token += static_cast<char>(std::tolower(static_cast<unsigned char>(*c)));
			}
		}
		return token;
	}

	// The characters of the addon's image classes.
	std::string ImageToken(const std::string &text)
	{
		std::string token;
		for (char c : text)
		{
			if (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_')
			{
				token += c;
			}
		}
		return token;
	}

	// Starts `object` over without destroying what it held, which leaks.
	// Destroying or moving a std::function runs code of the plugin that made it, and that plugin is already unmapped.
	template<typename T>
	void Abandon(T &object)
	{
		new (&object) T();
	}
} // namespace

void MenuManager::SetMainThread()
{
	ScopedLock lock(m_mutex);
	m_mainThread = std::this_thread::get_id();
}

bool MenuManager::OnMainThread() const
{
	// Until SetMainThread runs (Load), the default id counts as main: early calls run inline.
	return m_mainThread == std::thread::id {} || std::this_thread::get_id() == m_mainThread;
}

MenuManager::MenuDef *MenuManager::Find(MenuHandle menu)
{
	auto it = m_menus.find(menu);
	return it == m_menus.end() ? nullptr : &it->second;
}

const MenuManager::MenuDef *MenuManager::Find(MenuHandle menu) const
{
	auto it = m_menus.find(menu);
	return it == m_menus.end() ? nullptr : &it->second;
}

MenuItem *MenuManager::FindItem(MenuHandle menu, int item)
{
	MenuDef *def = Find(menu);
	if (!def || item < 0 || item >= static_cast<int>(def->items.size()))
	{
		return nullptr;
	}
	return &def->items[item];
}

const MenuItem *MenuManager::FindItem(MenuHandle menu, int item) const
{
	const MenuDef *def = Find(menu);
	if (!def || item < 0 || item >= static_cast<int>(def->items.size()))
	{
		return nullptr;
	}
	return &def->items[item];
}

void MenuManager::Repage(MenuHandle menu, MenuDef &def, const std::function<void()> &change)
{
	// By id where the items have one, else by index.
	auto idOf = [&def](int item) { return item >= 0 && item < static_cast<int>(def.items.size()) ? def.items[item].id : std::string(); };
	PlayerMenu &pm = m_players[def.slot];
	const bool viewing = pm.active && pm.handle == menu;
	int first = 0; // the page's first item
	std::string firstId;
	std::string editedId; // the popup's item
	std::string chip;     // the popup's chip, by label
	const bool ofChip = viewing && pm.popup.kind == Popup::Kind::Chip && pm.popup.index < static_cast<int>(def.chips.size());
	if (viewing)
	{
		const std::vector<Page> pages = Pages(def);
		first = pages[std::clamp(pm.page, 0, static_cast<int>(pages.size()) - 1)].first;
		const bool item = pm.popup.kind == Popup::Kind::Value || pm.popup.kind == Popup::Kind::Details;
		firstId = idOf(first);
		editedId = idOf(item ? pm.popup.index : -1);
		chip = ofChip ? def.chips[pm.popup.index].label : std::string();
	}
	change();
	if (viewing)
	{
		const int found = firstId.empty() ? -1 : IndexOf(def, firstId);
		pm.page = PageOf(def, found >= 0 ? found : first);
		if (!editedId.empty())
		{
			const int edited = IndexOf(def, editedId);
			pm.popup.index = edited;
			if (edited < 0)
			{
				pm.popup = {};
				pm.editPage = 0;
			}
		}
		if (ofChip && (pm.popup.index >= static_cast<int>(def.chips.size()) || def.chips[pm.popup.index].label != chip))
		{
			const auto at = std::find_if(def.chips.begin(), def.chips.end(), [&chip](const MenuChip &c) { return c.label == chip; });
			pm.popup = at == def.chips.end() ? Popup {} : Popup {Popup::Kind::Chip, static_cast<int>(at - def.chips.begin())};
		}
		Render(def.slot);
	}
}

int MenuManager::IndexOf(const MenuDef &def, const std::string &id)
{
	for (size_t i = 0; !id.empty() && i < def.items.size(); i++)
	{
		if (def.items[i].id == id)
		{
			return static_cast<int>(i);
		}
	}
	return -1;
}

bool MenuManager::Inert(const MenuItem &item)
{
	return item.disabled || item.kind == MenuItemKind::Readout || item.kind == MenuItemKind::Heading;
}

int MenuManager::ClampValue(const MenuItem &item, int value)
{
	switch (item.kind)
	{
		case MenuItemKind::Toggle:
			return value != 0 ? 1 : 0;
		case MenuItemKind::Stepper:
			return std::max(item.min, std::min(value, item.max));
		case MenuItemKind::Choice:
			return item.options.empty() ? 0 : std::max(0, std::min(value, static_cast<int>(item.options.size()) - 1));
		default:
			return value;
	}
}

void MenuManager::ChangeValue(int slot, int itemIndex, int value)
{
	const MenuHandle handle = m_players[slot].handle;
	MenuItem *item = FindItem(handle, itemIndex);
	if (!item)
	{
		return;
	}
	value = ClampValue(*item, value);
	if (value == item->value)
	{
		Render(slot);
		return;
	}
	item->value = value;
	Call(Find(handle)->onChange, handle, slot, itemIndex, item->id, value);
	RenderIfShown(slot, handle);
}

void MenuManager::StepValue(int slot, int itemIndex, int steps)
{
	const MenuItem *item = FindItem(m_players[slot].handle, itemIndex);
	if (!item || Inert(*item))
	{
		return;
	}
	int value = item->value;
	switch (item->kind)
	{
		case MenuItemKind::Toggle:
			value = value ? 0 : 1;
			break;
		case MenuItemKind::Stepper:
		{
			// Widened so a big step near INT_MAX clamps instead of wrapping.
			const long long moved = static_cast<long long>(value) + static_cast<long long>(steps) * item->step;
			value = static_cast<int>(std::max(static_cast<long long>(item->min), std::min(moved, static_cast<long long>(item->max))));
			break;
		}
		case MenuItemKind::Choice:
		{
			const int count = static_cast<int>(item->options.size());
			if (count == 0)
			{
				return;
			}
			value = ((value + steps) % count + count) % count;
			break;
		}
		default:
			return;
	}
	ChangeValue(slot, itemIndex, value);
}

bool MenuManager::ShowLocked(MenuHandle menu, int slot, MenuShow how, float duration)
{
	switch (how)
	{
		case MenuShow::Push:
			return PushLocked(menu, slot, duration);
		case MenuShow::Replace:
			return ReplaceLocked(menu, slot, duration);
		default:
			return DisplayLocked(menu, slot, duration);
	}
}

bool MenuManager::DisplayLocked(MenuHandle menu, int slot, float duration)
{
	MenuDef *def = Find(menu);
	if (!def)
	{
		return false;
	}

	// A host UI owns this slot. Stay out of its way.
	if (!m_players[slot].busyOwners.empty())
	{
		return false;
	}

	if (!panorama_hud::Available())
	{
		// Without the schema the addon isn't what's missing, the log says what is.
		if (panorama_hud::Ready())
		{
			WarnNoAddon(slot);
		}
		return false;
	}

	// A pick that closed its menu and shows a fresh one instead of pushing leaves its history behind.
	if (!m_players[slot].active && (!m_players[slot].back.empty() || !m_players[slot].forward.empty()))
	{
		EndMenus(slot, TakeHistory(slot), MenuEndReason::Cancelled);
		def = Find(menu);
		if (!def || !m_players[slot].busyOwners.empty() || m_players[slot].active)
		{
			return false;
		}
	}

	// Replace any existing menu first (fires its end callback).
	if (m_players[slot].active)
	{
		EndDisplay(slot, MenuEndReason::Cancelled);

		// That callback may have marked the slot busy or opened a menu of its own,
		// which is left alone rather than silently replaced.
		def = Find(menu);
		if (!def || !m_players[slot].busyOwners.empty() || m_players[slot].active)
		{
			return false;
		}
	}

	// Such a pick never went through EndDisplay.
	EndedInput input = ClearDisplayState(slot);

	PlayerMenu &pm = m_players[slot];
	pm.active = true;
	pm.suspended = false;
	pm.collapsed = false;
	pm.turning = false;
	pm.handle = menu;
	pm.page = PageOf(*def, std::max(def->startItem, 0));
	pm.expireTime = (duration > 0.0f) ? (m_curtime + duration) : 0.0f;
	pm.prevButtons = 0;
	pm.buttonsPrimed = false;
	pm.back.clear();
	pm.forward.clear();
	pm.selecting = HistoryEntry {};
	pm.popup = {};
	pm.editPage = 0;

	Render(slot);
	TellInputEnded(slot, std::move(input));
	return true;
}

bool MenuManager::PushLocked(MenuHandle menu, int slot, float duration)
{
	PlayerMenu &pm = m_players[slot];
	const HistoryEntry from = pm.active ? Here(slot) : pm.selecting;
	// Nothing to go back to, or not allowed on this slot, is a plain display.
	if (from.handle == kInvalidMenuHandle || !Find(from.handle) || !pm.busyOwners.empty())
	{
		return DisplayLocked(menu, slot, duration);
	}

	const bool wasActive = pm.active;
	DropForward(slot);
	// DropForward's end callbacks may have changed the display.
	if (!Find(menu) || pm.active != wasActive || (wasActive && pm.handle != from.handle))
	{
		return false;
	}
	pm.back.push_back(from);
	pm.selecting = HistoryEntry {};
	DropLeaveDialog(slot);
	// A pick that closed its menu closed the display, the push reopens it. The timeout carries on.
	pm.active = true;
	SwitchMenu(slot, menu);
	return true;
}

bool MenuManager::ReplaceLocked(MenuHandle menu, int slot, float duration)
{
	PlayerMenu &pm = m_players[slot];
	if (!pm.active || !pm.busyOwners.empty())
	{
		return DisplayLocked(menu, slot, duration);
	}
	// Same place in the history, and the player's page where the new menu still has it.
	// Else its selected item: a section added in front, like favourites, moves the pages.
	HistoryEntry here = Here(slot);
	const MenuHandle old = here.handle;
	here.handle = menu;
	const MenuDef *before = Find(old);
	const MenuDef *after = Find(menu);
	if (const int same = before && after ? PageLike(*before, *after, here.page) : -1; same >= 0)
	{
		here.page = same;
	}
	else if (after && after->startItem >= 0)
	{
		here.page = PageOf(*after, after->startItem);
	}
	SwitchMenu(slot, menu, &here);
	EndMenus(slot, {old}, MenuEndReason::Cancelled);
	return true;
}

void MenuManager::CancelMenu(int slot)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot))
	{
		return;
	}
	// The end callback is main-thread only, off-thread defers to GameFrame.
	if (!OnMainThread())
	{
		// Only the menu open or queued now, not one displayed between queueing and the drain.
		const MenuHandle open = m_players[slot].active ? m_players[slot].handle : kInvalidMenuHandle;
		const MenuHandle queued = m_players[slot].queued;
		m_pending.push_back(
			[this, slot, open, queued]
			{
				const PlayerMenu &pm = m_players[slot];
				if (pm.active && pm.handle != kInvalidMenuHandle && (pm.handle == open || pm.handle == queued))
				{
					EndDisplay(slot, MenuEndReason::Cancelled);
				}
			});
		return;
	}
	EndDisplay(slot, MenuEndReason::Cancelled);
}

bool MenuManager::BeginMenuInput(int slot, const char *prompt, const char *hint, MenuInputCancelFn onCancel, PluginId owner)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot) || !OnMainThread())
	{
		return false;
	}
	PlayerMenu &pm = m_players[slot];
	const MenuDef *def = Find(pm.handle);
	if (!pm.active || pm.suspended || !def)
	{
		return false;
	}
	EndedInput previous = TakeInput(slot);
	pm.popup = {};
	pm.inputMenu = pm.handle;
	pm.inputPrompt = StripCodes(prompt ? prompt : "");
	pm.inputHint = StripCodes(hint ? hint : "");
	pm.onInputCancel = std::move(onCancel);
	pm.inputOwner = owner;
	Render(slot);
	TellInputEnded(slot, std::move(previous));
	return true;
}

void MenuManager::EndMenuInput(int slot)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot))
	{
		return;
	}
	if (!OnMainThread())
	{
		m_pending.push_back([this, slot] { EndMenuInput(slot); });
		return;
	}
	PlayerMenu &pm = m_players[slot];
	if (pm.inputMenu == kInvalidMenuHandle)
	{
		return;
	}
	pm.inputMenu = kInvalidMenuHandle;
	pm.onInputCancel = nullptr;
	Render(slot);
}

bool MenuManager::ShowMenuMessage(int slot, const char *text, MenuTone tone, float seconds)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot) || !OnMainThread())
	{
		return false;
	}
	PlayerMenu &pm = m_players[slot];
	if (!pm.active || pm.suspended || !Find(pm.handle))
	{
		return false;
	}
	pm.message = StripCodes(text ? text : "");
	pm.messageTone = tone;
	pm.messageUntil = m_curtime + std::max(seconds, 0.5f);
	Render(slot);
	return true;
}

bool MenuManager::ShowNotice(int slot, const char *title, const char *text, const char *hint, float seconds, MenuNoticeFn onMouse1, PluginId owner)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot) || !OnMainThread())
	{
		return false;
	}
	Notice &notice = m_notices[slot];
	notice = {true,
			  StripCodes(title ? title : ""),
			  StripCodes(text ? text : ""),
			  StripCodes(hint ? hint : ""),
			  seconds > 0.0f ? m_curtime + seconds : 0.0f,
			  std::move(onMouse1),
			  -1,
			  owner};
	if (!RenderNotice(slot))
	{
		notice = {};
		return false;
	}
	return true;
}

void MenuManager::HideNotice(int slot, PluginId owner)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot))
	{
		return;
	}
	if (!OnMainThread())
	{
		m_pending.push_back([this, slot, owner] { HideNotice(slot, owner); });
		return;
	}
	if (!m_notices[slot].shown || (owner != kAnyOwner && m_notices[slot].owner != owner))
	{
		return;
	}
	m_notices[slot] = {};
	panorama_hud::HideNotice(slot);
}

bool MenuManager::ShowMenuConfirm(int slot, const char *title, const char *body, const char *cancel, const char *confirm, bool danger,
								  MenuConfirmFn onDone, PluginId owner)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot) || !OnMainThread())
	{
		return false;
	}
	PlayerMenu &pm = m_players[slot];
	const MenuDef *def = Find(pm.handle);
	if (!pm.active || pm.suspended || !def)
	{
		return false;
	}
	// A dialog already up gives way, answered as cancelled.
	MenuConfirmFn previous = std::move(pm.dialog.onDone);
	pm.popup = {};
	pm.dialog = {true,
				 StripCodes(title ? title : ""),
				 StripCodes(body ? body : ""),
				 StripCodes(cancel ? cancel : ""),
				 StripCodes(confirm ? confirm : ""),
				 danger,
				 std::move(onDone),
				 owner};
	Call(std::move(previous), slot, false);
	Render(slot);
	return true;
}

bool MenuManager::AddMenuHint(int slot, const char *keys, const char *text)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot) || !OnMainThread())
	{
		return false;
	}
	PlayerMenu &pm = m_players[slot];
	if (!pm.active || static_cast<int>(pm.hint.size()) >= panorama_hud::kHintParts)
	{
		return false;
	}
	pm.hint.emplace_back(StripCodes(keys ? keys : ""), StripCodes(text ? text : ""));
	pm.hintHidden = false;
	Render(slot);
	return true;
}

void MenuManager::ClearMenuHint(int slot)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot))
	{
		return;
	}
	if (!OnMainThread())
	{
		m_pending.push_back([this, slot] { ClearMenuHint(slot); });
		return;
	}
	PlayerMenu &pm = m_players[slot];
	if (pm.hint.empty() && !pm.hintHidden)
	{
		return;
	}
	pm.hint.clear();
	pm.hintHidden = false;
	Render(slot);
}

void MenuManager::HideMenuHint(int slot)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot))
	{
		return;
	}
	if (!OnMainThread())
	{
		m_pending.push_back([this, slot] { HideMenuHint(slot); });
		return;
	}
	PlayerMenu &pm = m_players[slot];
	if (!pm.active || (pm.hintHidden && pm.hint.empty()))
	{
		return;
	}
	pm.hint.clear();
	pm.hintHidden = true;
	Render(slot);
}

bool MenuManager::AddMenuHelp(int slot, const char *keys, const char *text)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot) || !OnMainThread())
	{
		return false;
	}
	PlayerMenu &pm = m_players[slot];
	if (!pm.active || static_cast<int>(pm.help.size()) >= panorama_hud::kHelpRows)
	{
		return false;
	}
	pm.help.emplace_back(StripCodes(keys ? keys : ""), StripCodes(text ? text : ""));
	Render(slot);
	return true;
}

void MenuManager::ClearMenuHelp(int slot)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot))
	{
		return;
	}
	if (!OnMainThread())
	{
		m_pending.push_back([this, slot] { ClearMenuHelp(slot); });
		return;
	}
	PlayerMenu &pm = m_players[slot];
	if (pm.help.empty())
	{
		return;
	}
	pm.help.clear();
	Render(slot);
}

void MenuManager::SetMenuMirrored(int slot, bool mirrored)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot))
	{
		return;
	}
	if (!OnMainThread())
	{
		m_pending.push_back([this, slot, mirrored] { SetMenuMirrored(slot, mirrored); });
		return;
	}
	PlayerMenu &pm = m_players[slot];
	if (!pm.active || pm.mirrored == mirrored)
	{
		return;
	}
	pm.mirrored = mirrored;
	Render(slot);
}

void MenuManager::SuspendMenu(int slot)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot))
	{
		return;
	}
	if (!OnMainThread())
	{
		m_pending.push_back([this, slot] { SuspendMenu(slot); });
		return;
	}
	PlayerMenu &pm = m_players[slot];
	if (!pm.active || pm.suspended)
	{
		return;
	}
	// Tick hides the window.
	pm.suspended = true;
}

void MenuManager::ResumeMenu(int slot)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot))
	{
		return;
	}
	if (!OnMainThread())
	{
		m_pending.push_back([this, slot] { ResumeMenu(slot); });
		return;
	}
	PlayerMenu &pm = m_players[slot];
	if (!pm.active || !pm.suspended)
	{
		return;
	}
	pm.suspended = false;
	Render(slot);
}

MenuHandle MenuManager::GetActiveMenu(int slot) const
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot) || !m_players[slot].active)
	{
		return kInvalidMenuHandle;
	}
	return m_players[slot].handle;
}

bool MenuManager::FreeMenu(MenuHandle menu)
{
	const MenuDef *def = Find(menu);
	if (def && (m_players[def->slot].selecting.handle == menu || InHistory(def->slot, menu)))
	{
		return false;
	}
	m_menus.erase(menu);
	return true;
}

MenuManager::EndedInput MenuManager::ClearDisplayState(int slot)
{
	PlayerMenu &pm = m_players[slot];
	// An open dialog goes with it, unanswered, and so do the typing and the message line.
	pm.dialog = {};
	pm.hint.clear();
	pm.hintHidden = false;
	pm.help.clear();
	pm.helpOpen = false;
	pm.mirrored = false;
	pm.message.clear();
	pm.messageUntil = 0.0f;
	return TakeInput(slot);
}

void MenuManager::EndDisplay(int slot, MenuEndReason reason)
{
	PlayerMenu &pm = m_players[slot];
	if (!pm.active)
	{
		return;
	}
	EndedInput input = ClearDisplayState(slot);

	MenuHandle handle = pm.handle;
	pm.active = false;
	pm.suspended = false;
	pm.handle = kInvalidMenuHandle;

	// Every menu the display went through ends with it, not only the one on screen, so their owners can free them.
	std::vector<MenuHandle> menus = TakeHistory(slot);
	menus.push_back(handle);

	EndMenus(slot, menus, reason);
	TellInputEnded(slot, std::move(input));
}

void MenuManager::EndMenus(int slot, const std::vector<MenuHandle> &menus, MenuEndReason reason)
{
	for (MenuHandle menu : menus)
	{
		// Not one the player can still reach, nor one an earlier call ended,
		// e.g. a cancel from the onSelect that the pick then ends again.
		if (MenuDef *def = Find(menu); def && !def->ended && !InHistory(slot, menu))
		{
			def->ended = true;
			m_dead.push_back(menu);
			Call(def->onEnd, menu, slot, reason);
		}
	}
}

void MenuManager::Select(int slot, int itemIndex)
{
	PlayerMenu &pm = m_players[slot];
	if (!pm.active)
	{
		return;
	}
	MenuDef *def = Find(pm.handle);
	if (!def || itemIndex < 0 || itemIndex >= static_cast<int>(def->items.size()))
	{
		return;
	}

	if (Inert(def->items[itemIndex]))
	{
		Render(slot); // re-render so the player can pick again
		return;
	}

	// Picking any row closes an open panorama popup, unless it opens its own.
	pm.popup = {};
	if (IsValue(def->items[itemIndex].kind))
	{
		ActivateValueItem(slot, itemIndex);
		return;
	}

	MenuHandle handle = pm.handle;
	// The input field's click starts typing, it never closes the menu.
	bool closeOnSelect = !def->keepOpen && def->items[itemIndex].kind != MenuItemKind::Input;

	if (closeOnSelect)
	{
		pm.selecting = Here(slot);
		pm.active = false;
		pm.handle = kInvalidMenuHandle;

		Call(def->onSelect, handle, slot, itemIndex, def->items[itemIndex].id);

		pm.selecting = HistoryEntry {};

		if (!pm.active)
		{
			// The pick ended the display, and the history ends with it.
			EndedInput input = ClearDisplayState(slot);
			std::vector<MenuHandle> menus = TakeHistory(slot);
			menus.push_back(handle);
			EndMenus(slot, menus, MenuEndReason::Selected);
			TellInputEnded(slot, std::move(input));
		}
		else
		{
			// Not when onSelect pushed a menu: this one is in its history then.
			EndMenus(slot, {handle}, MenuEndReason::Selected);
		}
	}
	else
	{
		Call(def->onSelect, handle, slot, itemIndex, def->items[itemIndex].id);
		RenderIfShown(slot, handle);
	}
}

void MenuManager::SwitchMenu(int slot, MenuHandle handle, const HistoryEntry *restore)
{
	PlayerMenu &pm = m_players[slot];
	const MenuDef *newDef = Find(handle);
	if (!newDef)
	{
		return;
	}
	pm.suspended = false;
	// Nothing there gives the cursor back.
	pm.turning = pm.turning && PanoramaLayout(*newDef) == panorama_hud::Layout::Studio;

	pm.handle = handle;
	// Typing belongs to the menu it was asked over.
	EndedInput input = pm.inputMenu != handle ? TakeInput(slot) : EndedInput {};
	pm.page = restore ? restore->page : PageOf(*newDef, std::max(newDef->startItem, 0));
	pm.popup = {};
	pm.editPage = 0;
	// expireTime is kept so the whole submenu stack shares one timeout.

	Render(slot);
	TellInputEnded(slot, std::move(input));
}

std::vector<MenuHandle> MenuManager::TakeHistory(int slot)
{
	PlayerMenu &pm = m_players[slot];
	std::vector<MenuHandle> menus;
	for (const std::vector<HistoryEntry> *stack : {&pm.back, &pm.forward})
	{
		for (const HistoryEntry &entry : *stack)
		{
			menus.push_back(entry.handle);
		}
	}
	pm.back.clear();
	pm.forward.clear();
	return menus;
}

MenuManager::HistoryEntry MenuManager::Here(int slot) const
{
	const PlayerMenu &pm = m_players[slot];
	return HistoryEntry {pm.handle, pm.page};
}

bool MenuManager::InHistory(int slot, MenuHandle menu) const
{
	const PlayerMenu &pm = m_players[slot];
	if (pm.active && pm.handle == menu)
	{
		return true;
	}
	for (const std::vector<HistoryEntry> *stack : {&pm.back, &pm.forward})
	{
		for (const HistoryEntry &entry : *stack)
		{
			if (entry.handle == menu)
			{
				return true;
			}
		}
	}
	return false;
}

bool MenuManager::StepBack(int slot, int steps)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot) || !OnMainThread())
	{
		return false;
	}
	PlayerMenu &pm = m_players[slot];
	if (!pm.active || pm.suspended)
	{
		return false;
	}
	pm.popup = {};
	bool moved = false;
	for (int i = 0; i < steps && GoBack(slot); i++)
	{
		moved = true;
	}
	return moved;
}

bool MenuManager::GoBack(int slot)
{
	PlayerMenu &pm = m_players[slot];
	while (!pm.back.empty())
	{
		HistoryEntry entry = pm.back.back();
		pm.back.pop_back();
		if (Find(entry.handle))
		{
			pm.forward.push_back(Here(slot));
			DropLeaveDialog(slot);
			SwitchMenu(slot, entry.handle, &entry);
			return true;
		}
	}
	return false;
}

bool MenuManager::GoForward(int slot)
{
	PlayerMenu &pm = m_players[slot];
	while (!pm.forward.empty())
	{
		HistoryEntry entry = pm.forward.back();
		pm.forward.pop_back();
		if (Find(entry.handle))
		{
			pm.back.push_back(Here(slot));
			DropLeaveDialog(slot);
			SwitchMenu(slot, entry.handle, &entry);
			return true;
		}
	}
	return false;
}

bool MenuManager::HasBack(int slot) const
{
	for (const HistoryEntry &entry : m_players[slot].back)
	{
		if (Find(entry.handle))
		{
			return true;
		}
	}
	return false;
}

bool MenuManager::HasForward(int slot) const
{
	for (const HistoryEntry &entry : m_players[slot].forward)
	{
		if (Find(entry.handle))
		{
			return true;
		}
	}
	return false;
}

void MenuManager::DropForward(int slot)
{
	PlayerMenu &pm = m_players[slot];
	std::vector<MenuHandle> menus;
	for (const HistoryEntry &entry : pm.forward)
	{
		menus.push_back(entry.handle);
	}
	pm.forward.clear();
	EndMenus(slot, menus, MenuEndReason::Cancelled);
}

void MenuManager::Tick(float curtime)
{
	ScopedLock lock(m_mutex);
	m_curtime = curtime;

	// Drain off-thread work on main (m_curtime now set).
	// Swap first so a closure that queues more defers it to the next tick instead of looping.
	if (!m_pending.empty())
	{
		std::vector<std::function<void()>> pending;
		pending.swap(m_pending);
		for (auto &fn : pending)
		{
			fn();
		}
	}

	// Ended menus, once nothing holds them. One a selection is still running for waits.
	std::vector<MenuHandle> dead;
	dead.swap(m_dead);
	for (MenuHandle menu : dead)
	{
		if (Find(menu) && !FreeMenu(menu))
		{
			m_dead.push_back(menu);
		}
	}

	for (int i = 0; i < MAXPLAYERS; i++)
	{
		PlayerMenu &pm = m_players[i];
		if (!pm.active)
		{
			continue;
		}
		if (pm.expireTime > 0.0f && curtime >= pm.expireTime)
		{
			EndDisplay(i, MenuEndReason::Timeout);
			continue;
		}
		if (pm.messageUntil > 0.0f && curtime >= pm.messageUntil)
		{
			pm.messageUntil = 0.0f;
			pm.message.clear();
			Render(i);
		}
	}

	// Panorama windows don't decay, they only need hiding once their display ends.
	// Hiding here, not in EndDisplay, keeps the cursor up when one menu replaces another.
	for (int i = 0; i < MAXPLAYERS; i++)
	{
		const PlayerMenu &pm = m_players[i];
		if (!pm.active || pm.suspended)
		{
			panorama_hud::Hide(i);
		}
		else if (!panorama_hud::IsShown(i) && panorama_hud::HasWorld())
		{
			Render(i); // the window went away, e.g. with the map
		}
	}

	for (int i = 0; i < MAXPLAYERS; i++)
	{
		const Notice &notice = m_notices[i];
		if (!notice.shown)
		{
			continue;
		}
		if (notice.until > 0.0f && curtime >= notice.until)
		{
			HideNotice(i);
		}
		else if ((notice.until > 0.0f && static_cast<int>(std::ceil(notice.until - curtime)) != notice.drawn) || !panorama_hud::IsNoticeShown(i))
		{
			// A window that can't come back with a map up, like the addon gone, ends the notice as it would a menu.
			if (!RenderNotice(i) && panorama_hud::HasWorld())
			{
				m_notices[i] = {};
			}
		}
	}
}

void MenuManager::ResetSlot(int slot)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot))
	{
		return;
	}
	EndDisplay(slot, MenuEndReason::Disconnect);
	// Drop busy state so a reconnecting client on this slot starts clean.
	m_players[slot].busyOwners.clear();
	m_players[slot].hintOff = false;
	m_players[slot].controlTab.clear();
	m_players[slot].queued = kInvalidMenuHandle;
	m_players[slot].connection++;
	m_players[slot].clickTokens = 0.0f;
	m_players[slot].clickAt = 0.0f;
	m_addonWarned[slot] = 0.0f;
	HideNotice(slot);
}

void MenuManager::SetExternalBusy(PluginId owner, int slot, bool busy)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot))
	{
		return;
	}
	std::vector<PluginId> &owners = m_players[slot].busyOwners;
	std::erase(owners, owner);
	if (busy)
	{
		owners.push_back(owner);
	}
	if (!busy || !m_players[slot].active)
	{
		return;
	}
	// A host menu just took the slot: drop ours.
	// EndDisplay's callback is main-thread only, so defer if we're off-thread.
	if (!OnMainThread())
	{
		MenuHandle handle = m_players[slot].handle;
		m_pending.push_back(
			[this, slot, handle]
			{
				if (m_players[slot].active && m_players[slot].handle == handle)
				{
					EndDisplay(slot, MenuEndReason::Cancelled);
				}
			});
		return;
	}
	EndDisplay(slot, MenuEndReason::Cancelled);
}

void MenuManager::Shutdown()
{
	ScopedLock lock(m_mutex);
	m_pending.clear();
	// Metamod unloads every plugin without OnPluginUnload on shutdown or meta clear, ours may be the last:
	// whatever other plugins left here, ended menus waiting for a Tick included, is leaked rather than destroyed.
	for (auto &[handle, def] : m_menus)
	{
		Abandon(def);
	}
	m_menus.clear();
	m_dead.clear();
	for (int i = 0; i < MAXPLAYERS; i++)
	{
		PlayerMenu &pm = m_players[i];
		pm.active = false;
		pm.handle = kInvalidMenuHandle;
		pm.inputMenu = kInvalidMenuHandle;
		Abandon(pm.dialog);
		Abandon(pm.onInputCancel);
		Abandon(m_notices[i]);
	}
}

int MenuManager::DropOwnedBy(PluginId owner)
{
	ScopedLock lock(m_mutex);
	// Gone before anything else, so nothing below can reach one of their callbacks.
	std::vector<MenuHandle> owned;
	int left = 0;
	for (auto it = m_menus.begin(); it != m_menus.end();)
	{
		if (it->second.owner == owner)
		{
			owned.push_back(it->first);
			// Ended ones wait for the next Tick to be freed, they aren't left over.
			left += it->second.ended ? 0 : 1;
			Abandon(it->second);
			it = m_menus.erase(it);
		}
		else
		{
			++it;
		}
	}

	for (int slot = 0; slot < MAXPLAYERS; slot++)
	{
		PlayerMenu &pm = m_players[slot];
		std::erase(pm.busyOwners, owner);
		const bool theirMenu = pm.active && std::find(owned.begin(), owned.end(), pm.handle) != owned.end();
		// Over whoever's menu. Unowned ones count as their menu's owner's.
		const bool dialog = pm.dialog.open && (pm.dialog.owner == owner || (theirMenu && pm.dialog.owner == 0));
		const bool input = pm.inputMenu != kInvalidMenuHandle && (pm.inputOwner == owner || (theirMenu && pm.inputOwner == 0));
		if (dialog)
		{
			Abandon(pm.dialog);
		}
		if (input)
		{
			Abandon(pm.onInputCancel);
			pm.inputMenu = kInvalidMenuHandle;
		}
		if (!theirMenu)
		{
			// Another plugin's menu stays up, without them.
			if (dialog || input)
			{
				Render(slot);
			}
			continue;
		}
		// Other plugins' menus in the display's history end as usual, so their owners can free them.
		EndDisplay(slot, MenuEndReason::Cancelled);
	}

	for (int slot = 0; slot < MAXPLAYERS; slot++)
	{
		if (m_notices[slot].shown && m_notices[slot].owner == owner)
		{
			Abandon(m_notices[slot]);
			panorama_hud::HideNotice(slot);
		}
	}
	return left;
}

void MenuManager::Configure(const MenuPanoramaCfg &config)
{
	ScopedLock lock(m_mutex);
	m_fontClass = "font-" + config.font;
	m_sounds = config.sounds;
	m_addonUrl = config.workshopId.empty() ? std::string() : "https://steamcommunity.com/sharedfiles/filedetails/?id=" + config.workshopId;
	m_titleClass = panorama_hud::PaletteClass(config.titleColor);
	m_itemClass = panorama_hud::PaletteClass(config.itemColor);
	m_disabledClass = panorama_hud::PaletteClass(config.disabledColor);
	for (int slot = 0; slot < MAXPLAYERS && panorama_hud::HasWorld(); slot++)
	{
		Render(slot);
		if (m_notices[slot].shown)
		{
			RenderNotice(slot);
		}
	}
}

void MenuManager::WarnNoAddon(int slot)
{
	if (m_addonWarned[slot] > 0.0f && m_curtime - m_addonWarned[slot] < kAddonWarnSeconds)
	{
		return;
	}
	m_addonWarned[slot] = m_curtime;
	if (m_addonUrl.empty())
	{
		MENU_PrintToChat(slot, MENU_ChatPhrase(slot, "Menus need the cs2menus workshop addon, which this server doesn't have."));
		return;
	}
	const std::string phrase = MENU_ChatPhrase(slot, "Menus need the cs2menus workshop addon, which this server doesn't have: {url}");
	MENU_PrintToChat(slot, FillTemplate(phrase, {{"url", m_addonUrl}}));
}

MenuHandle MenuManager::NewMenu(PluginId owner, int slot, const MenuSpec &spec)
{
	MenuDef def;
	def.owner = owner;
	def.slot = slot;
	Fill(def, spec);
	const MenuHandle menu = m_nextHandle++;
	m_menus.emplace(menu, std::move(def));
	return menu;
}

MenuHandle MenuManager::Show(PluginId owner, int slot, const MenuSpec &spec, MenuShow how, float curtime)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot))
	{
		return kInvalidMenuHandle;
	}
	const MenuHandle menu = NewMenu(owner, slot, spec);
	const float duration = spec.duration;
	// Render + possible Cancelled callback are main-thread only.
	// Off-thread defers to GameFrame.
	// The handle then reports that the display was queued, not that it will succeed:
	// a slot made busy (or a menu destroyed before the drain) can still no-op when GameFrame runs it.
	if (!OnMainThread())
	{
		m_players[slot].queued = menu;
		// For the player in the slot now, not one who takes it over before the drain.
		const unsigned connection = m_players[slot].connection;
		m_pending.push_back(
			[this, menu, slot, how, duration, connection]
			{
				if (Find(menu) && (m_players[slot].connection != connection || !ShowLocked(menu, slot, how, duration)))
				{
					EndMenus(slot, {menu}, MenuEndReason::Cancelled);
				}
				if (m_players[slot].queued == menu)
				{
					m_players[slot].queued = kInvalidMenuHandle;
				}
			});
		return menu;
	}
	m_curtime = curtime;
	if (!ShowLocked(menu, slot, how, duration))
	{
		m_menus.erase(menu);
		return kInvalidMenuHandle;
	}
	return menu;
}

bool MenuManager::Update(MenuHandle menu, const MenuSpec &spec)
{
	ScopedLock lock(m_mutex);
	MenuDef *def = Find(menu);
	if (!def || def->ended)
	{
		return false;
	}
	// Paging asks panorama_hud, which is the game thread's.
	// The spec waits on the menu, where DropOwnedBy finds its callbacks, not in m_pending.
	if (!OnMainThread())
	{
		def->pendingUpdate = spec;
		m_pending.push_back(
			[this, menu]
			{
				MenuDef *queued = Find(menu);
				if (queued && queued->pendingUpdate)
				{
					const MenuSpec latest = std::move(*queued->pendingUpdate);
					queued->pendingUpdate.reset();
					Update(menu, latest);
				}
			});
		return true;
	}
	// Newer than one still queued.
	def->pendingUpdate.reset();
	Repage(menu, *def, [&] { Fill(*def, spec); });
	return true;
}

std::string MenuManager::Plain(const MenuDef &def, const std::string &text, bool lines)
{
	const bool codes = std::any_of(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) <= 0x10 && c != '\n'; });
	if (codes && std::find(m_colorWarned.begin(), m_colorWarned.end(), def.owner) == m_colorWarned.end())
	{
		m_colorWarned.push_back(def.owner);
		MMU_LOG_WARN("Plugin %d gave menu text with chat color codes, which are left out. Menus color text by MenuTone.\n", def.owner);
	}
	return StripCodes(text, lines);
}

void MenuManager::Fill(MenuDef &def, const MenuSpec &spec)
{
	static_cast<MenuSpec &>(def) = spec;
	def.revision++;
	def.title = Plain(def, def.title);
	def.tiles = def.tiles >= MenuTileSize::Small && def.tiles <= MenuTileSize::Cards ? def.tiles : MenuTileSize::Small;

	def.sections.clear();
	def.itemSections.clear();
	def.startItem = -1;
	std::string section;
	for (size_t i = 0; i < def.items.size(); i++)
	{
		::MenuItem &item = def.items[i];
		if (!item.section.empty() && (def.sections.empty() || item.section != section))
		{
			def.sections.push_back(Plain(def, item.section));
		}
		section = item.section;
		def.itemSections.push_back(item.section.empty() ? -1 : static_cast<int>(def.sections.size()) - 1);

		item.kind = item.kind >= MenuItemKind::Button && item.kind <= MenuItemKind::Choice ? item.kind : MenuItemKind::Button;
		item.text = Plain(def, item.text);
		item.sub = Plain(def, item.sub);
		if (item.kind == MenuItemKind::Stepper)
		{
			const int low = std::min(item.min, item.max);
			item.max = std::max(item.min, item.max);
			item.min = low;
			item.step = std::max(item.step, 1);
		}
		if (item.kind == MenuItemKind::Choice)
		{
			for (std::string &option : item.options)
			{
				option = Plain(def, option, true);
			}
		}
		else
		{
			item.options.clear();
		}
		item.value = ClampValue(item, item.value);
		item.span = std::clamp(item.span, 1, 3);
		item.image = ImageToken(item.image);
		item.tint = ClassToken(item.tint.c_str());
		item.rarity = ClassToken(item.rarity.c_str());
		item.tag = Plain(def, item.tag);
		item.tagStyle = ClassToken(item.tagStyle.c_str());
		item.corner = item.corner >= MenuCorner::None && item.corner <= MenuCorner::Copy ? item.corner : MenuCorner::None;
		if (item.cells.size() > static_cast<size_t>(panorama_hud::kRowCells))
		{
			item.cells.resize(panorama_hud::kRowCells);
		}
		for (MenuCell &cell : item.cells)
		{
			cell.text = Plain(def, cell.text);
		}
		for (std::string &line : item.details)
		{
			line = Plain(def, line, true);
		}
		if (item.selected && def.startItem < 0)
		{
			def.startItem = static_cast<int>(i);
		}
	}

	for (MenuTab &tab : def.tabs)
	{
		tab.label = Plain(def, tab.label);
	}
	if (def.chips.size() > static_cast<size_t>(panorama_hud::kChipSlots))
	{
		def.chips.resize(panorama_hud::kChipSlots);
	}
	for (MenuChip &chip : def.chips)
	{
		chip.kind = chip.kind >= MenuChip::Kind::Filter && chip.kind <= MenuChip::Kind::Note ? chip.kind : MenuChip::Kind::Filter;
		chip.label = Plain(def, chip.label);
		chip.value = Plain(def, chip.value);
		for (std::string &option : chip.options)
		{
			option = Plain(def, option, true);
		}
		for (std::string &image : chip.images)
		{
			image = ImageToken(image);
		}
		// On or off for an action and a filter without options, else one of the options or none.
		const int options = static_cast<int>(chip.options.size());
		const bool action = chip.kind == MenuChip::Kind::Action;
		chip.selected = action || options == 0 ? (chip.selected > 0 ? 1 : 0) : (chip.selected >= 0 && chip.selected < options ? chip.selected : -1);
	}
	if (def.columns.size() > static_cast<size_t>(panorama_hud::kRowHeads))
	{
		def.columns.resize(panorama_hud::kRowHeads);
	}
	for (MenuColumn &column : def.columns)
	{
		column.label = Plain(def, column.label);
		column.cells = std::clamp(column.cells, 0, panorama_hud::kRowCells);
	}

	def.image = ImageToken(def.image);
	::MenuInfo &info = def.info;
	info.title = Plain(def, info.title);
	info.subtitle = Plain(def, info.subtitle);
	info.subtitleRarity = ClassToken(info.subtitleRarity.c_str());
	const float rangeMin = std::min(info.rangeMin, info.rangeMax);
	info.rangeMax = std::max(info.rangeMin, info.rangeMax);
	info.rangeMin = rangeMin;
	info.meterLabel = Plain(def, info.meterLabel);
	info.meterValue = Plain(def, info.meterValue);
	if (info.rows.size() > static_cast<size_t>(panorama_hud::kInfoRows))
	{
		info.rows.resize(panorama_hud::kInfoRows);
	}
	for (auto &[label, value] : info.rows)
	{
		label = Plain(def, label);
		value = Plain(def, value);
	}

	def.pinnedItem = IndexOf(def, def.pinned);
	def.secondaryItem = IndexOf(def, def.secondary);

	def.emptyTitle = Plain(def, def.emptyTitle);
	def.emptyText = Plain(def, def.emptyText);
	def.scope = Plain(def, def.scope);
}
