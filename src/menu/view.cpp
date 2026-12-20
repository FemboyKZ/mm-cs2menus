#include "manager_internal.h"
#include "src/lang/translations.h"

#include <algorithm>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdio>

using namespace menu_internal;

namespace
{
	// As panorama_hud's message and list row tones: 0 none, 1 ok, 2 warn, 3 bad.
	int ToneIndex(MenuTone tone)
	{
		return tone == MenuTone::Ok ? 1 : tone == MenuTone::Warn ? 2 : tone == MenuTone::Bad ? 3 : 0;
	}

	// What a tab row holds, in pixels as the layouts' styles lay it out.
	// The server can't measure text, so a tab's width is guessed from its characters, on the wide side:
	// one that would have fit going behind "+N" beats one cut off.
	constexpr int kTabCell = 10;     // a 15px uppercase character
	constexpr int kTabPadding = 30;  // a tab's padding and margin
	constexpr int kTabDot = 13;      // a marked tab's dot
	constexpr int kTabMore = 76;     // "+N" with its caret
	constexpr int kTabPager = 130;   // the page arrows at the row's end
	constexpr int kChipCell = 8;     // a 13px bold character
	constexpr int kChipPadding = 32; // a chip's padding, border and margin
	constexpr int kChipCaret = 16;
	constexpr int kTabRow = 860; // the 908 wide box's inner width

	// The first character, uppercased when ASCII.
	// With a delimiter it skips a leading prefix of up to 5 letters or digits ending in it, see MenuSpec::indexDelimiter.
	std::string IndexLetter(const std::string &text, char delimiter)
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
} // namespace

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
					   [section](const MenuItem &item) { return !item.control && item.sectionIndex == section && !item.image.empty(); });
}

std::vector<int> MenuManager::StudioControls(const MenuDef &def, const std::string &tab, std::vector<std::string> &tabs)
{
	auto sectionOf = [&def](const MenuItem &item)
	{ return item.sectionIndex >= 0 && item.sectionIndex < static_cast<int>(def.sections.size()) ? def.sections[item.sectionIndex] : std::string(); };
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
	return (def.items[item].control && layout == panorama_hud::Layout::Studio) || def.items[item].kind == MenuItemKind::Input;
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

MenuTileSize MenuManager::TileSize(const MenuDef &def) const
{
	// Longest run of items in one section on the pages, a section's items being consecutive.
	int longest = 0;
	for (int i = 0, run = 0, section = INT_MIN; i < static_cast<int>(def.items.size()); i++)
	{
		if (OffPage(def, i))
		{
			continue;
		}
		run = def.items[i].sectionIndex == section ? run + 1 : 1;
		section = def.items[i].sectionIndex;
		longest = std::max(longest, run);
	}
	const MenuTileSize own = def.tileSize;
	for (auto size = MenuTileSize::Cards; size > own; size = static_cast<MenuTileSize>(static_cast<int>(size) - 1))
	{
		if (longest <= panorama_hud::TileSlots(size))
		{
			return size;
		}
	}
	return own;
}

int MenuManager::Segments(const MenuItem &item)
{
	const int options = static_cast<int>(item.options.size());
	return item.kind == MenuItemKind::Choice && options >= 2 && options <= panorama_hud::kSegments ? options : 0;
}

std::string MenuManager::OptionLabel(const std::string &option)
{
	return option.substr(0, option.find('\n'));
}

std::string MenuManager::OptionSub(const std::string &option)
{
	const size_t at = option.find('\n');
	return at == std::string::npos ? std::string() : StripCodes(option.substr(at + 1));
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
		const int section = def.items[i].sectionIndex;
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
	if (item.kind == MenuItemKind::Readout || item.kind == MenuItemKind::Heading)
	{
		return std::string();
	}
	return IsValue(item.kind) ? ValueText(slot, def, item) : item.sub;
}

std::string MenuManager::LineText(const MenuItem &item)
{
	return item.kind == MenuItemKind::Readout && !item.sub.empty() ? item.sub + ": " + item.text : item.text;
}

std::string MenuManager::ValueText(int slot, const MenuDef &def, const MenuItem &item) const
{
	switch (item.kind)
	{
		case MenuItemKind::Toggle:
			return g_MenuTranslations.Translate(Lang(slot), item.value ? "On" : "Off");
		case MenuItemKind::Stepper:
			return std::to_string(item.value);
		case MenuItemKind::Choice:
			return item.value < static_cast<int>(item.options.size()) ? OptionLabel(item.options[item.value]) : std::string();
		default:
			return std::string();
	}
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
	{ return at.first < static_cast<int>(def.items.size()) ? def.items[at.first].id : std::string(); };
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
		std::string label = IndexLetter(def.items[i].text, def.indexDelimiter);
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

std::vector<MenuManager::IndexRange> MenuManager::JumpLetters(const MenuDef &def, const std::vector<Page> &pages) const
{
	const panorama_hud::Layout layout = PanoramaLayout(def);
	if (!def.tabs.empty() || !def.sections.empty() || (layout != panorama_hud::Layout::List && layout != panorama_hud::Layout::Grid)
		|| pages.size() < 2)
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
			const MenuTab &tab = def.tabs[i];
			tabs.push_back({tab.label, tab.selected, tab.marked, tab.pinned, i});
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
			label = def.sections[section];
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
		EndDisplay(slot, MenuEndReason::Cancelled);
		return;
	}

	const std::vector<Page> pages = Pages(*def);
	const int pageCount = static_cast<int>(pages.size());
	// A live item removal can leave the page past the end.
	pm.page = std::max(0, std::min(pm.page, pageCount - 1));
	const Page &current = pages[pm.page];

	const std::string &titleColor = m_titleClass;
	const std::string &itemColor = m_itemClass;
	const std::string &disabledColor = m_disabledClass;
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
	view.scope = def->scope;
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
			field = def->items[i].kind == MenuItemKind::Input ? i : -1;
		}
		const bool typing = pm.inputMenu == pm.handle;
		if (field >= 0 || typing)
		{
			view.input.shown = true;
			view.input.overlay = field < 0;
			view.input.typing = typing;
			if (typing)
			{
				view.input.text = pm.inputPrompt;
				view.input.hint = pm.inputHint;
			}
			else
			{
				const MenuItem &item = def->items[field];
				view.input.placeholder = item.text.empty();
				view.input.text = item.text.empty() ? item.sub : item.text;
				view.input.hint = item.text.empty() ? std::string() : item.sub;
				view.input.clear = !item.text.empty() && static_cast<bool>(def->onInputClear);
			}
		}
	}
	if ((view.layout == panorama_hud::Layout::Showcase || view.layout == panorama_hud::Layout::Studio) && !def->info.title.empty())
	{
		const MenuInfo &info = def->info;
		auto percent = [](float value) { return static_cast<int>(std::lround(std::max(0.0f, std::min(1.0f, value)) * 100.0f)); };
		view.info.shown = true;
		view.info.title = info.title;
		view.info.subtitle = info.subtitle;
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
		view.info.meterLabel = info.meterLabel;
		view.info.meterValue = info.meterValue;
		// A pair too long for half the card's line takes a whole one, after the short ones. The studio's card is the narrower.
		const int half = view.layout == panorama_hud::Layout::Studio ? 17 : 22;
		std::vector<panorama_hud::View::Info::Row> wide;
		for (size_t i = 0; i < info.rows.size() && i < static_cast<size_t>(panorama_hud::kInfoRows); i++)
		{
			panorama_hud::View::Info::Row row {info.rows[i].first, info.rows[i].second};
			row.wide = panorama_hud::TextCells(row.label) + panorama_hud::TextCells(row.value) > half;
			(row.wide ? wide : view.info.rows).push_back(std::move(row));
		}
		view.info.rows.insert(view.info.rows.end(), wide.begin(), wide.end());
	}
	view.image = def->image;
	view.fontClass = m_settings.panoramaFontClass;
	view.sounds = m_settings.panoramaSounds;
	view.title = def->title;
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
		view.action = item.text;
		view.actionColor = item.disabled ? disabledColor : itemColor;
		view.actionDisabled = item.disabled;
	}
	if (const int secondary = SecondaryItem(*def); secondary >= 0)
	{
		view.action2 = def->items[secondary].text;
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
					control.label = OptionLabel(item.options[option]);
					control.segCount = segments;
					control.segIndex = option;
					control.highlight = option == item.value;
					control.disabled = item.disabled;
				}
				else
				{
					control.heading = item.kind == MenuItemKind::Heading;
					control.readout = item.kind == MenuItemKind::Readout;
					control.label = control.readout ? item.text : LineText(item);
					control.sub = control.readout ? item.sub : std::string();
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
			view.controlTabs.push_back({tabs[i], known ? tabs[i] == pm.controlTab : i == 0});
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
			p.text = StripCodes(text);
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
				row.text = OptionLabel(item.options[option]);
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
		row.text = LineText(item);
		row.color = ToneColor(item.tone, Inert(item) ? disabledColor : itemColor);
		row.disabled = Inert(item);
		row.image = item.image;
		row.imageTint = item.tint;
		row.rarity = item.rarity;
		row.tag = item.tag;
		row.tagStyle = item.tagStyle;
		row.teams = item.teams;
		row.locked = item.locked;
		row.corner = item.corner;
		row.highlight = item.highlight;
		if (IsValue(item.kind))
		{
			row.control = item.kind;
			row.on = item.kind == MenuItemKind::Toggle && item.value != 0;
		}
		if (const std::string suffix = SuffixText(slot, *def, item); !suffix.empty())
		{
			row.value = suffix;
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
			const int column = std::max(item.sectionIndex, 0);
			row.heading = item.kind == MenuItemKind::Heading;
			row.half = item.span < 2 && !row.heading;
			if (row.heading)
			{
				row.text = item.text;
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
			if (item.kind == MenuItemKind::Readout)
			{
				row.readout = true;
				row.disabled = item.disabled;
				row.text = item.text;
				row.color = ToneColor(item.tone, itemColor);
				row.value = item.sub;
			}
			else if (item.kind == MenuItemKind::Heading)
			{
				row.heading = true;
				row.span = 3;
				row.image.clear();
				row.text = item.text;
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
	for (const MenuChip &chip : def->chips)
	{
		panorama_hud::View::Chip c;
		c.label = chip.label;
		if (chip.kind == MenuChip::Kind::Note)
		{
			c.note = true;
			c.value = chip.value;
			view.chips.push_back(std::move(c));
			continue;
		}
		c.menu = !chip.options.empty();
		const bool action = chip.kind == MenuChip::Kind::Action;
		c.on = c.menu && !action ? chip.selected >= 0 : chip.selected > 0;
		if (c.menu && c.on && !action)
		{
			c.value = OptionLabel(chip.options[chip.selected]);
		}
		view.chips.push_back(std::move(c));
	}
	// A long sorted list gets the jump chip after the plugin's, showing the page's letter.
	const std::vector<IndexRange> letters = JumpLetters(*def, pages);
	if (letters.size() < 2 || view.chips.size() >= static_cast<size_t>(panorama_hud::kChipSlots))
	{
		pm.popup = pm.popup.kind == Popup::Kind::Jump ? Popup {} : pm.popup;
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
		if (pm.popup.kind == Popup::Kind::Jump)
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
	if (const int chip = pm.popup.kind == Popup::Kind::Chip ? pm.popup.index : -1;
		chip >= 0 && chip < static_cast<int>(def->chips.size()) && !def->chips[chip].options.empty())
	{
		const MenuChip &edited = def->chips[chip];
		fillList(edited.label, static_cast<int>(edited.options.size()),
				 [&edited](int i)
				 {
					 panorama_hud::View::ListRow row;
					 row.label = OptionLabel(edited.options[i]);
					 row.sub = OptionSub(edited.options[i]);
					 row.selected = edited.kind != MenuChip::Kind::Action && i == edited.selected;
					 row.tone = i < static_cast<int>(edited.tones.size()) ? ToneIndex(edited.tones[i]) : 0;
					 row.image = i < static_cast<int>(edited.images.size()) ? edited.images[i] : std::string();
					 return row;
				 });
	}
	if (const int item = pm.popup.kind == Popup::Kind::Details ? pm.popup.index : -1;
		item >= 0 && item < static_cast<int>(def->items.size()) && !def->items[item].details.empty())
	{
		const std::vector<std::string> &lines = def->items[item].details;
		fillList(def->items[item].text, static_cast<int>(lines.size()),
				 [&lines](int i)
				 {
					 panorama_hud::View::ListRow row;
					 row.label = OptionLabel(lines[i]);
					 row.sub = OptionSub(lines[i]);
					 return row;
				 });
	}
	for (int c = 0; c < static_cast<int>(view.columns.size()); c++)
	{
		view.columns[c].label = c < static_cast<int>(def->sections.size()) ? def->sections[c] : std::string();
	}
	if (view.rows.empty() && !def->emptyTitle.empty())
	{
		view.emptyTitle = def->emptyTitle;
		view.emptyText = def->emptyText;
		view.emptyLoading = def->emptyLoading;
	}
	if (const MenuItem *edited = EditedItem(slot))
	{
		const std::string title = edited->text;
		if (edited->kind == MenuItemKind::Stepper)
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
						 row.label = OptionLabel(edited->options[i]);
						 row.sub = OptionSub(edited->options[i]);
						 row.selected = i == edited->value;
						 return row;
					 });
		}
	}

	pm.panoramaNav.clear();
	// The columns are the whole menu's: a section without cells shows no headings over its rows.
	// By section, not page, so a page of rows without cells in a sorted list keeps the headings and their sort arrows.
	const bool cells = std::any_of(def->items.begin(), def->items.end(),
								   [&current](const MenuItem &item) { return item.sectionIndex == current.section && !item.cells.empty(); });
	if (view.layout == panorama_hud::Layout::List && cells)
	{
		for (const MenuColumn &column : def->columns)
		{
			view.heads.push_back({column.label, column.cells, column.sort});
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
		view.nav.push_back({"+" + std::to_string(hidden), pm.popup.kind == Popup::Kind::Tabs});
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
	if (pm.popup.kind == Popup::Kind::Tabs && hidden == 0)
	{
		pm.popup = {};
	}
	if (pm.popup.kind == Popup::Kind::Tabs)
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

std::string MenuManager::ToneColor(MenuTone tone, const std::string &base) const
{
	switch (tone)
	{
		case MenuTone::Muted:
			return m_disabledClass;
		case MenuTone::Accent:
			return panorama_hud::PaletteClass("#E060C0");
		case MenuTone::Ok:
			return panorama_hud::PaletteClass("#4CAF50");
		case MenuTone::Warn:
			return panorama_hud::PaletteClass("#FFD700");
		case MenuTone::Bad:
			return panorama_hud::PaletteClass("#FF5050");
		case MenuTone::Tier1:
			return panorama_hud::PaletteClass("#66CC66");
		case MenuTone::Tier2:
			return panorama_hud::PaletteClass("#4CAF50");
		case MenuTone::Tier3:
			return panorama_hud::PaletteClass("#9EB825");
		case MenuTone::Tier4:
			return panorama_hud::PaletteClass("#FFFF00");
		case MenuTone::Tier5:
			return panorama_hud::PaletteClass("#FFD700");
		case MenuTone::Tier6:
			return panorama_hud::PaletteClass("#FF5050");
		case MenuTone::Tier7:
			return panorama_hud::PaletteClass("#CC3030");
		case MenuTone::Tier8:
			return panorama_hud::PaletteClass("#C03030");
		case MenuTone::Tier9:
			return panorama_hud::PaletteClass("#E060C0");
		case MenuTone::Tier10:
			return panorama_hud::PaletteClass("#FF6699");
		default:
			return base;
	}
}
