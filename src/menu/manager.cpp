#include "manager.h"
#include "src/lang/translations.h"
#include "src/utils/print.h"
#include "utils/log.h"

#include <cmath>
#include <algorithm>
#include <cctype>
#include <climits>
#include <cstdio>
#include <initializer_list>
#include <new>
#include <utility>

// Recursive so a callback can re-enter the API on the same thread.
using ScopedLock = std::lock_guard<std::recursive_mutex>;

// Substitute "{name}" placeholders in a template string. Unknown tokens are left untouched,
// and a value is never re-scanned, so a value containing "{...}" can't trigger further replacement.
static std::string FillTemplate(const std::string &tmpl, std::initializer_list<std::pair<const char *, std::string>> vars)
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

MenuManager g_MenuManager;

// Cap on nested menu callbacks, so a consumer that re-displays a menu inside its
// own onSelect/onEnd can't recurse the server into a stack overflow.
static constexpr int kMaxCallbackDepth = 16;

namespace
{
	// As panorama_hud's message and list row tones: 0 none, 1 ok, 2 warn, 3 bad.
	int ToneIndex(MenuTone tone)
	{
		return tone == MenuTone::Ok ? 1 : tone == MenuTone::Warn ? 2 : tone == MenuTone::Bad ? 3 : 0;
	}

	// PlayerMenu::editItem while the list popup holds every tab, and the "+N" tab among PlayerMenu::panoramaNav.
	constexpr int kEditTabs = -100;
	// And while the jump chip's letters are up.
	constexpr int kEditJump = -200;
	// And less the item while it holds a list row's details.
	constexpr int kEditDetails = -1000;
	constexpr int kNavMore = -2;

	// What a tab row holds, in pixels as the layouts' styles lay it out. The server can't measure text, so a tab's width
	// is guessed from its characters, on the wide side: one that would have fit going behind "+N" beats one cut off.
	constexpr int kTabCell = 10;     // a 15px uppercase character
	constexpr int kTabPadding = 30;  // a tab's padding and margin
	constexpr int kTabDot = 13;      // a marked tab's dot
	constexpr int kTabMore = 76;     // "+N" with its caret
	constexpr int kTabPager = 130;   // the page arrows at the row's end
	constexpr int kChipCell = 8;     // a 13px bold character
	constexpr int kChipPadding = 32; // a chip's padding, border and margin
	constexpr int kChipCaret = 16;
	constexpr int kTabRow = 860; // the 908 wide box's inner width

	struct DepthGuard
	{
		int &depth;
		bool entered = false;

		explicit DepthGuard(int &d) : depth(d) {}

		bool enter()
		{
			if (depth >= kMaxCallbackDepth)
			{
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

MenuManager::MenuItem *MenuManager::FindItem(MenuHandle menu, int item)
{
	MenuDef *def = Find(menu);
	if (!def || item < 0 || item >= static_cast<int>(def->items.size()))
	{
		return nullptr;
	}
	return &def->items[item];
}

const MenuManager::MenuItem *MenuManager::FindItem(MenuHandle menu, int item) const
{
	const MenuDef *def = Find(menu);
	if (!def || item < 0 || item >= static_cast<int>(def->items.size()))
	{
		return nullptr;
	}
	return &def->items[item];
}

int MenuManager::PinnedItem(const MenuDef &def) const
{
	const panorama_hud::Layout layout = PanoramaLayout(def);
	const bool showcase = layout == panorama_hud::Layout::Showcase || layout == panorama_hud::Layout::Studio;
	return showcase && def.pinned >= 0 && def.pinned < static_cast<int>(def.items.size()) ? def.pinned : -1;
}

int MenuManager::SecondaryItem(const MenuDef &def) const
{
	const bool valid = def.secondary >= 0 && def.secondary < static_cast<int>(def.items.size()) && def.secondary != def.pinned;
	return valid && PinnedItem(def) >= 0 ? def.secondary : -1;
}

bool MenuManager::StudioImages(const MenuDef &def, int section)
{
	return std::any_of(def.items.begin(), def.items.end(),
					   [section](const MenuItem &item) { return !item.control && item.section == section && !item.image.empty(); });
}

std::vector<int> MenuManager::StudioControls(const MenuDef &def, const std::string &tab, std::vector<std::string> &tabs)
{
	auto sectionOf = [&def](const MenuItem &item)
	{ return item.section >= 0 && item.section < static_cast<int>(def.sections.size()) ? def.sections[item.section] : std::string(); };
	tabs.clear();
	for (const MenuItem &item : def.items)
	{
		if (item.control && std::find(tabs.begin(), tabs.end(), sectionOf(item)) == tabs.end())
		{
			tabs.push_back(sectionOf(item));
		}
	}
	const std::string shown = tabs.empty() || std::find(tabs.begin(), tabs.end(), tab) != tabs.end() ? tab : tabs.front();
	std::vector<int> items;
	for (int i = 0; i < static_cast<int>(def.items.size()); i++)
	{
		if (def.items[i].control && sectionOf(def.items[i]) == shown)
		{
			items.push_back(i);
		}
	}
	return items;
}

bool MenuManager::OffPage(const MenuDef &def, int item) const
{
	if (item == PinnedItem(def) || item == SecondaryItem(def))
	{
		return true;
	}
	const panorama_hud::Layout layout = PanoramaLayout(def);
	return (def.items[item].control && layout == panorama_hud::Layout::Studio) || def.items[item].role == MenuItemRole::Input;
}

int MenuManager::PageItem(const MenuDef &def, const Page &page, int index) const
{
	for (int i = page.first; i < page.end && index >= 0; i++)
	{
		if (!OffPage(def, i) && index-- == 0)
		{
			return i;
		}
	}
	return -1;
}

void MenuManager::Repage(MenuHandle menu, MenuDef &def, const std::function<void()> &change)
{
	std::vector<std::pair<int, int>> viewers; // slot, first item shown
	const std::vector<Page> pages = Pages(def);
	for (int slot = 0; slot < MAXPLAYERS; slot++)
	{
		const PlayerMenu &pm = m_players[slot];
		if (pm.active && pm.handle == menu)
		{
			viewers.emplace_back(slot, pages[std::max(0, std::min(pm.page, static_cast<int>(pages.size()) - 1))].first);
		}
	}
	change();
	for (const auto &[slot, first] : viewers)
	{
		m_players[slot].page = PageOf(def, first);
	}
	RefreshMenu(menu);
}

panorama_hud::TileSize MenuManager::TileSize(const MenuDef &def) const
{
	// Longest run of items in one section on the pages, a section's items being consecutive.
	int longest = 0;
	for (int i = 0, run = 0, section = INT_MIN; i < static_cast<int>(def.items.size()); i++)
	{
		if (OffPage(def, i))
		{
			continue;
		}
		run = def.items[i].section == section ? run + 1 : 1;
		section = def.items[i].section;
		longest = std::max(longest, run);
	}
	const auto own = static_cast<panorama_hud::TileSize>(def.tileSize);
	for (auto size = panorama_hud::TileSize::Cards; size > own; size = static_cast<panorama_hud::TileSize>(static_cast<int>(size) - 1))
	{
		if (longest <= panorama_hud::TileSlots(size))
		{
			return size;
		}
	}
	return own;
}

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
} // namespace

// Stores a filter's new selection, then tells the owner, who usually rebuilds the menu. An action only tells.
void MenuManager::PickChip(int slot, int chip, int selected)
{
	PlayerMenu &pm = m_players[slot];
	const MenuHandle handle = pm.handle;
	MenuDef *def = Find(handle);
	if (!def || chip < 0 || chip >= static_cast<int>(def->chips.size()))
	{
		return;
	}
	if (!def->chips[chip].action)
	{
		def->chips[chip].selected = selected;
	}
	MenuChipFn onChip = def->onChip;
	{
		DepthGuard guard(m_callbackDepth);
		if (onChip && guard.enter())
		{
			onChip(handle, slot, chip, selected);
		}
	}
	if (pm.active && pm.handle == handle)
	{
		RenderPanorama(slot);
	}
}

int MenuManager::Segments(const MenuItem &item)
{
	const int options = static_cast<int>(item.options.size());
	return item.type == MenuItemType::Choice && options >= 2 && options <= panorama_hud::kSegments ? options : 0;
}

std::string MenuManager::OptionLabel(const std::string &option)
{
	return option.substr(0, option.find('\n'));
}

std::string MenuManager::OptionSub(const std::string &option)
{
	const size_t at = option.find('\n');
	return at == std::string::npos ? std::string() : option.substr(at + 1);
}

std::vector<MenuManager::Page> MenuManager::Pages(const MenuDef &def) const
{
	const panorama_hud::Layout layout = PanoramaLayout(def);
	// Showcase and studio pages are three columns of buttons.
	const bool buttons = layout == panorama_hud::Layout::Showcase || layout == panorama_hud::Layout::Studio;
	const bool columns = layout == panorama_hud::Layout::Columns;
	int size = layout == panorama_hud::Layout::Grid ? panorama_hud::TileSlots(TileSize(def))
			   : buttons                            ? panorama_hud::kShowcasePage
													: panorama_hud::ItemSlots(layout);
	std::vector<Page> pages;
	const int count = static_cast<int>(def.items.size());
	int rows = 0;  // on the last page, those off the pages not counted
	int slots = 0; // the buttons they take there, a Choice drawn in place one per option
	for (int i = 0; i < count; i++)
	{
		if (OffPage(def, i))
		{
			continue;
		}
		const int section = def.items[i].section;
		// A tab with image tiles holds fewer than one of buttons.
		if (buttons && (pages.empty() || pages.back().section != section))
		{
			size = StudioImages(def, section) ? panorama_hud::kStudioImageSlots : panorama_hud::kShowcasePage;
		}
		const int cost = buttons ? std::max(1, Segments(def.items[i])) : 1;
		const bool full = rows >= size || (buttons && slots + cost > panorama_hud::kShowcaseSlots);
		if (pages.empty() || (!columns && (full || pages.back().section != section)))
		{
			pages.push_back({i, i, section});
			rows = 0;
			slots = 0;
		}
		pages.back().end = i + 1;
		rows++;
		slots += cost;
	}
	if (pages.empty())
	{
		pages.push_back({});
	}
	return pages;
}

int MenuManager::PageOf(const MenuDef &def, int item) const
{
	const std::vector<Page> pages = Pages(def);
	for (int page = 0; page < static_cast<int>(pages.size()); page++)
	{
		if (item < pages[page].end)
		{
			return page;
		}
	}
	return static_cast<int>(pages.size()) - 1;
}

panorama_hud::Layout MenuManager::PanoramaLayout(const MenuDef &def) const
{
	const panorama_hud::Layout wanted = def.layout == MenuLayout::Grid       ? panorama_hud::Layout::Grid
										: def.layout == MenuLayout::Showcase ? panorama_hud::Layout::Showcase
										: def.layout == MenuLayout::Studio   ? panorama_hud::Layout::Studio
										: def.layout == MenuLayout::Columns  ? panorama_hud::Layout::Columns
																			 : panorama_hud::Layout::List;
	return panorama_hud::Available(wanted) ? wanted : panorama_hud::Layout::List;
}

std::string MenuManager::SuffixText(int slot, const MenuDef &def, const MenuItem &item) const
{
	if (item.role == MenuItemRole::Readout || item.role == MenuItemRole::Heading)
	{
		return std::string();
	}
	return item.type != MenuItemType::Normal ? ValueText(slot, def, item) : item.subtext;
}

std::string MenuManager::LineText(const MenuItem &item)
{
	return item.role == MenuItemRole::Readout && !item.subtext.empty() ? item.subtext + ": " + item.text : item.text;
}

bool MenuManager::Inert(const MenuItem &item)
{
	return item.disabled || item.role == MenuItemRole::Readout || item.role == MenuItemRole::Heading;
}

int MenuManager::ClampValue(const MenuItem &item, int value)
{
	switch (item.type)
	{
		case MenuItemType::Toggle:
			return value != 0 ? 1 : 0;
		case MenuItemType::Stepper:
			return std::max(item.min, std::min(value, item.max));
		case MenuItemType::Choice:
			return item.options.empty() ? 0 : std::max(0, std::min(value, static_cast<int>(item.options.size()) - 1));
		default:
			return value;
	}
}

std::string MenuManager::ValueText(int slot, const MenuDef &def, const MenuItem &item) const
{
	switch (item.type)
	{
		case MenuItemType::Toggle:
			return g_MenuTranslations.Translate(Lang(slot), item.value ? "On" : "Off");
		case MenuItemType::Stepper:
			return std::to_string(item.value);
		case MenuItemType::Choice:
			return item.value < static_cast<int>(item.options.size()) ? OptionLabel(item.options[item.value]) : std::string();
		default:
			return std::string();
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
	MenuItemChangeFn onChange = Find(handle)->onChange;
	// A copy: an Update from the callback frees the items.
	const std::string id = item->info;
	{
		DepthGuard guard(m_callbackDepth);
		if (onChange && guard.enter())
		{
			onChange(handle, slot, itemIndex, id, value);
		}
	}
	RefreshMenu(handle);
}

void MenuManager::StepValue(int slot, int itemIndex, int steps)
{
	const MenuItem *item = FindItem(m_players[slot].handle, itemIndex);
	if (!item || Inert(*item))
	{
		return;
	}
	int value = item->value;
	switch (item->type)
	{
		case MenuItemType::Toggle:
			value = value ? 0 : 1;
			break;
		case MenuItemType::Stepper:
		{
			// Widened so a big step near INT_MAX clamps instead of wrapping.
			const long long moved = static_cast<long long>(value) + static_cast<long long>(steps) * item->step;
			value = static_cast<int>(std::max(static_cast<long long>(item->min), std::min(moved, static_cast<long long>(item->max))));
			break;
		}
		case MenuItemType::Choice:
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

std::array<int, panorama_hud::kStepButtons> MenuManager::StepCounts(const MenuItem &item)
{
	const long long range = static_cast<long long>(item.max) - item.min;
	if (range >= 10LL * item.step)
	{
		return {-5, -1, 1, 5};
	}
	return {0, -1, 1, 0};
}

void MenuManager::ActivateValueItem(int slot, int itemIndex)
{
	PlayerMenu &pm = m_players[slot];
	const MenuItem *item = FindItem(pm.handle, itemIndex);
	if (!item)
	{
		return;
	}
	if (item->type == MenuItemType::Toggle)
	{
		StepValue(slot, itemIndex, 1);
		return;
	}
	pm.editItem = itemIndex;
	pm.editPage = 0;
	if (item->type == MenuItemType::Choice)
	{
		// Open on the page holding the current option.
		pm.editPage = item->value / panorama_hud::kListSlots;
	}
	Render(slot);
}

const MenuManager::MenuItem *MenuManager::EditedItem(int slot) const
{
	const PlayerMenu &pm = m_players[slot];
	if (pm.editItem < 0)
	{
		return nullptr;
	}
	const MenuItem *item = FindItem(pm.handle, pm.editItem);
	if (!item || item->disabled || (item->type != MenuItemType::Stepper && item->type != MenuItemType::Choice))
	{
		return nullptr;
	}
	return item;
}

void MenuManager::StopEdit(int slot)
{
	m_players[slot].editItem = -1;
	m_players[slot].editPage = 0;
	Render(slot);
}

std::string MenuManager::Lang(int slot) const
{
	return m_langResolver ? m_langResolver(slot) : std::string();
}

bool MenuManager::DisplayMenu(MenuHandle menu, int slot, float duration, float curtime)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot))
	{
		return false;
	}
	if (!Find(menu))
	{
		return false;
	}

	// Render + possible Cancelled callback are main-thread only.
	// Off-thread defers to GameFrame.
	// The bool then reports that the display was queued, not that it will succeed:
	// a slot held by externalBusy (or a menu destroyed before the drain) can still no-op when GameFrame runs it.
	if (!OnMainThread())
	{
		m_pending.push_back(
			[this, menu, slot, duration]
			{
				if (Find(menu) && !DisplayLocked(menu, slot, duration))
				{
					EndMenus(slot, {menu}, kInvalidMenuHandle, MenuEndReason::Cancelled);
				}
			});
		return true;
	}

	m_curtime = curtime;
	return DisplayLocked(menu, slot, duration);
}

bool MenuManager::DisplayLocked(MenuHandle menu, int slot, float duration)
{
	MenuDef *def = Find(menu);
	if (!def)
	{
		return false;
	}

	// A host UI owns this slot. Stay out of its way.
	if (m_players[slot].externalBusy)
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
		EndMenus(slot, TakeHistory(slot), menu, MenuEndReason::Cancelled);
		def = Find(menu);
		if (!def || m_players[slot].externalBusy || m_players[slot].active)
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
		if (!def || m_players[slot].externalBusy || m_players[slot].active)
		{
			return false;
		}
	}

	// Such a pick never went through EndDisplay.
	ClearDisplayState(slot);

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
	pm.editItem = -1;
	pm.editPage = 0;

	Render(slot);
	return true;
}

bool MenuManager::PushMenu(MenuHandle menu, int slot, float duration, float curtime)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot) || !Find(menu))
	{
		return false;
	}
	if (!OnMainThread())
	{
		m_pending.push_back(
			[this, menu, slot, duration]
			{
				if (Find(menu) && !PushLocked(menu, slot, duration))
				{
					EndMenus(slot, {menu}, kInvalidMenuHandle, MenuEndReason::Cancelled);
				}
			});
		return true;
	}
	m_curtime = curtime;
	return PushLocked(menu, slot, duration);
}

bool MenuManager::PushLocked(MenuHandle menu, int slot, float duration)
{
	PlayerMenu &pm = m_players[slot];
	const HistoryEntry from = pm.active ? Here(slot) : pm.selecting;
	// Nothing to go back to, or not allowed on this slot, is a plain display.
	if (from.handle == kInvalidMenuHandle || !Find(from.handle) || pm.externalBusy)
	{
		return DisplayLocked(menu, slot, duration);
	}

	const bool wasActive = pm.active;
	DropForward(slot, menu);
	// DropForward's end callbacks may have changed the display.
	if (!Find(menu) || pm.active != wasActive || (wasActive && pm.handle != from.handle))
	{
		return false;
	}
	pm.back.push_back(from);
	pm.selecting = HistoryEntry {};
	// A pick that closed its menu closed the display, the push reopens it. The timeout carries on.
	pm.active = true;
	SwitchMenu(slot, menu);
	return true;
}

bool MenuManager::ReplaceMenu(MenuHandle menu, int slot, float duration, float curtime)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot) || !Find(menu))
	{
		return false;
	}
	if (!OnMainThread())
	{
		m_pending.push_back(
			[this, menu, slot, duration]
			{
				if (Find(menu) && !ReplaceLocked(menu, slot, duration))
				{
					EndMenus(slot, {menu}, kInvalidMenuHandle, MenuEndReason::Cancelled);
				}
			});
		return true;
	}
	m_curtime = curtime;
	return ReplaceLocked(menu, slot, duration);
}

int MenuManager::PageLike(const MenuDef &before, const MenuDef &after, int page) const
{
	const std::vector<Page> was = Pages(before);
	const std::vector<Page> now = Pages(after);
	if (page < 0 || page >= static_cast<int>(was.size()))
	{
		return -1;
	}
	auto sectionOf = [](const MenuDef &def, const Page &at)
	{ return at.section >= 0 && at.section < static_cast<int>(def.sections.size()) ? def.sections[at.section] : std::string(); };
	auto firstOf = [](const MenuDef &def, const Page &at)
	{ return at.first < static_cast<int>(def.items.size()) ? def.items[at.first].info : std::string(); };
	const std::string section = sectionOf(before, was[page]);
	const std::string first = firstOf(before, was[page]);
	// Items without an id can't be told apart.
	for (int p = 0; !first.empty() && p < static_cast<int>(now.size()); p++)
	{
		if (sectionOf(after, now[p]) == section && firstOf(after, now[p]) == first)
		{
			return p;
		}
	}
	return page < static_cast<int>(now.size()) && sectionOf(after, now[page]) == section ? page : -1;
}

bool MenuManager::ReplaceLocked(MenuHandle menu, int slot, float duration)
{
	PlayerMenu &pm = m_players[slot];
	if (!pm.active || pm.externalBusy)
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
	EndMenus(slot, {old}, menu, MenuEndReason::Cancelled);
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
		// Only the menu open now, not one displayed between queueing and the drain.
		MenuHandle handle = m_players[slot].active ? m_players[slot].handle : kInvalidMenuHandle;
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

bool MenuManager::BeginMenuInput(int slot, const char *prompt, const char *hint, MenuInputCancelFn onCancel, int owner)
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
	pm.editItem = -1;
	pm.inputMenu = pm.handle;
	pm.inputPrompt = prompt ? prompt : "";
	pm.inputHint = hint ? hint : "";
	pm.onInputCancel = std::move(onCancel);
	pm.inputOwner = owner;
	RenderPanorama(slot);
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
	RedrawPanorama(slot);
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
	pm.message = panorama_hud::StripColors(text ? text : "");
	pm.messageTone = tone;
	pm.messageUntil = m_curtime + std::max(seconds, 0.5f);
	RenderPanorama(slot);
	return true;
}

bool MenuManager::ShowNotice(int slot, const char *title, const char *text, const char *hint, float seconds, MenuNoticeFn onMouse1, int owner)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot) || !OnMainThread())
	{
		return false;
	}
	Notice &notice = m_notices[slot];
	notice = {true,
			  panorama_hud::StripColors(title ? title : ""),
			  panorama_hud::StripColors(text ? text : ""),
			  panorama_hud::StripColors(hint ? hint : ""),
			  seconds > 0.0f ? m_curtime + seconds : 0.0f,
			  std::move(onMouse1)};
	notice.owner = owner;
	if (!RenderNotice(slot))
	{
		notice = {};
		return false;
	}
	return true;
}

void MenuManager::HideNotice(int slot, int owner)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot) || !m_notices[slot].shown || (owner != kAnyOwner && m_notices[slot].owner != owner))
	{
		return;
	}
	if (!OnMainThread())
	{
		m_pending.push_back([this, slot, owner] { HideNotice(slot, owner); });
		return;
	}
	m_notices[slot] = {};
	panorama_hud::HideNotice(slot);
}

bool MenuManager::RenderNotice(int slot)
{
	Notice &notice = m_notices[slot];
	panorama_hud::Notice view {notice.title, std::string(), notice.text, notice.hint, m_settings.panoramaFontClass};
	notice.drawn = notice.until > 0.0f ? static_cast<int>(std::ceil(notice.until - m_curtime)) : -1;
	if (notice.drawn >= 0)
	{
		char time[16];
		snprintf(time, sizeof(time), "%d:%02d", notice.drawn / 60, notice.drawn % 60);
		view.time = time;
	}
	return panorama_hud::Available(panorama_hud::Layout::Notice) && panorama_hud::ShowNotice(slot, view);
}

bool MenuManager::ShowMenuConfirm(int slot, const char *title, const char *body, const char *cancel, const char *confirm, bool danger,
								  MenuConfirmFn onDone, int owner)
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
	pm.editItem = -1;
	pm.dialog = {true,
				 panorama_hud::StripColors(title ? title : ""),
				 panorama_hud::StripColors(body ? body : ""),
				 panorama_hud::StripColors(cancel ? cancel : ""),
				 panorama_hud::StripColors(confirm ? confirm : ""),
				 danger,
				 std::move(onDone)};
	pm.dialog.owner = owner;
	if (previous)
	{
		DepthGuard guard(m_callbackDepth);
		if (guard.enter())
		{
			previous(slot, false);
		}
	}
	Render(slot);
	return true;
}

void MenuManager::AnswerDialog(int slot, bool confirmed)
{
	PlayerMenu &pm = m_players[slot];
	const MenuHandle handle = pm.handle;
	MenuConfirmFn onDone = std::move(pm.dialog.onDone);
	pm.dialog = {};
	{
		DepthGuard guard(m_callbackDepth);
		if (onDone && guard.enter())
		{
			onDone(slot, confirmed);
		}
	}
	// Unless the handler showed something else.
	if (pm.active && pm.handle == handle && !pm.dialog.open)
	{
		Render(slot);
	}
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
	pm.hint.emplace_back(keys ? keys : "", text ? text : "");
	pm.hintHidden = false;
	RedrawPanorama(slot);
	return true;
}

void MenuManager::ClearMenuHint(int slot)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot) || (m_players[slot].hint.empty() && !m_players[slot].hintHidden))
	{
		return;
	}
	if (!OnMainThread())
	{
		m_pending.push_back([this, slot] { ClearMenuHint(slot); });
		return;
	}
	PlayerMenu &pm = m_players[slot];
	pm.hint.clear();
	pm.hintHidden = false;
	RedrawPanorama(slot);
}

void MenuManager::HideMenuHint(int slot)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot) || (m_players[slot].hintHidden && m_players[slot].hint.empty()))
	{
		return;
	}
	if (!OnMainThread())
	{
		m_pending.push_back([this, slot] { HideMenuHint(slot); });
		return;
	}
	PlayerMenu &pm = m_players[slot];
	if (!pm.active)
	{
		return;
	}
	pm.hint.clear();
	pm.hintHidden = true;
	RedrawPanorama(slot);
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
	pm.help.emplace_back(keys ? keys : "", text ? text : "");
	RedrawPanorama(slot);
	return true;
}

void MenuManager::ClearMenuHelp(int slot)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot) || m_players[slot].help.empty())
	{
		return;
	}
	if (!OnMainThread())
	{
		m_pending.push_back([this, slot] { ClearMenuHelp(slot); });
		return;
	}
	PlayerMenu &pm = m_players[slot];
	pm.help.clear();
	RedrawPanorama(slot);
}

void MenuManager::SetMenuMirrored(int slot, bool mirrored)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot) || m_players[slot].mirrored == mirrored)
	{
		return;
	}
	if (!OnMainThread())
	{
		m_pending.push_back([this, slot, mirrored] { SetMenuMirrored(slot, mirrored); });
		return;
	}
	PlayerMenu &pm = m_players[slot];
	if (!pm.active)
	{
		return;
	}
	pm.mirrored = mirrored;
	RedrawPanorama(slot);
}

bool MenuManager::GuardLeave(int slot, bool wholeDisplay, std::function<void()> leave)
{
	PlayerMenu &pm = m_players[slot];
	// The dialog names the edited menu, which can be one behind the window's.
	const MenuDef *edited = Find(pm.handle);
	edited = edited && edited->edited ? edited : nullptr;
	for (size_t i = pm.back.size(); wholeDisplay && !edited && i-- > 0;)
	{
		const MenuDef *def = Find(pm.back[i].handle);
		edited = def && def->edited ? def : nullptr;
	}
	if (!edited)
	{
		return false;
	}
	const std::string lang = Lang(slot);
	const std::string title = panorama_hud::StripColors(edited->title);
	const std::string body = FillTemplate(g_MenuTranslations.Translate(lang, "{title} has changes that aren't applied."), {{"title", title}});
	const MenuHandle handle = pm.handle;
	return ShowMenuConfirm(slot, g_MenuTranslations.Translate(lang, "Discard your edits?").c_str(), body.c_str(),
						   g_MenuTranslations.Translate(lang, "Keep editing").c_str(), g_MenuTranslations.Translate(lang, "Discard").c_str(), true,
						   [this, handle, leave](int s, bool confirmed)
						   {
							   if (confirmed && m_players[s].active && m_players[s].handle == handle)
							   {
								   leave();
							   }
						   });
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
	for (int slot = 0; slot < MAXPLAYERS; slot++)
	{
		const PlayerMenu &pm = m_players[slot];
		if ((pm.active && pm.handle == menu) || pm.selecting.handle == menu || InHistory(slot, menu))
		{
			return false;
		}
	}
	m_menus.erase(menu);
	return true;
}

void MenuManager::ClearDisplayState(int slot)
{
	PlayerMenu &pm = m_players[slot];
	// An open dialog goes with it, unanswered, and so do the typing and the message line.
	pm.dialog = {};
	pm.hint.clear();
	pm.hintHidden = false;
	pm.help.clear();
	pm.helpOpen = false;
	pm.mirrored = false;
	pm.inputMenu = kInvalidMenuHandle;
	pm.onInputCancel = nullptr;
	pm.message.clear();
	pm.messageUntil = 0.0f;
}

void MenuManager::EndDisplay(int slot, MenuEndReason reason)
{
	PlayerMenu &pm = m_players[slot];
	if (!pm.active)
	{
		return;
	}
	ClearDisplayState(slot);

	MenuHandle handle = pm.handle;
	pm.active = false;
	pm.suspended = false;
	pm.handle = kInvalidMenuHandle;

	// Every menu the display went through ends with it, not only the one on screen, so their owners can free them.
	std::vector<MenuHandle> menus = TakeHistory(slot);
	menus.push_back(handle);

	EndMenus(slot, menus, kInvalidMenuHandle, reason);
}

void MenuManager::EndMenus(int slot, std::vector<MenuHandle> menus, MenuHandle current, MenuEndReason reason)
{
	std::vector<MenuHandle> ended;
	for (MenuHandle menu : menus)
	{
		// Once each, and never one the player can still reach.
		if (menu == current || std::find(ended.begin(), ended.end(), menu) != ended.end() || InHistory(slot, menu))
		{
			continue;
		}
		ended.push_back(menu);
		// Not one an earlier call ended, e.g. a cancel from the onSelect that the pick then ends again.
		// Copy the callback before invoking: the handler may show menus.
		if (MenuDef *def = Find(menu); def && !def->ended)
		{
			def->ended = true;
			m_dead.push_back(menu);
			MenuEndFn onEnd = def->onEnd;
			DepthGuard guard(m_callbackDepth);
			if (onEnd && guard.enter())
			{
				onEnd(menu, slot, reason);
			}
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
	pm.editItem = -1;
	if (def->items[itemIndex].type != MenuItemType::Normal)
	{
		ActivateValueItem(slot, itemIndex);
		return;
	}

	MenuHandle handle = pm.handle;
	MenuItemSelectFn onSelect = def->onSelect;
	const std::string id = def->items[itemIndex].info;
	// The input field's click starts typing, it never closes the menu.
	bool closeOnSelect = def->closeOnSelect && def->items[itemIndex].role != MenuItemRole::Input;

	if (closeOnSelect)
	{
		pm.selecting = Here(slot);
		pm.active = false;
		pm.handle = kInvalidMenuHandle;

		{
			DepthGuard guard(m_callbackDepth);
			if (onSelect && guard.enter())
			{
				onSelect(handle, slot, itemIndex, id);
			}
		}

		pm.selecting = HistoryEntry {};

		if (!pm.active)
		{
			// The pick ended the display, and the history ends with it.
			ClearDisplayState(slot);
			std::vector<MenuHandle> menus = TakeHistory(slot);
			menus.push_back(handle);
			EndMenus(slot, menus, kInvalidMenuHandle, MenuEndReason::Selected);
		}
		else
		{
			// Not when onSelect pushed a menu: this one is in its history then.
			EndMenus(slot, {handle}, pm.handle, MenuEndReason::Selected);
		}
	}
	else
	{
		{
			DepthGuard guard(m_callbackDepth);
			if (onSelect && guard.enter())
			{
				onSelect(handle, slot, itemIndex, id);
			}
		}
		// Re-render only if the handler left this same menu open.
		if (pm.active && pm.handle == handle)
		{
			Render(slot);
		}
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

	pm.handle = handle;
	// Typing belongs to the menu it was asked over.
	if (pm.inputMenu != kInvalidMenuHandle && pm.inputMenu != handle)
	{
		pm.inputMenu = kInvalidMenuHandle;
		pm.onInputCancel = nullptr;
	}
	pm.page = restore ? restore->page : PageOf(*newDef, std::max(newDef->startItem, 0));
	pm.editItem = -1;
	pm.editPage = 0;
	// expireTime is kept so the whole submenu stack shares one timeout.

	Render(slot);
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
	pm.editItem = -1;
	bool moved = false;
	for (int i = 0; i < steps && StepBack(slot); i++)
	{
		moved = true;
	}
	return moved;
}

bool MenuManager::StepBack(int slot)
{
	PlayerMenu &pm = m_players[slot];
	while (!pm.back.empty())
	{
		HistoryEntry entry = pm.back.back();
		pm.back.pop_back();
		if (Find(entry.handle))
		{
			pm.forward.push_back(Here(slot));
			SwitchMenu(slot, entry.handle, &entry);
			return true;
		}
	}
	return false;
}

bool MenuManager::StepForward(int slot)
{
	PlayerMenu &pm = m_players[slot];
	while (!pm.forward.empty())
	{
		HistoryEntry entry = pm.forward.back();
		pm.forward.pop_back();
		if (Find(entry.handle))
		{
			pm.back.push_back(Here(slot));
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

void MenuManager::DropForward(int slot, MenuHandle opening)
{
	PlayerMenu &pm = m_players[slot];
	std::vector<MenuHandle> menus;
	for (const HistoryEntry &entry : pm.forward)
	{
		menus.push_back(entry.handle);
	}
	pm.forward.clear();
	EndMenus(slot, menus, opening, MenuEndReason::Cancelled);
}

bool MenuManager::WantsButtonInput(int slot) const
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot))
	{
		return false;
	}
	if (m_notices[slot].onMouse1)
	{
		return true;
	}
	if (!m_players[slot].active)
	{
		return false;
	}
	// A turning studio waits for an attack press.
	return m_players[slot].turning;
}

void MenuManager::PollButtons(int slot, uint64_t heldButtons, uint64_t pressedButtons, float curtime)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot))
	{
		return;
	}
	// A click on the box itself only comes in cursor mode.
	if (m_notices[slot].onMouse1 && (heldButtons & IN_SCORE) && (pressedButtons & IN_ATTACK))
	{
		OnPanoramaClick(slot, panorama_hud::Click::Notice, -1, curtime);
		return;
	}
	PlayerMenu &pm = m_players[slot];
	if (!pm.active || pm.suspended)
	{
		return;
	}
	MenuDef *def = Find(pm.handle);
	if (!def || !pm.turning)
	{
		return;
	}

	m_curtime = curtime;

	// First poll establishes a baseline so a held key doesn't fire immediately.
	if (!pm.buttonsPrimed)
	{
		pm.prevButtons = heldButtons;
		pm.buttonsPrimed = true;
		return;
	}

	// Rising edge on the held mask, plus any button tapped and released inside this tick,
	// which never shows up in the held mask at all.
	// A button pressed and then kept down appears in both terms on the same tick, so it still only fires once.
	uint64_t newly = (heldButtons & ~pm.prevButtons) | pressedButtons;
	pm.prevButtons = heldButtons;
	if (newly == 0)
	{
		return;
	}

	// The studio's cursor comes back.
	if (newly & IN_ATTACK)
	{
		pm.turning = false;
		RenderPanorama(slot);
	}
}

void MenuManager::NavClose(int slot)
{
	PlayerMenu &pm = m_players[slot];
	MenuDef *def = Find(pm.handle);
	if (!def)
	{
		return;
	}
	if (pm.dialog.open)
	{
		AnswerDialog(slot, false);
		return;
	}
	// Any open popup goes first: a value's, a chip's list, the tabs, the jump letters or a row's details.
	if (pm.editItem != -1)
	{
		StopEdit(slot);
		return;
	}
	LeaveMenu(slot);
}

bool MenuManager::LeaveMenu(int slot)
{
	PlayerMenu &pm = m_players[slot];
	const MenuDef *def = Find(pm.handle);
	const bool exitable = def && def->exitButton;
	if (pm.back.empty() && !exitable)
	{
		return false;
	}
	auto leave = [this, slot, exitable]
	{
		if (!StepBack(slot) && exitable)
		{
			EndDisplay(slot, MenuEndReason::Exit);
		}
	};
	if (!GuardLeave(slot, false, leave))
	{
		leave();
	}
	return true;
}

void MenuManager::CommandClose(int slot, float curtime)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot))
	{
		return;
	}
	const PlayerMenu &pm = m_players[slot];
	if (!pm.active || pm.suspended || !Find(pm.handle))
	{
		return;
	}
	m_curtime = curtime;
	NavClose(slot);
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
			RedrawPanorama(i);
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
		else if (!panorama_hud::IsShown(i))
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

void MenuManager::OnPlayerDisconnect(int slot)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot))
	{
		return;
	}
	EndDisplay(slot, MenuEndReason::Disconnect);
	// Drop busy state so a reconnecting client on this slot starts clean.
	m_players[slot].externalBusy = false;
	m_players[slot].hintOff = false;
	m_players[slot].controlTab.clear();
	m_addonWarned[slot] = 0.0f;
	m_notices[slot] = {};
}

void MenuManager::SetExternalBusy(int slot, bool busy)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot))
	{
		return;
	}
	m_players[slot].externalBusy = busy;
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

// Starts `object` over without destroying what it held, which leaks.
// Destroying or moving a std::function runs code of the plugin that made it, and that plugin is already unmapped.
template<typename T>
static void Abandon(T &object)
{
	new (&object) T();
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
	for (int i = 0; i <= MAXPLAYERS; i++)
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

int MenuManager::DropOwnedBy(int owner)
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

void MenuManager::Configure(const MenuManagerSettings &settings)
{
	ScopedLock lock(m_mutex);
	m_settings = settings;
}

void MenuManager::WarnNoAddon(int slot)
{
	if (m_addonWarned[slot] > 0.0f && m_curtime - m_addonWarned[slot] < kAddonWarnSeconds)
	{
		return;
	}
	m_addonWarned[slot] = m_curtime;
	const std::string lang = Lang(slot);
	if (m_settings.addonUrl.empty())
	{
		MENU_PrintToChat(
			slot, "%s",
			mmu::ResolveColorTags(g_MenuTranslations.Translate(lang, "Menus need the cs2menus workshop addon, which this server doesn't have."))
				.c_str());
		return;
	}
	const std::string phrase =
		mmu::ResolveColorTags(g_MenuTranslations.Translate(lang, "Menus need the cs2menus workshop addon, which this server doesn't have: %s"));
	MENU_PrintToChat(slot, phrase.c_str(), m_settings.addonUrl.c_str());
}

void MenuManager::SetLanguageResolver(std::function<std::string(int)> resolver)
{
	ScopedLock lock(m_mutex);
	m_langResolver = std::move(resolver);
}

void MenuManager::RefreshMenu(MenuHandle menu)
{
	// Rendering touches the engine, defer off-thread callers to GameFrame.
	if (!OnMainThread())
	{
		m_pending.push_back([this, menu] { RefreshMenu(menu); });
		return;
	}
	for (int slot = 0; slot < MAXPLAYERS; slot++)
	{
		PlayerMenu &pm = m_players[slot];
		if (pm.active && pm.handle == menu)
		{
			Render(slot);
		}
	}
}

void MenuManager::Render(int slot)
{
	const MenuDef *def = Find(m_players[slot].handle);
	// Changes to a suspended menu show once it resumes.
	if (!def || m_players[slot].suspended)
	{
		return;
	}
	RenderPanorama(slot);
}

// The first character, uppercased when ASCII.
// With a delimiter it skips a leading prefix of up to 5 letters or digits ending in it, see MenuSpec::indexDelimiter.
static std::string IndexLetter(const std::string &text, char delimiter)
{
	size_t skip = 0;
	for (size_t i = 0; delimiter && i < text.size() && i <= 5; i++)
	{
		if (text[i] == delimiter)
		{
			skip = i > 0 ? i + 1 : 0;
			break;
		}
		if (!isalnum(static_cast<unsigned char>(text[i])))
		{
			break;
		}
	}
	if (skip >= text.size())
	{
		return std::string();
	}
	size_t n = skip + 1;
	while (n < text.size() && (static_cast<unsigned char>(text[n]) & 0xC0) == 0x80)
	{
		n++;
	}
	std::string letter = text.substr(skip, n - skip);
	if (letter.size() == 1)
	{
		letter[0] = static_cast<char>(toupper(static_cast<unsigned char>(letter[0])));
	}
	return letter;
}

std::vector<MenuManager::IndexRange> MenuManager::Groups(const MenuDef &def, int most) const
{
	const int count = static_cast<int>(def.items.size());
	std::vector<IndexRange> groups;
	for (int i = 0; i < count; i++)
	{
		// The input field and the pinned items aren't on the pages.
		if (OffPage(def, i))
		{
			continue;
		}
		std::string label = IndexLetter(panorama_hud::StripColors(def.items[i].text), def.indexDelimiter);
		if (!groups.empty() && label == groups.back().label)
		{
			continue;
		}
		// A letter coming back means the menu isn't in letter order.
		if (std::any_of(groups.begin(), groups.end(), [&label](const IndexRange &group) { return group.label == label; }))
		{
			return {};
		}
		groups.push_back({i, std::move(label)});
	}

	// Where a group ends once it has taken in the ones after it.
	std::vector<std::string> last;
	for (const IndexRange &group : groups)
	{
		last.push_back(group.label);
	}
	auto end = [&](size_t group) { return group + 1 < groups.size() ? groups[group + 1].first : count; };
	while (static_cast<int>(groups.size()) > std::max(most, 1))
	{
		size_t smallest = 1;
		for (size_t group = 2; group < groups.size(); group++)
		{
			if (end(group) - groups[group - 1].first < end(smallest) - groups[smallest - 1].first)
			{
				smallest = group;
			}
		}
		last[smallest - 1] = last[smallest];
		groups.erase(groups.begin() + smallest);
		last.erase(last.begin() + smallest);
	}
	for (size_t group = 0; group < groups.size(); group++)
	{
		if (last[group] != groups[group].label)
		{
			groups[group].label += " - " + last[group];
		}
	}
	return groups;
}

std::vector<MenuManager::IndexRange> MenuManager::JumpLetters(const MenuDef &def) const
{
	const panorama_hud::Layout layout = PanoramaLayout(def);
	if (!def.tabs.empty() || !def.sections.empty() || (layout != panorama_hud::Layout::List && layout != panorama_hud::Layout::Grid)
		|| Pages(def).size() < 2)
	{
		return {};
	}
	std::vector<IndexRange> letters = Groups(def, panorama_hud::kJumpSlots);
	return letters.size() < 2 ? std::vector<IndexRange>() : letters;
}

std::vector<MenuManager::TabEntry> MenuManager::Tabs(int slot, const MenuDef &def, const std::vector<Page> &pages, int page) const
{
	std::vector<TabEntry> tabs;
	if (!def.tabs.empty())
	{
		for (int i = 0; i < static_cast<int>(def.tabs.size()); i++)
		{
			const MenuDef::Tab &tab = def.tabs[i];
			tabs.push_back({panorama_hud::StripColors(tab.label), tab.selected, tab.marked, tab.pinned, i});
		}
		return tabs;
	}
	// The columns show every section at once.
	if (PanoramaLayout(def) == panorama_hud::Layout::Columns)
	{
		return tabs;
	}
	if (def.sections.empty())
	{
		return tabs;
	}
	const int current = pages[page].section;
	for (int p = 0; p < static_cast<int>(pages.size()); p++)
	{
		if (p > 0 && pages[p].section == pages[p - 1].section)
		{
			continue;
		}
		const int section = pages[p].section;
		std::string label;
		if (section >= 0)
		{
			label = panorama_hud::StripColors(def.sections[section]);
		}
		else
		{
			const std::string format = g_MenuTranslations.Translate(Lang(slot), "Page {n}");
			label = FillTemplate(format, {{"n", std::to_string(tabs.size() + 1)}});
		}
		tabs.push_back({std::move(label), section == current, false, false, p});
	}
	// One tab switches nothing.
	if (tabs.size() == 1)
	{
		tabs.clear();
	}
	return tabs;
}

std::vector<int> MenuManager::FitTabs(panorama_hud::Layout layout, const std::vector<TabEntry> &tabs,
									  const std::vector<panorama_hud::View::Chip> &chips, bool paged)
{
	const int count = static_cast<int>(tabs.size());
	const int slots = panorama_hud::NavSlots(layout);
	// The studio's row wraps, only the buttons run out there. The page arrows and the chips share the row.
	int room = layout == panorama_hud::Layout::Studio ? INT_MAX : kTabRow;
	room -= paged && layout != panorama_hud::Layout::Studio ? kTabPager : 0;
	for (size_t i = 0; layout != panorama_hud::Layout::Studio && i < chips.size(); i++)
	{
		const panorama_hud::View::Chip &chip = chips[i];
		room -= kChipPadding + (chip.menu ? kChipCaret : 0)
				+ kChipCell * (panorama_hud::TextCells(chip.label) + (chip.value.empty() ? 0 : panorama_hud::TextCells(chip.value) + 1));
	}
	auto width = [&tabs](int i) { return kTabPadding + (tabs[i].marked ? kTabDot : 0) + kTabCell * panorama_hud::TextCells(tabs[i].label); };
	long long total = 0;
	for (int i = 0; i < count; i++)
	{
		total += width(i);
	}
	std::vector<int> fits;
	if (count <= slots && total <= room)
	{
		for (int i = 0; i < count; i++)
		{
			fits.push_back(i);
		}
		return fits;
	}
	// The selected one and the pinned stay whatever happens, the others in order while there's room beside "+N".
	std::vector<bool> kept(count, false);
	long long used = kTabMore;
	int left = slots - 1;
	for (int i = 0; i < count && left > 0; i++)
	{
		if (tabs[i].selected || tabs[i].pinned)
		{
			kept[i] = true;
			used += width(i);
			left--;
		}
	}
	for (int i = 0; i < count && left > 0; i++)
	{
		if (kept[i])
		{
			continue;
		}
		if (used + width(i) > room)
		{
			break;
		}
		kept[i] = true;
		used += width(i);
		left--;
	}
	for (int i = 0; i < count; i++)
	{
		if (kept[i])
		{
			fits.push_back(i);
		}
	}
	return fits;
}

void MenuManager::PickTab(int slot, int tab)
{
	PlayerMenu &pm = m_players[slot];
	const MenuHandle handle = pm.handle;
	const MenuDef *def = Find(handle);
	if (!def)
	{
		return;
	}
	const std::vector<Page> pages = Pages(*def);
	const std::vector<TabEntry> tabs = Tabs(slot, *def, pages, std::max(0, std::min(pm.page, static_cast<int>(pages.size()) - 1)));
	if (tab < 0 || tab >= static_cast<int>(tabs.size()))
	{
		return;
	}
	pm.editItem = -1;
	pm.editPage = 0;
	if (def->tabs.empty())
	{
		pm.page = tabs[tab].target;
		RenderPanorama(slot);
		return;
	}
	MenuTabFn onTab = def->onTab;
	{
		DepthGuard guard(m_callbackDepth);
		if (onTab && guard.enter())
		{
			onTab(handle, slot, tabs[tab].target);
		}
	}
	// The plugin usually shows another menu. When it didn't, the list of tabs still closes.
	if (pm.active && !pm.suspended && pm.handle == handle && Find(handle))
	{
		RenderPanorama(slot);
	}
}

void MenuManager::RenderPanorama(int slot)
{
	PlayerMenu &pm = m_players[slot];
	if (!pm.active)
	{
		return;
	}

	MenuDef *def = Find(pm.handle);
	if (!def)
	{
		pm.active = false;
		pm.handle = kInvalidMenuHandle;
		return;
	}

	const std::vector<Page> pages = Pages(*def);
	const int pageCount = static_cast<int>(pages.size());
	// A live item removal can leave the page past the end.
	pm.page = std::max(0, std::min(pm.page, pageCount - 1));
	const Page &current = pages[pm.page];

	const std::string &titleColor = m_settings.panoramaTitleColor;
	const std::string &itemColor = m_settings.panoramaItemColor;
	const std::string &disabledColor = m_settings.panoramaDisabledColor;
	panorama_hud::View view;
	view.layout = PanoramaLayout(*def);
	view.tiles = TileSize(*def);
	view.collapsed = pm.collapsed;
	view.turning = pm.turning && view.layout == panorama_hud::Layout::Studio;
	if (pm.messageUntil > 0.0f)
	{
		view.message = pm.message;
		view.messageTone = ToneIndex(pm.messageTone);
	}
	if (def->edited)
	{
		view.edited = g_MenuTranslations.Translate(Lang(slot), "Edited");
	}
	view.scope = panorama_hud::StripColors(def->scope);
	view.scopeTeams = def->scopeTeams;
	view.scopeButton = static_cast<bool>(def->onScope);
	if (pm.dialog.open)
	{
		view.dialog = {true, pm.dialog.title, pm.dialog.body, pm.dialog.cancel, pm.dialog.confirm, pm.dialog.danger};
	}
	// The first Input item is the field, typing shows it even without one.
	{
		int field = -1;
		for (int i = 0; i < static_cast<int>(def->items.size()) && field < 0; i++)
		{
			field = def->items[i].role == MenuItemRole::Input ? i : -1;
		}
		const bool typing = pm.inputMenu == pm.handle;
		if (field >= 0 || typing)
		{
			view.input.shown = true;
			view.input.overlay = field < 0;
			view.input.typing = typing;
			if (typing)
			{
				view.input.text = panorama_hud::StripColors(pm.inputPrompt);
				view.input.hint = panorama_hud::StripColors(pm.inputHint);
			}
			else
			{
				const MenuItem &item = def->items[field];
				view.input.placeholder = item.text.empty();
				view.input.text = panorama_hud::StripColors(item.text.empty() ? item.subtext : item.text);
				view.input.hint = item.text.empty() ? std::string() : panorama_hud::StripColors(item.subtext);
				view.input.clear = !item.text.empty() && static_cast<bool>(def->onInputClear);
			}
		}
	}
	if ((view.layout == panorama_hud::Layout::Showcase || view.layout == panorama_hud::Layout::Studio) && !def->info.title.empty())
	{
		const MenuInfo &info = def->info;
		auto percent = [](float value) { return static_cast<int>(std::lround(std::max(0.0f, std::min(1.0f, value)) * 100.0f)); };
		view.info.shown = true;
		view.info.title = panorama_hud::StripColors(info.title);
		view.info.subtitle = panorama_hud::StripColors(info.subtitle);
		view.info.subtitleRarity = info.subtitleRarity;
		view.info.meter = info.meter >= 0.0f;
		view.info.mark = percent(info.meter);
		view.info.rangeLo = percent(info.rangeMin);
		view.info.rangeHi = percent(info.rangeMax);
		// Each band's width, from its upper end.
		int from = 0;
		for (size_t band = 0; band < info.bands.size() && band < static_cast<size_t>(panorama_hud::kInfoBands); band++)
		{
			const int to = percent(info.bands[band]);
			view.info.bands.push_back(std::max(0, to - from));
			from = std::max(from, to);
		}
		view.info.meterLabel = panorama_hud::StripColors(info.meterLabel);
		view.info.meterValue = panorama_hud::StripColors(info.meterValue);
		// A pair too long for half the card's line takes a whole one, after the short ones. The studio's card is the narrower.
		const int half = view.layout == panorama_hud::Layout::Studio ? 17 : 22;
		std::vector<panorama_hud::View::Info::Row> wide;
		for (size_t i = 0; i < info.rows.size() && i < static_cast<size_t>(panorama_hud::kInfoRows); i++)
		{
			panorama_hud::View::Info::Row row {panorama_hud::StripColors(info.rows[i].first), panorama_hud::StripColors(info.rows[i].second)};
			row.wide = panorama_hud::TextCells(row.label) + panorama_hud::TextCells(row.value) > half;
			(row.wide ? wide : view.info.rows).push_back(std::move(row));
		}
		view.info.rows.insert(view.info.rows.end(), wide.begin(), wide.end());
	}
	view.image = def->image;
	view.fontClass = m_settings.panoramaFontClass;
	view.sounds = m_settings.panoramaSounds;
	view.title = panorama_hud::StripColors(def->title);
	view.titleColor = titleColor;
	view.navColor = itemColor;
	view.closeButton = def->exitButton;
	view.backButton = HasBack(slot);
	view.forwardButton = HasForward(slot);
	view.refreshButton = static_cast<bool>(def->onRefresh);

	const int pinned = PinnedItem(*def);
	if (pinned >= 0)
	{
		const MenuItem &item = def->items[pinned];
		view.action = panorama_hud::StripColors(item.text);
		view.actionColor = item.disabled ? disabledColor : itemColor;
		view.actionDisabled = item.disabled;
	}
	if (const int secondary = SecondaryItem(*def); secondary >= 0)
	{
		view.action2 = panorama_hud::StripColors(def->items[secondary].text);
		view.action2Disabled = def->items[secondary].disabled;
	}
	if (view.layout == panorama_hud::Layout::Studio)
	{
		std::vector<std::string> tabs;
		const std::vector<int> controls = StudioControls(*def, pm.controlTab, tabs);
		pm.controlSlots.clear();
		pm.controlOptions.clear();
		for (int i : controls)
		{
			const MenuItem &item = def->items[i];
			// A Choice drawn in place takes a slot per option.
			const int segments = Segments(item);
			for (int option = 0; option < std::max(segments, 1) && static_cast<int>(view.controls.size()) < panorama_hud::kStudioControls; option++)
			{
				panorama_hud::View::ControlButton control;
				if (segments > 0)
				{
					control.label = panorama_hud::StripColors(OptionLabel(item.options[option]));
					control.segCount = segments;
					control.segIndex = option;
					control.highlight = option == item.value;
					control.disabled = item.disabled;
				}
				else
				{
					control.heading = item.role == MenuItemRole::Heading;
					control.readout = item.role == MenuItemRole::Readout;
					control.label = panorama_hud::StripColors(control.readout ? item.text : LineText(item));
					control.sub = control.readout ? panorama_hud::StripColors(item.subtext) : std::string();
					control.disabled = control.readout ? item.disabled : Inert(item);
					control.highlight = item.highlight;
					control.span = control.heading ? 3 : item.span;
				}
				view.controls.push_back(std::move(control));
				pm.controlSlots.push_back(i);
				pm.controlOptions.push_back(segments > 0 ? option : -1);
			}
		}
		const bool known = std::find(tabs.begin(), tabs.end(), pm.controlTab) != tabs.end();
		for (int i = 0; i < static_cast<int>(tabs.size()) && i < panorama_hud::kStudioControlTabs; i++)
		{
			view.controlTabs.push_back({panorama_hud::StripColors(tabs[i]), known ? tabs[i] == pm.controlTab : i == 0});
		}
		// The pill: how to stop while turning, else the plugin's parts or how to start, or none when the plugin hid it.
		const std::string lang = Lang(slot);
		auto part = [](std::vector<panorama_hud::View::HintPart> &parts, const std::string &keys, const std::string &text)
		{
			panorama_hud::View::HintPart p;
			std::string key;
			for (char c : keys + " ")
			{
				if (c != ' ')
				{
					key += c;
				}
				else if (!key.empty())
				{
					p.keys.push_back(std::move(key));
					key.clear();
				}
			}
			p.text = panorama_hud::StripColors(text);
			parts.push_back(std::move(p));
		};
		if (view.turning)
		{
			part(view.hint, "LMB", g_MenuTranslations.Translate(lang, "Stop turning"));
		}
		else if (pm.hint.empty() && !pm.hintHidden)
		{
			part(view.hint, "LMB", g_MenuTranslations.Translate(lang, "Turn the view"));
		}
		else
		{
			for (const auto &[keys, text] : pm.hint)
			{
				part(view.hint, keys, text);
			}
		}
		if (pm.hintOff)
		{
			view.hint.clear();
		}
		for (const auto &[keys, text] : pm.help)
		{
			part(view.help, keys, text);
		}
		view.helpOpen = pm.helpOpen;
		view.helpTitle = g_MenuTranslations.Translate(lang, "Keys");
		view.hintToggle = g_MenuTranslations.Translate(lang, pm.hintOff ? "Show key hints" : "Hide key hints");
		view.mirrored = pm.mirrored;
	}
	const bool columns = view.layout == panorama_hud::Layout::Columns;
	const bool buttons = view.layout == panorama_hud::Layout::Showcase || view.layout == panorama_hud::Layout::Studio;
	int columnUsed[panorama_hud::kColumns] = {};
	pm.panoramaSlots.assign(columns ? panorama_hud::kColumnSlots : 0, -1);
	pm.panoramaOptions.clear();
	for (int i = current.first; i < current.end; i++)
	{
		if (OffPage(*def, i))
		{
			continue;
		}
		const MenuItem &item = def->items[i];
		// A Choice drawn in place: a button per option, the picked one lit.
		if (const int segments = buttons ? Segments(item) : 0; segments > 0)
		{
			for (int option = 0; option < segments; option++)
			{
				panorama_hud::View::Row row;
				row.text = panorama_hud::StripColors(OptionLabel(item.options[option]));
				row.color = ToneColor(item.tone, item.disabled ? disabledColor : itemColor);
				row.disabled = item.disabled;
				row.segCount = segments;
				row.segIndex = option;
				row.highlight = option == item.value;
				view.rows.push_back(std::move(row));
				pm.panoramaSlots.push_back(i);
				pm.panoramaOptions.push_back(option);
			}
			continue;
		}
		panorama_hud::View::Row row;
		row.text = panorama_hud::StripColors(LineText(item));
		row.color = ToneColor(item.tone, Inert(item) ? disabledColor : itemColor);
		row.disabled = Inert(item);
		row.image = item.image;
		row.imageTint = item.imageTint;
		row.rarity = item.rarity;
		row.tag = panorama_hud::StripColors(item.tag);
		row.tagStyle = item.tagStyle;
		row.teams = item.teams;
		row.locked = item.locked;
		row.corner = static_cast<panorama_hud::View::Corner>(item.corner);
		row.highlight = item.highlight;
		switch (item.type)
		{
			case MenuItemType::Toggle:
				row.control = panorama_hud::View::Control::Toggle;
				row.on = item.value != 0;
				break;
			case MenuItemType::Stepper:
				row.control = panorama_hud::View::Control::Stepper;
				break;
			case MenuItemType::Choice:
				row.control = panorama_hud::View::Control::Choice;
				break;
			default:
				break;
		}
		if (const std::string suffix = SuffixText(slot, *def, item); !suffix.empty())
		{
			row.value = panorama_hud::StripColors(suffix);
		}
		if (!def->columns.empty())
		{
			row.details = !item.details.empty();
			for (const MenuCell &cell : item.cells)
			{
				const std::string &base = Inert(item) ? disabledColor : itemColor;
				const int tier = cell.tone >= MenuTone::Tier1 && cell.tone <= MenuTone::Tier10
									 ? static_cast<int>(cell.tone) - static_cast<int>(MenuTone::Tier1) + 1
									 : 0;
				row.cells.push_back({cell.text, ToneColor(cell.tone, base), tier, cell.tone != MenuTone::Default});
			}
		}
		if (columns)
		{
			// Its section is its column, in the order added.
			const int column = std::max(item.section, 0);
			row.heading = item.role == MenuItemRole::Heading;
			row.half = item.span < 2 && !row.heading;
			if (row.heading)
			{
				row.text = panorama_hud::StripColors(item.text);
				row.color = ToneColor(item.tone, itemColor);
				row.value.clear();
			}
			if (column < panorama_hud::kColumns)
			{
				if (static_cast<int>(view.columns.size()) <= column)
				{
					view.columns.resize(column + 1);
				}
				int &used = columnUsed[column];
				if (used < panorama_hud::kColumnRows)
				{
					row.slot = column * panorama_hud::kColumnRows + used++;
					pm.panoramaSlots[row.slot] = i;
				}
				view.columns[column].count += row.heading ? 0 : 1;
			}
		}
		if (buttons)
		{
			row.span = item.span;
			// Its label over its value, where the other layouts list "label: value".
			if (item.role == MenuItemRole::Readout)
			{
				row.readout = true;
				row.disabled = item.disabled;
				row.text = panorama_hud::StripColors(item.text);
				row.color = ToneColor(item.tone, itemColor);
				row.value = panorama_hud::StripColors(item.subtext);
			}
			else if (item.role == MenuItemRole::Heading)
			{
				row.heading = true;
				row.span = 3;
				row.image.clear();
				row.text = panorama_hud::StripColors(item.text);
				row.color = ToneColor(item.tone, itemColor);
				row.value.clear();
			}
			pm.panoramaSlots.push_back(i);
			pm.panoramaOptions.push_back(-1);
		}
		view.rows.push_back(std::move(row));
	}

	// The list popup open on a page of `count` rows, `rowOf` making each.
	auto fillList = [&](const std::string &title, int count, auto rowOf)
	{
		view.list.open = true;
		view.list.title = title;
		const int listPages = std::max(1, (count + panorama_hud::kListSlots - 1) / panorama_hud::kListSlots);
		pm.editPage = std::max(0, std::min(pm.editPage, listPages - 1));
		const int first = pm.editPage * panorama_hud::kListSlots;
		for (int i = first; i < std::min(first + panorama_hud::kListSlots, count); i++)
		{
			view.list.rows.push_back(rowOf(i));
		}
		if (listPages > 1)
		{
			view.list.page = std::to_string(pm.editPage + 1) + "/" + std::to_string(listPages);
			view.list.prev = pm.editPage > 0;
			view.list.next = pm.editPage + 1 < listPages;
		}
	};
	for (const MenuDef::Chip &chip : def->chips)
	{
		panorama_hud::View::Chip c;
		c.label = panorama_hud::StripColors(chip.label);
		if (chip.note)
		{
			c.note = true;
			c.value = panorama_hud::StripColors(chip.value);
			view.chips.push_back(std::move(c));
			continue;
		}
		c.menu = !chip.options.empty();
		c.on = c.menu && !chip.action ? chip.selected >= 0 : chip.selected > 0;
		if (c.menu && c.on && !chip.action)
		{
			c.value = panorama_hud::StripColors(OptionLabel(chip.options[chip.selected]));
		}
		view.chips.push_back(std::move(c));
	}
	// A long sorted list gets the jump chip after the plugin's, showing the page's letter.
	const std::vector<IndexRange> letters = JumpLetters(*def);
	if (letters.size() < 2 || view.chips.size() >= static_cast<size_t>(panorama_hud::kChipSlots))
	{
		pm.editItem = pm.editItem == kEditJump ? -1 : pm.editItem;
	}
	else
	{
		int at = 0;
		while (at + 1 < static_cast<int>(letters.size()) && letters[at + 1].first <= current.first)
		{
			at++;
		}
		panorama_hud::View::Chip jump;
		jump.label = g_MenuTranslations.Translate(Lang(slot), "Jump to");
		jump.value = letters[at].label;
		jump.menu = true;
		view.chips.push_back(jump);
		if (pm.editItem == kEditJump)
		{
			view.jump.open = true;
			view.jump.title = jump.label;
			view.jump.selected = at;
			for (const IndexRange &letter : letters)
			{
				view.jump.letters.push_back(letter.label);
			}
		}
	}
	if (const int chip = -2 - pm.editItem; chip >= 0 && chip < static_cast<int>(def->chips.size()) && !def->chips[chip].options.empty())
	{
		const MenuDef::Chip &edited = def->chips[chip];
		fillList(panorama_hud::StripColors(edited.label), static_cast<int>(edited.options.size()),
				 [&edited](int i)
				 {
					 panorama_hud::View::ListRow row;
					 row.label = panorama_hud::StripColors(OptionLabel(edited.options[i]));
					 row.sub = panorama_hud::StripColors(OptionSub(edited.options[i]));
					 row.selected = !edited.action && i == edited.selected;
					 row.tone = i < static_cast<int>(edited.tones.size()) ? ToneIndex(edited.tones[i]) : 0;
					 row.image = i < static_cast<int>(edited.images.size()) ? edited.images[i] : std::string();
					 return row;
				 });
	}
	if (const int item = kEditDetails - pm.editItem; item >= 0 && item < static_cast<int>(def->items.size()) && !def->items[item].details.empty())
	{
		const std::vector<std::string> &lines = def->items[item].details;
		fillList(panorama_hud::StripColors(def->items[item].text), static_cast<int>(lines.size()),
				 [&lines](int i)
				 {
					 panorama_hud::View::ListRow row;
					 row.label = panorama_hud::StripColors(OptionLabel(lines[i]));
					 row.sub = panorama_hud::StripColors(OptionSub(lines[i]));
					 return row;
				 });
	}
	for (int c = 0; c < static_cast<int>(view.columns.size()); c++)
	{
		view.columns[c].label = c < static_cast<int>(def->sections.size()) ? panorama_hud::StripColors(def->sections[c]) : std::string();
	}
	if (view.rows.empty() && !def->emptyTitle.empty())
	{
		view.emptyTitle = panorama_hud::StripColors(def->emptyTitle);
		view.emptyText = panorama_hud::StripColors(def->emptyText);
		view.emptyLoading = def->emptyLoading;
	}
	if (const MenuItem *edited = EditedItem(slot))
	{
		const std::string title = panorama_hud::StripColors(edited->text);
		if (edited->type == MenuItemType::Stepper)
		{
			view.step.open = true;
			view.step.title = title;
			view.step.readout = std::to_string(edited->value);
			const auto counts = StepCounts(*edited);
			for (int b = 0; b < panorama_hud::kStepButtons; b++)
			{
				if (counts[b] == 0)
				{
					continue;
				}
				panorama_hud::View::StepButton &button = view.step.buttons[b];
				button.label = (counts[b] > 0 ? "+" : "") + std::to_string(static_cast<long long>(counts[b]) * edited->step);
				button.enabled = counts[b] < 0 ? edited->value > edited->min : edited->value < edited->max;
			}
		}
		else
		{
			fillList(title, static_cast<int>(edited->options.size()),
					 [edited](int i)
					 {
						 panorama_hud::View::ListRow row;
						 row.label = panorama_hud::StripColors(OptionLabel(edited->options[i]));
						 row.sub = panorama_hud::StripColors(OptionSub(edited->options[i]));
						 row.selected = i == edited->value;
						 return row;
					 });
		}
	}

	pm.panoramaNav.clear();
	// The columns are the whole menu's: a section without cells shows no headings over its rows.
	// By section, not page, so a page of rows without cells in a sorted list keeps the headings and their sort arrows.
	const bool cells = std::any_of(def->items.begin(), def->items.end(),
								   [&current](const MenuItem &item) { return item.section == current.section && !item.cells.empty(); });
	if (view.layout == panorama_hud::Layout::List && cells)
	{
		for (const MenuDef::Column &column : def->columns)
		{
			view.heads.push_back({panorama_hud::StripColors(column.label), column.cells, column.sort});
		}
		view.headButtons = static_cast<bool>(def->onColumn);
		view.details = std::any_of(def->items.begin(), def->items.end(), [](const MenuItem &item) { return !item.details.empty(); });
	}
	// Arrows: the current section's pages.
	int sectionFirst = pm.page;
	while (sectionFirst > 0 && pages[sectionFirst - 1].section == current.section)
	{
		sectionFirst--;
	}
	int sectionEnd = pm.page + 1;
	while (sectionEnd < pageCount && pages[sectionEnd].section == current.section)
	{
		sectionEnd++;
	}
	if (sectionEnd - sectionFirst > 1)
	{
		view.page = std::to_string(pm.page - sectionFirst + 1) + "/" + std::to_string(sectionEnd - sectionFirst);
		view.prev = pm.page > sectionFirst;
		view.next = pm.page + 1 < sectionEnd;
	}
	// Tabs: the plugin's own, else one per section or page. The ones the row has no room for go behind "+N".
	const std::vector<TabEntry> tabs = Tabs(slot, *def, pages, pm.page);
	const std::vector<int> fits = FitTabs(view.layout, tabs, view.chips, !view.page.empty());
	const int hidden = static_cast<int>(tabs.size() - fits.size());
	// "+N" follows the last tab that isn't pinned, so it sits before one that adds a tab.
	int moreAfter = -1;
	for (int k = 0; hidden > 0 && k < static_cast<int>(fits.size()); k++)
	{
		moreAfter = tabs[fits[k]].pinned ? moreAfter : k;
	}
	auto addMore = [&]
	{
		view.navMore = static_cast<int>(view.nav.size());
		view.nav.push_back({"+" + std::to_string(hidden), pm.editItem == kEditTabs});
		pm.panoramaNav.push_back(kNavMore);
	};
	if (hidden > 0 && moreAfter < 0)
	{
		addMore();
	}
	for (int k = 0; k < static_cast<int>(fits.size()); k++)
	{
		const TabEntry &tab = tabs[fits[k]];
		view.nav.push_back({tab.label, tab.selected, tab.marked});
		pm.panoramaNav.push_back(fits[k]);
		if (hidden > 0 && k == moreAfter)
		{
			addMore();
		}
	}
	// Every tab in the list popup, a pick there as good as a click on the tab.
	if (pm.editItem == kEditTabs && hidden == 0)
	{
		pm.editItem = -1;
	}
	if (pm.editItem == kEditTabs)
	{
		fillList(view.title, static_cast<int>(tabs.size()),
				 [&tabs](int i)
				 {
					 panorama_hud::View::ListRow row;
					 row.label = tabs[i].label;
					 row.selected = tabs[i].selected;
					 row.marked = tabs[i].marked;
					 return row;
				 });
	}

	// Between maps there's no world to put a window in: Tick draws it again once the next map is up.
	if (!panorama_hud::Show(slot, view) && panorama_hud::HasWorld())
	{
		// No window for this player, so nothing to see or click: end it on the next frame, outside this render.
		const MenuHandle shown = pm.handle;
		m_pending.push_back(
			[this, slot, shown]
			{
				if (m_players[slot].active && m_players[slot].handle == shown && panorama_hud::HasWorld() && !panorama_hud::IsShown(slot))
				{
					MMU_LOG_WARN("No panorama window for slot %d, its menu is closed.\n", slot);
					EndDisplay(slot, MenuEndReason::Cancelled);
				}
			});
	}
}

void MenuManager::RedrawPanorama(int slot)
{
	const PlayerMenu &pm = m_players[slot];
	if (pm.active && !pm.suspended && Find(pm.handle))
	{
		RenderPanorama(slot);
	}
}

int MenuManager::ClickedItem(int slot, int index) const
{
	const PlayerMenu &pm = m_players[slot];
	const MenuDef *shown = Find(pm.handle);
	if (!shown)
	{
		return -1;
	}
	// Columns, showcase and studio keep which item each slot drew. The list and the grid draw a page in order.
	if (!pm.panoramaSlots.empty())
	{
		const int item = index >= 0 && index < static_cast<int>(pm.panoramaSlots.size()) ? pm.panoramaSlots[index] : -1;
		// As last drawn: an item removed off the main thread is gone before the redraw.
		return item < static_cast<int>(shown->items.size()) ? item : -1;
	}
	const std::vector<Page> pages = Pages(*shown);
	return pm.page < static_cast<int>(pages.size()) ? PageItem(*shown, pages[pm.page], index) : -1;
}

void MenuManager::OnPanoramaClick(int slot, panorama_hud::Click click, int index, float curtime)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot))
	{
		return;
	}
	// Selection callbacks are main-thread only.
	if (!OnMainThread())
	{
		m_pending.push_back([this, slot, click, index, curtime] { OnPanoramaClick(slot, click, index, curtime); });
		return;
	}
	if (click == panorama_hud::Click::Notice)
	{
		// A copy, the callback may show or hide the notice.
		MenuNoticeFn onMouse1 = m_notices[slot].onMouse1;
		DepthGuard guard(m_callbackDepth);
		if (onMouse1 && guard.enter())
		{
			onMouse1(slot);
		}
		return;
	}
	PlayerMenu &pm = m_players[slot];
	if (!pm.active || pm.suspended || !Find(pm.handle))
	{
		return;
	}
	m_curtime = curtime;

	if (pm.dialog.open)
	{
		if (click == panorama_hud::Click::DialogYes || click == panorama_hud::Click::DialogNo)
		{
			MenuConfirmFn onDone = std::move(pm.dialog.onDone);
			pm.dialog = {};
			{
				DepthGuard guard(m_callbackDepth);
				if (onDone && guard.enter())
				{
					onDone(slot, click == panorama_hud::Click::DialogYes);
				}
			}
			RedrawPanorama(slot);
		}
		return;
	}

	// A click calls off typing first. On the field that's all it does.
	if (pm.inputMenu != kInvalidMenuHandle)
	{
		const MenuHandle typing = std::exchange(pm.inputMenu, kInvalidMenuHandle);
		MenuInputCancelFn onCancel = std::move(pm.onInputCancel);
		pm.onInputCancel = nullptr;
		{
			DepthGuard guard(m_callbackDepth);
			if (onCancel && typing == pm.handle && guard.enter())
			{
				onCancel(typing, slot);
			}
		}
		if (click == panorama_hud::Click::Input)
		{
			if (pm.active && Find(pm.handle))
			{
				RenderPanorama(slot);
			}
			return;
		}
		if (!pm.active || !Find(pm.handle))
		{
			return;
		}
	}

	switch (click)
	{
		case panorama_hud::Click::Close:
		{
			// The window's own X closes the whole display, history included. Back has its own button here.
			pm.editItem = -1;
			const MenuDef *shown = Find(pm.handle);
			if (shown && shown->exitButton && !GuardLeave(slot, true, [this, slot] { EndDisplay(slot, MenuEndReason::Exit); }))
			{
				EndDisplay(slot, MenuEndReason::Exit);
			}
			break;
		}
		case panorama_hud::Click::Back:
			// The header's buttons are only dimmed with nothing to do, their clicks still come.
			if (!HasBack(slot))
			{
				break;
			}
			pm.editItem = -1;
			if (!GuardLeave(slot, false, [this, slot] { StepBack(slot); }))
			{
				StepBack(slot);
			}
			break;
		case panorama_hud::Click::Forward:
			if (!HasForward(slot))
			{
				break;
			}
			pm.editItem = -1;
			StepForward(slot);
			break;
		case panorama_hud::Click::Collapse:
			pm.editItem = -1;
			pm.collapsed = !pm.collapsed;
			Render(slot);
			break;
		case panorama_hud::Click::Refresh:
		{
			// The owner rebuilds the page, usually with Show(..., MenuShow::Replace).
			const MenuDef *shown = Find(pm.handle);
			MenuRefreshFn onRefresh = shown ? shown->onRefresh : nullptr;
			DepthGuard guard(m_callbackDepth);
			if (onRefresh && guard.enter())
			{
				pm.editItem = -1;
				onRefresh(pm.handle, slot);
			}
			break;
		}
		case panorama_hud::Click::PopupClose:
			StopEdit(slot);
			break;
		case panorama_hud::Click::Step:
		{
			const MenuItem *edited = EditedItem(slot);
			if (edited && edited->type == MenuItemType::Stepper && index >= 0 && index < panorama_hud::kStepButtons)
			{
				const int count = StepCounts(*edited)[index];
				if (count != 0)
				{
					StepValue(slot, pm.editItem, count);
				}
			}
			break;
		}
		case panorama_hud::Click::InputClear:
		{
			const MenuHandle handle = pm.handle;
			const MenuDef &shown = *Find(handle);
			// Only drawn while the field has text.
			const bool drawn = std::any_of(shown.items.begin(), shown.items.end(),
										   [](const MenuItem &item) { return item.role == MenuItemRole::Input && !item.text.empty(); });
			MenuInputClearFn onClear = shown.onInputClear;
			DepthGuard guard(m_callbackDepth);
			if (drawn && onClear && guard.enter())
			{
				pm.editItem = -1;
				onClear(handle, slot);
			}
			break;
		}
		case panorama_hud::Click::Scope:
		{
			const MenuHandle handle = pm.handle;
			MenuScopeFn onScope = Find(handle)->onScope;
			DepthGuard guard(m_callbackDepth);
			if (onScope && guard.enter())
			{
				pm.editItem = -1;
				onScope(handle, slot);
			}
			break;
		}
		case panorama_hud::Click::Input:
		{
			const MenuDef &shown = *Find(pm.handle);
			for (int i = 0; i < static_cast<int>(shown.items.size()); i++)
			{
				if (shown.items[i].role == MenuItemRole::Input)
				{
					pm.editItem = -1;
					Select(slot, i);
					break;
				}
			}
			break;
		}
		case panorama_hud::Click::Chip:
		{
			const MenuDef &shown = *Find(pm.handle);
			// The one after the plugin's is the jump chip, when it's there.
			if (index == static_cast<int>(shown.chips.size()))
			{
				pm.editItem = pm.editItem == kEditJump ? -1 : kEditJump;
				RenderPanorama(slot);
				break;
			}
			if (index < 0 || index >= static_cast<int>(shown.chips.size()))
			{
				break;
			}
			const MenuDef::Chip &chip = shown.chips[index];
			if (chip.note)
			{
				break;
			}
			if (chip.options.empty())
			{
				pm.editItem = -1;
				PickChip(slot, index, chip.action ? 0 : chip.selected > 0 ? 0 : 1);
				break;
			}
			// A second click closes its list.
			const bool open = pm.editItem == -2 - index;
			pm.editItem = open ? -1 : -2 - index;
			pm.editPage = open || chip.action || chip.selected < 0 ? 0 : chip.selected / panorama_hud::kListSlots;
			RenderPanorama(slot);
			break;
		}
		case panorama_hud::Click::Jump:
		{
			const MenuDef &shown = *Find(pm.handle);
			const std::vector<IndexRange> letters = JumpLetters(shown);
			if (pm.editItem == kEditJump && index >= 0 && index < static_cast<int>(letters.size()))
			{
				pm.editItem = -1;
				pm.page = PageOf(shown, letters[index].first);
				RenderPanorama(slot);
			}
			break;
		}
		case panorama_hud::Click::ListRow:
		{
			if (pm.editItem == kEditTabs)
			{
				PickTab(slot, pm.editPage * panorama_hud::kListSlots + index);
				break;
			}
			if (const int chip = -2 - pm.editItem; chip >= 0)
			{
				const MenuDef &shown = *Find(pm.handle);
				const int option = pm.editPage * panorama_hud::kListSlots + index;
				if (chip < static_cast<int>(shown.chips.size()) && index >= 0 && option < static_cast<int>(shown.chips[chip].options.size()))
				{
					// Like a dropdown, and a filter's selected option again clears it.
					const int selected = !shown.chips[chip].action && option == shown.chips[chip].selected ? -1 : option;
					pm.editItem = -1;
					pm.editPage = 0;
					PickChip(slot, chip, selected);
				}
				break;
			}
			const MenuItem *edited = EditedItem(slot);
			const int option = pm.editPage * panorama_hud::kListSlots + index;
			if (edited && edited->type == MenuItemType::Choice && index >= 0 && option < static_cast<int>(edited->options.size()))
			{
				// A pick closes the list, like a dropdown.
				const int itemIndex = pm.editItem;
				pm.editItem = -1;
				pm.editPage = 0;
				ChangeValue(slot, itemIndex, option);
			}
			break;
		}
		case panorama_hud::Click::ListPrev:
		case panorama_hud::Click::ListNext:
			if (EditedItem(slot) || pm.editItem <= -2)
			{
				// RenderPanorama clamps the page.
				pm.editPage = std::max(0, pm.editPage + (click == panorama_hud::Click::ListNext ? 1 : -1));
				RenderPanorama(slot);
			}
			break;
		case panorama_hud::Click::Nav:
		{
			if (index < 0 || index >= static_cast<int>(pm.panoramaNav.size()))
			{
				break;
			}
			const int target = pm.panoramaNav[index];
			if (target == kNavMore)
			{
				// A second click closes the list.
				pm.editItem = pm.editItem == kEditTabs ? -1 : kEditTabs;
				pm.editPage = 0;
				RenderPanorama(slot);
			}
			else
			{
				PickTab(slot, target);
			}
			break;
		}
		case panorama_hud::Click::Item:
		{
			const MenuDef &shown = *Find(pm.handle);
			const int item = ClickedItem(slot, index);
			const int option = index >= 0 && index < static_cast<int>(pm.panoramaOptions.size()) ? pm.panoramaOptions[index] : -1;
			if (item >= 0 && option >= 0)
			{
				// A segment of a Choice drawn in place: the pick is the click.
				pm.editItem = -1;
				if (Inert(shown.items[item]))
				{
					Render(slot);
				}
				else
				{
					ChangeValue(slot, item, option);
				}
			}
			else if (item >= 0)
			{
				// Select re-renders on a disabled row.
				Select(slot, item);
			}
			break;
		}
		case panorama_hud::Click::ItemDec:
		case panorama_hud::Click::ItemInc:
		{
			// A list row's own buttons: a Stepper a step, a Choice the option before or after, without the popup.
			const MenuDef &shown = *Find(pm.handle);
			const int item = ClickedItem(slot, index);
			if (item >= 0 && shown.items[item].type != MenuItemType::Toggle)
			{
				pm.editItem = -1;
				StepValue(slot, item, click == panorama_hud::Click::ItemDec ? -1 : 1);
			}
			break;
		}
		case panorama_hud::Click::Corner:
		{
			const MenuHandle handle = pm.handle;
			const int item = ClickedItem(slot, index);
			// The list's is its row's details, a second click closes them.
			if (PanoramaLayout(*Find(handle)) == panorama_hud::Layout::List)
			{
				if (item >= 0 && !Find(handle)->items[item].details.empty())
				{
					pm.editItem = pm.editItem == kEditDetails - item ? -1 : kEditDetails - item;
					pm.editPage = 0;
					RenderPanorama(slot);
				}
				break;
			}
			MenuItemCornerFn onCorner = Find(handle)->onCorner;
			DepthGuard guard(m_callbackDepth);
			if (item >= 0 && Find(handle)->items[item].corner != MenuCorner::None && onCorner && guard.enter())
			{
				const std::string id = Find(handle)->items[item].info;
				onCorner(handle, slot, item, id);
			}
			break;
		}
		case panorama_hud::Click::Action:
		{
			const int pinned = PinnedItem(*Find(pm.handle));
			if (pinned >= 0)
			{
				Select(slot, pinned);
			}
			break;
		}
		case panorama_hud::Click::Action2:
		{
			const int secondary = SecondaryItem(*Find(pm.handle));
			if (secondary >= 0)
			{
				Select(slot, secondary);
			}
			break;
		}
		case panorama_hud::Click::Control:
		{
			// The control behind the slot, as last drawn. A segment of a Choice drawn in place picks its option.
			if (index < 0 || index >= static_cast<int>(pm.controlSlots.size()))
			{
				break;
			}
			const int item = pm.controlSlots[index];
			const int option = pm.controlOptions[index];
			if (option < 0)
			{
				Select(slot, item);
				break;
			}
			pm.editItem = -1;
			if (const MenuItem *control = FindItem(pm.handle, item); control && !Inert(*control))
			{
				ChangeValue(slot, item, option);
			}
			break;
		}
		case panorama_hud::Click::Help:
			pm.helpOpen = !pm.helpOpen;
			RenderPanorama(slot);
			break;
		case panorama_hud::Click::HintToggle:
			pm.hintOff = !pm.hintOff;
			RenderPanorama(slot);
			break;
		case panorama_hud::Click::ControlTab:
		{
			std::vector<std::string> tabs;
			StudioControls(*Find(pm.handle), pm.controlTab, tabs);
			if (index < static_cast<int>(tabs.size()))
			{
				pm.controlTab = tabs[index];
				RenderPanorama(slot);
			}
			break;
		}
		case panorama_hud::Click::Stage:
			if (PanoramaLayout(*Find(pm.handle)) != panorama_hud::Layout::Studio)
			{
				break;
			}
			// The cursor goes, so the mouse turns the view. PollButtons brings it back on the next attack press.
			pm.editItem = -1;
			pm.turning = true;
			pm.buttonsPrimed = false;
			RenderPanorama(slot);
			break;
		case panorama_hud::Click::PagePrev:
		case panorama_hud::Click::PageNext:
		{
			// Within the current section, the tabs switch sections.
			const std::vector<Page> pages = Pages(*Find(pm.handle));
			const int target = pm.page + (click == panorama_hud::Click::PageNext ? 1 : -1);
			if (pm.page < static_cast<int>(pages.size()) && target >= 0 && target < static_cast<int>(pages.size())
				&& pages[target].section == pages[pm.page].section)
			{
				pm.page = target;
				RenderPanorama(slot);
			}
			break;
		}
		case panorama_hud::Click::Column:
		{
			const MenuHandle handle = pm.handle;
			const MenuDef &shown = *Find(handle);
			if (index < 0 || index >= static_cast<int>(shown.columns.size()))
			{
				break;
			}
			MenuColumnFn onColumn = shown.onColumn;
			DepthGuard guard(m_callbackDepth);
			if (onColumn && guard.enter())
			{
				onColumn(handle, slot, index);
			}
			break;
		}
		case panorama_hud::Click::Notice:
		case panorama_hud::Click::None:
			break;
	}
}

MenuHandle MenuManager::NewMenu(int owner, const MenuSpec &spec)
{
	MenuDef def;
	def.owner = owner;
	Fill(def, spec);
	const MenuHandle menu = m_nextHandle++;
	m_menus.emplace(menu, std::move(def));
	return menu;
}

MenuHandle MenuManager::Show(int owner, int slot, const MenuSpec &spec, MenuShow how, float curtime)
{
	ScopedLock lock(m_mutex);
	if (!mmu::ValidSlot(slot))
	{
		return kInvalidMenuHandle;
	}
	const MenuHandle menu = NewMenu(owner, spec);
	const bool shown = how == MenuShow::Push      ? PushMenu(menu, slot, spec.duration, curtime)
					   : how == MenuShow::Replace ? ReplaceMenu(menu, slot, spec.duration, curtime)
												  : DisplayMenu(menu, slot, spec.duration, curtime);
	if (!shown)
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
	Repage(menu, *def, [&] { Fill(*def, spec); });
	return true;
}

std::string MenuManager::Plain(const MenuDef &def, const std::string &text)
{
	std::string out;
	out.reserve(text.size());
	bool codes = false;
	for (char c : text)
	{
		// Line breaks stay: an option's second line follows one.
		if (static_cast<unsigned char>(c) <= 0x10 && c != '\n')
		{
			codes = true;
			continue;
		}
		out += c;
	}
	if (codes && std::find(m_colorWarned.begin(), m_colorWarned.end(), def.owner) == m_colorWarned.end())
	{
		m_colorWarned.push_back(def.owner);
		MMU_LOG_WARN("Plugin %d gave menu text with chat color codes, which are left out. Menus color text by MenuTone.\n", def.owner);
	}
	return out;
}

void MenuManager::Fill(MenuDef &def, const MenuSpec &spec)
{
	def.title = Plain(def, spec.title);
	def.layout = spec.layout;
	def.tileSize = spec.tiles;

	def.items.clear();
	def.sections.clear();
	def.startItem = -1;
	bool started = false;
	std::string section;
	for (size_t i = 0; i < spec.items.size(); i++)
	{
		const ::MenuItem &in = spec.items[i];
		if (!in.section.empty() && (def.sections.empty() || in.section != section))
		{
			def.sections.push_back(Plain(def, in.section));
		}
		section = in.section;

		MenuItem item;
		item.text = Plain(def, in.text);
		item.info = in.id;
		item.subtext = Plain(def, in.sub);
		item.tone = in.tone;
		item.section = in.section.empty() ? -1 : static_cast<int>(def.sections.size()) - 1;
		switch (in.kind)
		{
			case MenuItemKind::Readout:
				item.role = MenuItemRole::Readout;
				break;
			case MenuItemKind::Heading:
				item.role = MenuItemRole::Heading;
				break;
			case MenuItemKind::Input:
				item.role = MenuItemRole::Input;
				break;
			case MenuItemKind::Toggle:
				item.type = MenuItemType::Toggle;
				break;
			case MenuItemKind::Stepper:
				item.type = MenuItemType::Stepper;
				item.min = std::min(in.min, in.max);
				item.max = std::max(in.min, in.max);
				item.step = std::max(in.step, 1);
				break;
			case MenuItemKind::Choice:
				item.type = MenuItemType::Choice;
				for (const std::string &option : in.options)
				{
					item.options.push_back(Plain(def, option));
				}
				break;
			default:
				break;
		}
		item.value = ClampValue(item, in.value);
		item.disabled = in.disabled;
		item.highlight = in.highlight;
		item.control = in.control;
		item.span = std::clamp(in.span, 1, 3);
		item.image = in.image;
		item.imageTint = ClassToken(in.tint.c_str());
		item.rarity = ClassToken(in.rarity.c_str());
		item.tag = Plain(def, in.tag);
		item.tagStyle = ClassToken(in.tagStyle.c_str());
		item.teams = in.teams;
		item.locked = in.locked;
		item.corner = in.corner >= MenuCorner::None && in.corner <= MenuCorner::Copy ? in.corner : MenuCorner::None;
		for (size_t k = 0; k < in.cells.size() && k < static_cast<size_t>(panorama_hud::kRowCells); k++)
		{
			item.cells.push_back({Plain(def, in.cells[k].text), in.cells[k].tone});
		}
		for (const std::string &line : in.details)
		{
			item.details.push_back(Plain(def, line));
		}
		if (in.selected && !started)
		{
			def.startItem = static_cast<int>(i);
			started = true;
		}
		def.items.push_back(std::move(item));
	}

	def.tabs.clear();
	for (const MenuTab &in : spec.tabs)
	{
		def.tabs.push_back({Plain(def, in.label), in.selected, in.marked, in.pinned});
	}
	def.chips.clear();
	for (size_t i = 0; i < spec.chips.size() && i < static_cast<size_t>(panorama_hud::kChipSlots); i++)
	{
		const MenuChip &in = spec.chips[i];
		MenuDef::Chip chip;
		chip.label = Plain(def, in.label);
		chip.note = in.kind == MenuChip::Kind::Note;
		chip.action = in.kind == MenuChip::Kind::Action;
		chip.value = Plain(def, in.value);
		for (const std::string &option : in.options)
		{
			chip.options.push_back(Plain(def, option));
		}
		chip.tones = in.tones;
		chip.images = in.images;
		// On or off for an action and a filter without options, else one of the options or none.
		const int options = static_cast<int>(chip.options.size());
		chip.selected = chip.action || options == 0 ? (in.selected > 0 ? 1 : 0) : (in.selected >= 0 && in.selected < options ? in.selected : -1);
		def.chips.push_back(std::move(chip));
	}
	def.columns.clear();
	for (size_t i = 0; i < spec.columns.size() && i < static_cast<size_t>(panorama_hud::kRowHeads); i++)
	{
		const MenuColumn &in = spec.columns[i];
		def.columns.push_back({Plain(def, in.label), std::clamp(in.cells, 0, panorama_hud::kRowCells), in.sort});
	}

	def.image = spec.image;
	MenuInfo &info = def.info;
	info = MenuInfo {};
	info.title = Plain(def, spec.info.title);
	info.subtitle = Plain(def, spec.info.subtitle);
	info.subtitleRarity = ClassToken(spec.info.subtitleRarity.c_str());
	info.meter = spec.info.meter;
	info.rangeMin = std::min(spec.info.rangeMin, spec.info.rangeMax);
	info.rangeMax = std::max(spec.info.rangeMin, spec.info.rangeMax);
	info.bands = spec.info.bands;
	info.meterLabel = Plain(def, spec.info.meterLabel);
	info.meterValue = Plain(def, spec.info.meterValue);
	for (size_t i = 0; i < spec.info.rows.size() && i < static_cast<size_t>(panorama_hud::kInfoRows); i++)
	{
		info.rows.emplace_back(Plain(def, spec.info.rows[i].first), Plain(def, spec.info.rows[i].second));
	}

	auto indexOf = [&def](const std::string &id)
	{
		for (size_t i = 0; !id.empty() && i < def.items.size(); i++)
		{
			if (def.items[i].info == id)
			{
				return static_cast<int>(i);
			}
		}
		return -1;
	};
	def.pinned = indexOf(spec.pinned);
	def.secondary = indexOf(spec.secondary);

	def.emptyTitle = Plain(def, spec.emptyTitle);
	def.emptyText = Plain(def, spec.emptyText);
	def.emptyLoading = spec.emptyLoading;
	def.scope = Plain(def, spec.scope);
	def.scopeTeams = spec.scopeTeams;
	def.edited = spec.edited;
	def.closeOnSelect = !spec.keepOpen;
	def.exitButton = spec.closeButton;
	def.indexDelimiter = spec.indexDelimiter;

	def.onSelect = spec.onSelect;
	def.onChange = spec.onChange;
	def.onCorner = spec.onCorner;
	def.onChip = spec.onChip;
	def.onTab = spec.onTab;
	def.onColumn = spec.onColumn;
	def.onScope = spec.onScope;
	def.onRefresh = spec.onRefresh;
	def.onInputClear = spec.onInputClear;
	def.onEnd = spec.onEnd;
}

std::string MenuManager::ToneColor(MenuTone tone, const std::string &base) const
{
	// Snapped to the addon's palette when drawn.
	switch (tone)
	{
		case MenuTone::Muted:
			return m_settings.panoramaDisabledColor;
		case MenuTone::Accent:
			return "#E060C0";
		case MenuTone::Ok:
			return "#4CAF50";
		case MenuTone::Warn:
			return "#FFD700";
		case MenuTone::Bad:
			return "#FF5050";
		case MenuTone::Tier1:
			return "#66CC66";
		case MenuTone::Tier2:
			return "#4CAF50";
		case MenuTone::Tier3:
			return "#9EB825";
		case MenuTone::Tier4:
			return "#FFFF00";
		case MenuTone::Tier5:
			return "#FFD700";
		case MenuTone::Tier6:
			return "#FF5050";
		case MenuTone::Tier7:
			return "#CC3030";
		case MenuTone::Tier8:
			return "#C03030";
		case MenuTone::Tier9:
			return "#E060C0";
		case MenuTone::Tier10:
			return "#FF6699";
		default:
			return base;
	}
}
