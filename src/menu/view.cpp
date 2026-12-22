#include "manager_internal.h"
#include "lang/translations.h"

#include <algorithm>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdio>

using namespace menu_internal;

namespace
{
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

	// How tall the showcase's and the studio's buttons get, three columns to a line. As panorama_hud's FlowOf wraps them.
	struct LineStack
	{
		int above = 0; // the lines before the last one
		int last = 0;
		int used = 0; // columns of the last one

		void Add(int width, int height)
		{
			if (used + width > 3)
			{
				above += last;
				last = 0;
				used = 0;
			}
			used += width;
			last = std::max(last, height);
		}
	};
} // namespace

int MenuManager::PinnedItem(const MenuDef &def) const
{
	const panorama_hud::Layout layout = PanoramaLayout(def);
	const bool showcase = layout == panorama_hud::Layout::Showcase || layout == panorama_hud::Layout::Studio;
	return showcase && def.pinnedItem >= 0 ? def.pinnedItem : -1;
}

int MenuManager::SecondaryItem(const MenuDef &def) const
{
	return def.secondaryItem >= 0 && def.secondaryItem != def.pinnedItem && PinnedItem(def) >= 0 ? def.secondaryItem : -1;
}

bool MenuManager::StudioImages(const MenuDef &def, int section)
{
	for (size_t i = 0; i < def.items.size(); i++)
	{
		if (!def.items[i].control && def.itemSections[i] == section && !def.items[i].image.empty())
		{
			return true;
		}
	}
	return false;
}

std::vector<int> MenuManager::StudioControls(const MenuDef &def, const std::string &tab, std::vector<std::string> &tabs)
{
	auto sectionOf = [&def](int item) { return def.itemSections[item] >= 0 ? def.sections[def.itemSections[item]] : std::string(); };
	tabs.clear();
	for (int i = 0; i < static_cast<int>(def.items.size()); i++)
	{
		if (def.items[i].control && std::find(tabs.begin(), tabs.end(), sectionOf(i)) == tabs.end())
		{
			tabs.push_back(sectionOf(i));
		}
	}
	const std::string shown = tabs.empty() || std::find(tabs.begin(), tabs.end(), tab) != tabs.end() ? tab : tabs.front();
	std::vector<int> items;
	for (int i = 0; i < static_cast<int>(def.items.size()); i++)
	{
		if (def.items[i].control && sectionOf(i) == shown)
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
		run = def.itemSections[i] == section ? run + 1 : 1;
		section = def.itemSections[i];
		longest = std::max(longest, run);
	}
	const MenuTileSize own = def.tiles;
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
	LineStack lines;
	const int room = layout == panorama_hud::Layout::Studio ? panorama_hud::kStudioHeight : panorama_hud::kShowcaseHeight;
	for (int i = 0; i < count; i++)
	{
		if (OffPage(def, i))
		{
			continue;
		}
		const int section = def.itemSections[i];
		// A tab with image tiles holds fewer than one of buttons.
		if (buttons && (pages.empty() || pages.back().section != section))
		{
			size = StudioImages(def, section) ? panorama_hud::kStudioImageSlots : panorama_hud::kShowcasePage;
		}
		const MenuItem &item = def.items[i];
		const int segments = Segments(item);
		const int cost = buttons ? std::max(1, segments) : 1;
		const bool heading = item.kind == MenuItemKind::Heading;
		const int width = heading || segments > 0 ? 3 : item.span;
		const int height = heading                              ? panorama_hud::kHeadingLine
						   : segments > 0 || item.image.empty() ? panorama_hud::kButtonLine
																: panorama_hud::kImageLine;
		LineStack with = lines;
		with.Add(width, height);
		const bool full = rows >= size || (buttons && (slots + cost > panorama_hud::kShowcaseSlots || with.above + with.last > room));
		if (pages.empty() || (!columns && (full || pages.back().section != section)))
		{
			pages.push_back({i, i, section});
			rows = 0;
			slots = 0;
			lines = {};
		}
		lines.Add(width, height);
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

std::string MenuManager::SuffixText(int slot, const MenuItem &item) const
{
	if (item.kind == MenuItemKind::Readout || item.kind == MenuItemKind::Heading)
	{
		return std::string();
	}
	return IsValue(item.kind) ? ValueText(slot, item) : item.sub;
}

std::string MenuManager::LineText(const MenuItem &item)
{
	return item.kind == MenuItemKind::Readout && !item.sub.empty() ? item.sub + ": " + item.text : item.text;
}

std::string MenuManager::ValueText(int slot, const MenuItem &item) const
{
	switch (item.kind)
	{
		case MenuItemKind::Toggle:
			return MENU_Label(slot, item.value ? "On" : "Off");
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
	panorama_hud::Notice view {notice.title, std::string(), notice.text, notice.hint, m_fontClass};
	notice.drawn = notice.until > 0.0f ? static_cast<int>(std::ceil(notice.until - m_curtime)) : -1;
	if (notice.drawn >= 0)
	{
		char time[16];
		snprintf(time, sizeof(time), "%d:%02d", notice.drawn / 60, notice.drawn % 60);
		view.time = time;
	}
	return panorama_hud::Available(panorama_hud::Layout::Notice) && panorama_hud::ShowNotice(slot, view);
}

void MenuManager::RenderIfShown(int slot, MenuHandle menu)
{
	if (m_players[slot].handle == menu)
	{
		Render(slot);
	}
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
		|| pages.size() < 2 || def.chips.size() >= static_cast<size_t>(panorama_hud::kChipSlots))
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
			const std::string format = MENU_Label(slot, "Page {n}");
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

void MenuManager::Render(int slot)
{
	PlayerMenu &pm = m_players[slot];
	const MenuDef *def = Find(pm.handle);
	// Changes to a suspended menu show once it resumes.
	if (!pm.active || pm.suspended || !def)
	{
		return;
	}

	const std::vector<Page> pages = Pages(*def);
	// A live item removal can leave the page past the end.
	pm.page = std::clamp(pm.page, 0, static_cast<int>(pages.size()) - 1);
	const Page &page = pages[pm.page];
	const std::vector<TabEntry> tabs = Tabs(slot, *def, pages, pm.page);
	const std::vector<IndexRange> letters = JumpLetters(*def, pages);
	int letter = 0;
	while (letter + 1 < static_cast<int>(letters.size()) && letters[letter + 1].first <= page.first)
	{
		letter++;
	}

	panorama_hud::View view;
	DrawHeader(slot, *def, view);
	DrawInput(slot, *def, view);
	const bool buttons = view.layout == panorama_hud::Layout::Showcase || view.layout == panorama_hud::Layout::Studio;
	if (buttons && !def->info.title.empty())
	{
		DrawInfo(def->info, view);
	}
	DrawPinned(*def, view);
	pm.controlSlots.clear();
	pm.controlOptions.clear();
	if (view.layout == panorama_hud::Layout::Studio)
	{
		DrawControls(slot, *def, view);
		DrawHints(slot, view);
	}
	DrawItems(slot, *def, page, view);
	DrawHeads(*def, page, view);
	DrawChips(*def, view);
	// A long sorted list gets the jump chip after the plugin's, showing the page's letter.
	if (!letters.empty())
	{
		panorama_hud::View::Chip jump;
		jump.label = MENU_Label(slot, "Jump to");
		jump.value = letters[letter].label;
		jump.menu = true;
		view.chips.push_back(std::move(jump));
	}
	DrawPager(pages, pm.page, view);
	DrawTabs(slot, tabs, view);
	DrawPopup(slot, *def, tabs, letters, letter, view);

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

void MenuManager::DrawHeader(int slot, const MenuDef &def, panorama_hud::View &view) const
{
	const PlayerMenu &pm = m_players[slot];
	view.layout = PanoramaLayout(def);
	view.tiles = TileSize(def);
	view.collapsed = pm.collapsed;
	view.turning = pm.turning && view.layout == panorama_hud::Layout::Studio;
	if (pm.messageUntil > 0.0f)
	{
		view.message = pm.message;
		view.messageTone = pm.messageTone;
	}
	if (def.edited)
	{
		view.edited = MENU_Label(slot, "Edited");
	}
	view.scope = def.scope;
	view.scopeTeams = def.scopeTeams;
	view.scopeButton = static_cast<bool>(def.onScope);
	if (pm.dialog.open)
	{
		view.dialog = {true, pm.dialog.title, pm.dialog.body, pm.dialog.cancel, pm.dialog.confirm, pm.dialog.danger};
	}
	view.image = def.image;
	view.fontClass = m_fontClass;
	view.sounds = m_sounds;
	view.title = def.title;
	view.titleColor = m_titleClass;
	view.navColor = m_itemClass;
	view.closeButton = def.closeButton;
	view.backButton = HasBack(slot);
	view.forwardButton = HasForward(slot);
	view.refreshButton = static_cast<bool>(def.onRefresh);
}

void MenuManager::DrawInput(int slot, const MenuDef &def, panorama_hud::View &view) const
{
	const PlayerMenu &pm = m_players[slot];
	// The first Input item is the field, typing shows it even without one.
	const auto field = std::find_if(def.items.begin(), def.items.end(), [](const MenuItem &item) { return item.kind == MenuItemKind::Input; });
	const bool typing = pm.inputMenu == pm.handle;
	if (field == def.items.end() && !typing)
	{
		return;
	}
	view.input.shown = true;
	view.input.overlay = field == def.items.end();
	view.input.typing = typing;
	if (typing)
	{
		view.input.text = pm.inputPrompt;
		view.input.hint = pm.inputHint;
		return;
	}
	view.input.placeholder = field->text.empty();
	view.input.text = field->text.empty() ? field->sub : field->text;
	view.input.hint = field->text.empty() ? std::string() : field->sub;
	view.input.clear = !field->text.empty() && static_cast<bool>(def.onInputClear);
}

void MenuManager::DrawInfo(const MenuInfo &info, panorama_hud::View &view)
{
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

void MenuManager::DrawPinned(const MenuDef &def, panorama_hud::View &view) const
{
	if (const int pinned = PinnedItem(def); pinned >= 0)
	{
		const MenuItem &item = def.items[pinned];
		view.action = item.text;
		view.actionColor = item.disabled ? m_disabledClass : m_itemClass;
		view.actionDisabled = item.disabled;
	}
	if (const int secondary = SecondaryItem(def); secondary >= 0)
	{
		view.action2 = def.items[secondary].text;
		view.action2Disabled = def.items[secondary].disabled;
	}
}

void MenuManager::DrawControls(int slot, const MenuDef &def, panorama_hud::View &view)
{
	PlayerMenu &pm = m_players[slot];
	std::vector<std::string> tabs;
	const std::vector<int> controls = StudioControls(def, pm.controlTab, tabs);
	for (int i : controls)
	{
		const MenuItem &item = def.items[i];
		// A Choice drawn in place takes a slot per option. Without room for them all it's one button that opens the list.
		const int left = panorama_hud::kStudioControls - static_cast<int>(view.controls.size());
		const int segments = Segments(item) <= left ? Segments(item) : 0;
		for (int option = 0; option < std::max(segments, 1) && left > 0; option++)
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
				control.label = item.text;
				control.disabled = control.readout ? item.disabled : Inert(item);
				control.highlight = item.highlight;
				control.span = control.heading ? 3 : item.span;
				if (control.readout)
				{
					control.sub = item.sub;
				}
				else if (IsValue(item.kind))
				{
					control.control = item.kind;
					control.on = item.kind == MenuItemKind::Toggle && item.value != 0;
					control.sub = ValueText(slot, item);
				}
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
	view.mirrored = pm.mirrored;
}

void MenuManager::DrawHints(int slot, panorama_hud::View &view) const
{
	const PlayerMenu &pm = m_players[slot];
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
		p.text = text;
		parts.push_back(std::move(p));
	};
	// The pill: how to stop while turning, else the plugin's parts or how to start, or none when the plugin or the player hid it.
	if (!pm.hintOff)
	{
		if (view.turning)
		{
			part(view.hint, "LMB", MENU_Label(slot, "Stop turning"));
		}
		else if (pm.hint.empty() && !pm.hintHidden)
		{
			part(view.hint, "LMB", MENU_Label(slot, "Turn the view"));
		}
		else
		{
			for (const auto &[keys, text] : pm.hint)
			{
				part(view.hint, keys, text);
			}
		}
	}
	for (const auto &[keys, text] : pm.help)
	{
		part(view.help, keys, text);
	}
	view.helpOpen = pm.helpOpen;
	view.helpTitle = MENU_Label(slot, "Keys");
	view.hintToggle = MENU_Label(slot, pm.hintOff ? "Show key hints" : "Hide key hints");
}

panorama_hud::View::Row MenuManager::ItemRow(int slot, const MenuDef &def, const MenuItem &item) const
{
	const std::string &base = Inert(item) ? m_disabledClass : m_itemClass;
	panorama_hud::View::Row row;
	row.text = LineText(item);
	row.color = ToneColor(item.tone, base);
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
	row.value = SuffixText(slot, item);
	if (IsValue(item.kind))
	{
		row.control = item.kind;
		row.on = item.kind == MenuItemKind::Toggle && item.value != 0;
	}
	if (!def.columns.empty())
	{
		row.details = !item.details.empty();
		for (const MenuCell &cell : item.cells)
		{
			const int tier = cell.tone >= MenuTone::Tier1 && cell.tone <= MenuTone::Tier10
								 ? static_cast<int>(cell.tone) - static_cast<int>(MenuTone::Tier1) + 1
								 : 0;
			row.cells.push_back({cell.text, ToneColor(cell.tone, base), tier, cell.tone != MenuTone::Default});
		}
	}
	return row;
}

void MenuManager::DrawItems(int slot, const MenuDef &def, const Page &page, panorama_hud::View &view)
{
	PlayerMenu &pm = m_players[slot];
	const bool columns = view.layout == panorama_hud::Layout::Columns;
	const bool buttons = view.layout == panorama_hud::Layout::Showcase || view.layout == panorama_hud::Layout::Studio;
	// Each section's column, in the order its first item is drawn: one with only an input field gets none.
	std::vector<int> columnOf(def.sections.size(), -1);
	int columnCount = 0;
	int columnUsed[panorama_hud::kColumns] = {};
	pm.panoramaSlots.assign(columns ? panorama_hud::kColumnSlots : 0, -1);
	pm.panoramaOptions.clear();
	for (int i = page.first; i < page.end; i++)
	{
		if (OffPage(def, i))
		{
			continue;
		}
		const MenuItem &item = def.items[i];
		// A Choice drawn in place: a button per option, the picked one lit.
		if (const int segments = buttons ? Segments(item) : 0; segments > 0)
		{
			for (int option = 0; option < segments; option++)
			{
				panorama_hud::View::Row row;
				row.text = OptionLabel(item.options[option]);
				row.color = ToneColor(item.tone, item.disabled ? m_disabledClass : m_itemClass);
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
		panorama_hud::View::Row row = ItemRow(slot, def, item);
		if ((columns || buttons) && item.kind == MenuItemKind::Heading)
		{
			row.heading = true;
			row.color = ToneColor(item.tone, m_itemClass);
		}
		if (columns)
		{
			row.half = item.span < 2 && !row.heading;
			const int section = def.itemSections[i];
			if (section >= 0 && columnOf[section] < 0)
			{
				columnOf[section] = columnCount++;
			}
			const int column = section >= 0 ? columnOf[section] : 0;
			if (column < panorama_hud::kColumns)
			{
				if (static_cast<int>(view.columns.size()) <= column)
				{
					view.columns.resize(column + 1);
				}
				if (section >= 0)
				{
					view.columns[column].label = def.sections[section];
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
			row.span = row.heading ? 3 : item.span;
			if (row.heading)
			{
				row.image.clear();
			}
			// Its label over its value, where the other layouts list "label: value".
			if (item.kind == MenuItemKind::Readout)
			{
				row.readout = true;
				row.disabled = item.disabled;
				row.text = item.text;
				row.color = ToneColor(item.tone, m_itemClass);
				row.value = item.sub;
			}
			pm.panoramaSlots.push_back(i);
			pm.panoramaOptions.push_back(-1);
		}
		view.rows.push_back(std::move(row));
	}
	if (view.rows.empty() && !def.emptyTitle.empty())
	{
		view.emptyTitle = def.emptyTitle;
		view.emptyText = def.emptyText;
		view.emptyLoading = def.emptyLoading;
	}
}

void MenuManager::DrawHeads(const MenuDef &def, const Page &page, panorama_hud::View &view) const
{
	if (view.layout != panorama_hud::Layout::List || def.columns.empty())
	{
		return;
	}
	view.details = std::any_of(def.items.begin(), def.items.end(), [](const MenuItem &item) { return !item.details.empty(); });
	// The columns are the whole menu's: a section without cells shows no headings over its rows.
	// By section, not page, so a page of rows without cells in a sorted list keeps the headings and their sort arrows.
	bool cells = false;
	for (size_t i = 0; i < def.items.size() && !cells; i++)
	{
		cells = def.itemSections[i] == page.section && !def.items[i].cells.empty();
	}
	if (!cells)
	{
		return;
	}
	for (const MenuColumn &column : def.columns)
	{
		view.heads.push_back({column.label, column.cells, column.sort});
	}
	view.headButtons = static_cast<bool>(def.onColumn);
}

void MenuManager::DrawChips(const MenuDef &def, panorama_hud::View &view)
{
	for (const MenuChip &chip : def.chips)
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
}

void MenuManager::DrawPager(const std::vector<Page> &pages, int page, panorama_hud::View &view)
{
	// The current section's pages.
	const int section = pages[page].section;
	int first = page;
	while (first > 0 && pages[first - 1].section == section)
	{
		first--;
	}
	int end = page + 1;
	while (end < static_cast<int>(pages.size()) && pages[end].section == section)
	{
		end++;
	}
	if (end - first > 1)
	{
		view.page = std::to_string(page - first + 1) + "/" + std::to_string(end - first);
		view.prev = page > first;
		view.next = page + 1 < end;
	}
}

void MenuManager::DrawTabs(int slot, const std::vector<TabEntry> &tabs, panorama_hud::View &view)
{
	PlayerMenu &pm = m_players[slot];
	pm.panoramaNav.clear();
	std::vector<panorama_hud::View::Nav> navs;
	for (const TabEntry &tab : tabs)
	{
		navs.push_back({tab.label, tab.selected, tab.marked, tab.pinned});
	}
	// The ones the row has no room for go behind "+N".
	const std::vector<int> fits = panorama_hud::FitTabs(view.layout, navs, view.chips, !view.page.empty());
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
		view.nav.push_back(navs[fits[k]]);
		pm.panoramaNav.push_back(fits[k]);
		if (hidden > 0 && k == moreAfter)
		{
			addMore();
		}
	}
}

void MenuManager::DrawStepper(const MenuItem &item, panorama_hud::View::StepPopup &step)
{
	step.open = true;
	step.title = item.text;
	step.readout = std::to_string(item.value);
	const auto counts = StepCounts(item);
	for (int b = 0; b < panorama_hud::kStepButtons; b++)
	{
		if (counts[b] == 0)
		{
			continue;
		}
		panorama_hud::View::StepButton &button = step.buttons[b];
		button.label = (counts[b] > 0 ? "+" : "") + std::to_string(static_cast<long long>(counts[b]) * item.step);
		button.enabled = counts[b] < 0 ? item.value > item.min : item.value < item.max;
	}
}

void MenuManager::DrawPopup(int slot, const MenuDef &def, const std::vector<TabEntry> &tabs, const std::vector<IndexRange> &letters, int letter,
							panorama_hud::View &view)
{
	PlayerMenu &pm = m_players[slot];
	using ListRow = panorama_hud::View::ListRow;
	// The list popup open on a page of `count` rows, `rowOf` making each.
	auto fillList = [&](const std::string &title, size_t count, auto rowOf)
	{
		view.list.open = true;
		view.list.title = title;
		const int rows = static_cast<int>(count);
		const int pages = std::max(1, (rows + panorama_hud::kListSlots - 1) / panorama_hud::kListSlots);
		pm.editPage = std::max(0, std::min(pm.editPage, pages - 1));
		const int first = pm.editPage * panorama_hud::kListSlots;
		for (int i = first; i < std::min(first + panorama_hud::kListSlots, rows); i++)
		{
			view.list.rows.push_back(rowOf(i));
		}
		if (pages > 1)
		{
			view.list.page = std::to_string(pm.editPage + 1) + "/" + std::to_string(pages);
			view.list.prev = pm.editPage > 0;
			view.list.next = pm.editPage + 1 < pages;
		}
	};
	auto lineRow = [](const std::string &line)
	{
		ListRow row;
		row.label = OptionLabel(line);
		row.sub = OptionSub(line);
		return row;
	};

	const int index = pm.popup.index;
	switch (pm.popup.kind)
	{
		case Popup::Kind::None:
			return;
		case Popup::Kind::Value:
			if (const MenuItem *edited = EditedItem(slot))
			{
				if (edited->kind == MenuItemKind::Stepper)
				{
					DrawStepper(*edited, view.step);
					return;
				}
				fillList(edited->text, edited->options.size(),
						 [&](int i)
						 {
							 ListRow row = lineRow(edited->options[i]);
							 row.selected = i == edited->value;
							 return row;
						 });
				return;
			}
			break;
		case Popup::Kind::Chip:
			if (index < static_cast<int>(def.chips.size()) && !def.chips[index].options.empty())
			{
				const MenuChip &chip = def.chips[index];
				fillList(chip.label, chip.options.size(),
						 [&](int i)
						 {
							 ListRow row = lineRow(chip.options[i]);
							 row.selected = chip.kind != MenuChip::Kind::Action && i == chip.selected;
							 row.tone = i < static_cast<int>(chip.tones.size()) ? chip.tones[i] : MenuTone::Default;
							 row.image = i < static_cast<int>(chip.images.size()) ? chip.images[i] : std::string();
							 return row;
						 });
				return;
			}
			break;
		case Popup::Kind::Tabs:
			// Every tab, a pick there as good as a click on the tab.
			if (view.navMore >= 0)
			{
				fillList(view.title, tabs.size(),
						 [&tabs](int i)
						 {
							 ListRow row;
							 row.label = tabs[i].label;
							 row.selected = tabs[i].selected;
							 row.marked = tabs[i].marked;
							 return row;
						 });
				return;
			}
			break;
		case Popup::Kind::Jump:
			if (!letters.empty())
			{
				view.jump.open = true;
				view.jump.title = MENU_Label(slot, "Jump to");
				view.jump.selected = letter;
				for (const IndexRange &range : letters)
				{
					view.jump.letters.push_back(range.label);
				}
				return;
			}
			break;
		case Popup::Kind::Details:
			if (index < static_cast<int>(def.items.size()) && !def.items[index].details.empty())
			{
				const std::vector<std::string> &lines = def.items[index].details;
				fillList(def.items[index].text, lines.size(), [&](int i) { return lineRow(lines[i]); });
				return;
			}
			break;
	}
	pm.popup = {};
	pm.editPage = 0;
}

std::string MenuManager::ToneColor(MenuTone tone, const std::string &base) const
{
	if (tone == MenuTone::Muted)
	{
		return m_disabledClass;
	}
	const char *color = panorama_hud::ToneColorClass(tone);
	return color ? color : base;
}
