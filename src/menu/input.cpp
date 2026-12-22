#include "manager_internal.h"
#include "lang/translations.h"

#include <in_buttons.h>

#include <algorithm>
#include <utility>

using namespace menu_internal;

namespace
{
	// Clicks a player can send at once, and per second after that.
	constexpr float kClickBurst = 8.0f;
	constexpr float kClickRate = 10.0f;
} // namespace

// Stores a filter's new selection, then tells the owner, who usually rebuilds the menu. An action only tells.
void MenuManager::PickChip(int slot, int chip, int selected)
{
	const MenuHandle handle = m_players[slot].handle;
	MenuDef *def = Find(handle);
	if (!def || chip < 0 || chip >= static_cast<int>(def->chips.size()))
	{
		return;
	}
	if (def->chips[chip].kind != MenuChip::Kind::Action)
	{
		def->chips[chip].selected = selected;
	}
	Call(def->onChip, handle, slot, chip, selected);
	RenderIfShown(slot, handle);
}

void MenuManager::ActivateValueItem(int slot, int itemIndex)
{
	PlayerMenu &pm = m_players[slot];
	const MenuItem *item = FindItem(pm.handle, itemIndex);
	if (!item)
	{
		return;
	}
	if (item->kind == MenuItemKind::Toggle)
	{
		StepValue(slot, itemIndex, 1);
		return;
	}
	// Without options there's no list to open.
	if (item->kind == MenuItemKind::Choice && item->options.empty())
	{
		Render(slot);
		return;
	}
	pm.popup = {Popup::Kind::Value, itemIndex};
	pm.editPage = 0;
	if (item->kind == MenuItemKind::Choice)
	{
		// Open on the page holding the current option.
		pm.editPage = item->value / panorama_hud::kListSlots;
	}
	Render(slot);
}

const MenuItem *MenuManager::EditedItem(int slot) const
{
	const PlayerMenu &pm = m_players[slot];
	if (pm.popup.kind != Popup::Kind::Value)
	{
		return nullptr;
	}
	const MenuItem *item = FindItem(pm.handle, pm.popup.index);
	if (!item || item->disabled || (item->kind != MenuItemKind::Stepper && item->kind != MenuItemKind::Choice))
	{
		return nullptr;
	}
	return item;
}

MenuManager::EndedInput MenuManager::TakeInput(int slot)
{
	PlayerMenu &pm = m_players[slot];
	EndedInput ended {std::exchange(pm.inputMenu, kInvalidMenuHandle), std::move(pm.onInputCancel)};
	pm.onInputCancel = nullptr;
	return ended;
}

void MenuManager::TellInputEnded(int slot, EndedInput ended)
{
	if (ended.menu != kInvalidMenuHandle)
	{
		Call(std::move(ended.onCancel), ended.menu, slot);
	}
}

void MenuManager::StopEdit(int slot)
{
	m_players[slot].popup = {};
	m_players[slot].editPage = 0;
	Render(slot);
}

void MenuManager::AnswerDialog(int slot, bool confirmed)
{
	PlayerMenu &pm = m_players[slot];
	const MenuHandle handle = pm.handle;
	MenuConfirmFn onDone = std::move(pm.dialog.onDone);
	pm.dialog = {};
	Call(std::move(onDone), slot, confirmed);
	RenderIfShown(slot, handle);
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
	const std::string title = edited->title;
	const std::string body = FillTemplate(MENU_Label(slot, "{title} has changes that aren't applied."), {{"title", title}});
	const bool shown = ShowMenuConfirm(slot, MENU_Label(slot, "Discard your edits?").c_str(), body.c_str(), MENU_Label(slot, "Keep editing").c_str(),
									   MENU_Label(slot, "Discard").c_str(), true,
									   [leave](int, bool confirmed)
									   {
										   if (confirmed)
										   {
											   leave();
										   }
									   });
	pm.dialog.leaving = shown;
	return shown;
}

void MenuManager::DropLeaveDialog(int slot)
{
	if (m_players[slot].dialog.leaving)
	{
		m_players[slot].dialog = {};
	}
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
		Render(slot);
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
	// Like a click: this press only stops typing.
	if (pm.inputMenu != kInvalidMenuHandle)
	{
		const MenuHandle handle = pm.handle;
		TellInputEnded(slot, TakeInput(slot));
		RenderIfShown(slot, handle);
		return;
	}
	// Any open popup goes first: a value's, a chip's list, the tabs, the jump letters or a row's details.
	if (pm.popup.kind != Popup::Kind::None)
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
	const bool exitable = def && def->closeButton;
	if (pm.back.empty() && !exitable)
	{
		return false;
	}
	auto leave = [this, slot, exitable]
	{
		if (!GoBack(slot) && exitable)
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
	pm.popup = {};
	pm.editPage = 0;
	if (def->tabs.empty())
	{
		pm.page = tabs[tab].target;
		Render(slot);
		return;
	}
	Call(def->onTab, handle, slot, tabs[tab].target);
	// The plugin usually shows another menu. When it didn't, the list of tabs still closes.
	RenderIfShown(slot, handle);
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
	// A client can send clicks as fast as it likes, and most reach a plugin's callback.
	{
		PlayerMenu &pm = m_players[slot];
		pm.clickTokens = std::min(kClickBurst, pm.clickTokens + std::max(0.0f, curtime - pm.clickAt) * kClickRate);
		pm.clickAt = curtime;
		if (pm.clickTokens < 1.0f)
		{
			return;
		}
		pm.clickTokens -= 1.0f;
	}
	if (click == panorama_hud::Click::Notice)
	{
		Call(m_notices[slot].onMouse1, slot);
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
			AnswerDialog(slot, click == panorama_hud::Click::DialogYes);
		}
		return;
	}

	// A click calls off typing first. On the field that's all it does.
	if (pm.inputMenu != kInvalidMenuHandle)
	{
		const MenuHandle handle = pm.handle;
		const unsigned revision = Find(handle)->revision;
		TellInputEnded(slot, TakeInput(slot));
		Render(slot);
		// The click was for what the window showed before onCancel.
		if (click == panorama_hud::Click::Input || !pm.active || pm.suspended || pm.handle != handle || Find(handle)->revision != revision
			|| pm.dialog.open)
		{
			return;
		}
	}
	ClickMenu(slot, click, index);
}

void MenuManager::ClickMenu(int slot, panorama_hud::Click click, int index)
{
	using panorama_hud::Click;
	PlayerMenu &pm = m_players[slot];
	const MenuDef &shown = *Find(pm.handle);
	switch (click)
	{
		case Click::Close:
			// The window's own X closes the whole display, history included. Back has its own button here.
			pm.popup = {};
			if (shown.closeButton && !GuardLeave(slot, true, [this, slot] { EndDisplay(slot, MenuEndReason::Exit); }))
			{
				EndDisplay(slot, MenuEndReason::Exit);
			}
			break;
		case Click::Back:
			// The header's buttons are only dimmed with nothing to do, their clicks still come.
			if (!HasBack(slot))
			{
				break;
			}
			pm.popup = {};
			if (!GuardLeave(slot, false, [this, slot] { GoBack(slot); }))
			{
				GoBack(slot);
			}
			break;
		case Click::Forward:
			if (!HasForward(slot))
			{
				break;
			}
			pm.popup = {};
			GoForward(slot);
			break;
		case Click::Collapse:
			pm.popup = {};
			pm.collapsed = !pm.collapsed;
			Render(slot);
			break;
		case Click::Refresh:
			// The owner rebuilds the page, usually with Show(..., MenuShow::Replace).
			CallFromWindow(slot, shown.onRefresh);
			break;
		case Click::Scope:
			CallFromWindow(slot, shown.onScope);
			break;
		case Click::Input:
			ClickInput(slot);
			break;
		case Click::InputClear:
			// Only drawn while the field has text.
			if (std::any_of(shown.items.begin(), shown.items.end(),
							[](const MenuItem &item) { return item.kind == MenuItemKind::Input && !item.text.empty(); }))
			{
				CallFromWindow(slot, shown.onInputClear);
			}
			break;
		case Click::PopupClose:
			StopEdit(slot);
			break;
		case Click::Step:
			ClickStep(slot, index);
			break;
		case Click::Chip:
			ClickChip(slot, index);
			break;
		case Click::Jump:
			ClickLetter(slot, index);
			break;
		case Click::ListRow:
			ClickListRow(slot, index);
			break;
		case Click::ListPrev:
		case Click::ListNext:
			if (pm.popup.kind != Popup::Kind::None)
			{
				// Drawing clamps the page.
				pm.editPage = std::max(0, pm.editPage + (click == Click::ListNext ? 1 : -1));
				Render(slot);
			}
			break;
		case Click::Nav:
			ClickNav(slot, index);
			break;
		case Click::Item:
			ClickItem(slot, index);
			break;
		case Click::ItemDec:
			ClickItemStep(slot, index, -1);
			break;
		case Click::ItemInc:
			ClickItemStep(slot, index, 1);
			break;
		case Click::Corner:
			ClickCorner(slot, index);
			break;
		case Click::Action:
			Select(slot, PinnedItem(shown));
			break;
		case Click::Action2:
			Select(slot, SecondaryItem(shown));
			break;
		case Click::Control:
		case Click::ControlTab:
		case Click::Help:
		case Click::HintToggle:
		case Click::Stage:
			// Button ids are client input: these count only on the studio.
			if (PanoramaLayout(shown) == panorama_hud::Layout::Studio)
			{
				ClickStudio(slot, click, index);
			}
			break;
		case Click::PagePrev:
			ClickPager(slot, -1);
			break;
		case Click::PageNext:
			ClickPager(slot, 1);
			break;
		case Click::Column:
			if (index >= 0 && index < static_cast<int>(shown.columns.size()))
			{
				CallFromWindow(slot, shown.onColumn, index);
			}
			break;
		case Click::DialogYes:
		case Click::DialogNo:
		case Click::Notice:
		case Click::None:
			break;
	}
}

void MenuManager::ClickStep(int slot, int button)
{
	const MenuItem *edited = EditedItem(slot);
	if (!edited || edited->kind != MenuItemKind::Stepper || button < 0 || button >= panorama_hud::kStepButtons)
	{
		return;
	}
	const int count = StepCounts(*edited)[button];
	if (count != 0)
	{
		StepValue(slot, m_players[slot].popup.index, count);
	}
}

void MenuManager::ClickInput(int slot)
{
	PlayerMenu &pm = m_players[slot];
	const std::vector<MenuItem> &items = Find(pm.handle)->items;
	const auto field = std::find_if(items.begin(), items.end(), [](const MenuItem &item) { return item.kind == MenuItemKind::Input; });
	if (field != items.end())
	{
		pm.popup = {};
		Select(slot, static_cast<int>(field - items.begin()));
	}
}

void MenuManager::ClickChip(int slot, int index)
{
	PlayerMenu &pm = m_players[slot];
	const MenuDef &shown = *Find(pm.handle);
	// The one after the plugin's is the jump chip, when it's there.
	if (index == static_cast<int>(shown.chips.size()))
	{
		pm.popup = pm.popup.kind == Popup::Kind::Jump ? Popup {} : Popup {Popup::Kind::Jump};
		Render(slot);
		return;
	}
	if (index < 0 || index > static_cast<int>(shown.chips.size()))
	{
		return;
	}
	const MenuChip &chip = shown.chips[index];
	if (chip.kind == MenuChip::Kind::Note)
	{
		return;
	}
	const bool action = chip.kind == MenuChip::Kind::Action;
	if (chip.options.empty())
	{
		pm.popup = {};
		PickChip(slot, index, action || chip.selected > 0 ? 0 : 1);
		return;
	}
	// A second click closes its list.
	const Popup options {Popup::Kind::Chip, index};
	const bool open = pm.popup == options;
	pm.popup = open ? Popup {} : options;
	pm.editPage = open || action || chip.selected < 0 ? 0 : chip.selected / panorama_hud::kListSlots;
	Render(slot);
}

void MenuManager::ClickLetter(int slot, int letter)
{
	PlayerMenu &pm = m_players[slot];
	const MenuDef &shown = *Find(pm.handle);
	const std::vector<IndexRange> letters = JumpLetters(shown, Pages(shown));
	if (pm.popup.kind == Popup::Kind::Jump && letter >= 0 && letter < static_cast<int>(letters.size()))
	{
		pm.popup = {};
		pm.page = PageOf(shown, letters[letter].first);
		Render(slot);
	}
}

void MenuManager::ClickListRow(int slot, int row)
{
	PlayerMenu &pm = m_players[slot];
	if (row < 0)
	{
		return;
	}
	const int option = pm.editPage * panorama_hud::kListSlots + row;
	const int index = pm.popup.index;
	if (pm.popup.kind == Popup::Kind::Tabs)
	{
		PickTab(slot, option);
	}
	else if (pm.popup.kind == Popup::Kind::Chip)
	{
		const MenuDef &shown = *Find(pm.handle);
		if (index < static_cast<int>(shown.chips.size()) && option < static_cast<int>(shown.chips[index].options.size()))
		{
			// Like a dropdown, and a filter's selected option again clears it.
			const MenuChip &chip = shown.chips[index];
			const int selected = chip.kind != MenuChip::Kind::Action && option == chip.selected ? -1 : option;
			pm.popup = {};
			pm.editPage = 0;
			PickChip(slot, index, selected);
		}
	}
	else if (const MenuItem *edited = EditedItem(slot);
			 edited && edited->kind == MenuItemKind::Choice && option < static_cast<int>(edited->options.size()))
	{
		// A pick closes the list, like a dropdown.
		pm.popup = {};
		pm.editPage = 0;
		ChangeValue(slot, index, option);
	}
}

void MenuManager::ClickNav(int slot, int index)
{
	PlayerMenu &pm = m_players[slot];
	if (index < 0 || index >= static_cast<int>(pm.panoramaNav.size()))
	{
		return;
	}
	const int target = pm.panoramaNav[index];
	if (target != kNavMore)
	{
		PickTab(slot, target);
		return;
	}
	// A second click closes the list.
	pm.popup = pm.popup.kind == Popup::Kind::Tabs ? Popup {} : Popup {Popup::Kind::Tabs};
	pm.editPage = 0;
	Render(slot);
}

void MenuManager::ClickItem(int slot, int index)
{
	PlayerMenu &pm = m_players[slot];
	const int item = ClickedItem(slot, index);
	const int option = index >= 0 && index < static_cast<int>(pm.panoramaOptions.size()) ? pm.panoramaOptions[index] : -1;
	if (item < 0)
	{
		return;
	}
	if (option < 0)
	{
		// Select re-renders on a disabled row.
		Select(slot, item);
		return;
	}
	// A segment of a Choice drawn in place: the pick is the click.
	pm.popup = {};
	if (Inert(Find(pm.handle)->items[item]))
	{
		Render(slot);
	}
	else
	{
		ChangeValue(slot, item, option);
	}
}

// A list row's own buttons: a Stepper a step, a Choice the option before or after, without the popup.
void MenuManager::ClickItemStep(int slot, int index, int steps)
{
	PlayerMenu &pm = m_players[slot];
	const int item = ClickedItem(slot, index);
	if (item >= 0 && Find(pm.handle)->items[item].kind != MenuItemKind::Toggle)
	{
		pm.popup = {};
		StepValue(slot, item, steps);
	}
}

void MenuManager::ClickCorner(int slot, int index)
{
	PlayerMenu &pm = m_players[slot];
	const MenuDef &shown = *Find(pm.handle);
	const int item = ClickedItem(slot, index);
	if (item < 0)
	{
		return;
	}
	// The list's is its row's details, a second click closes them.
	if (PanoramaLayout(shown) == panorama_hud::Layout::List)
	{
		if (!shown.items[item].details.empty())
		{
			const Popup details {Popup::Kind::Details, item};
			pm.popup = pm.popup == details ? Popup {} : details;
			pm.editPage = 0;
			Render(slot);
		}
		return;
	}
	if (shown.items[item].corner != MenuCorner::None)
	{
		CallFromWindow(slot, shown.onCorner, item, shown.items[item].id);
	}
}

void MenuManager::ClickPager(int slot, int pages)
{
	PlayerMenu &pm = m_players[slot];
	// Within the current section, the tabs switch sections.
	const std::vector<Page> all = Pages(*Find(pm.handle));
	const int count = static_cast<int>(all.size());
	const int target = pm.page + pages;
	if (pm.page < count && target >= 0 && target < count && all[target].section == all[pm.page].section)
	{
		pm.popup = {};
		pm.page = target;
		Render(slot);
	}
}

void MenuManager::ClickStudio(int slot, panorama_hud::Click click, int index)
{
	PlayerMenu &pm = m_players[slot];
	switch (click)
	{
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
			pm.popup = {};
			if (const MenuItem *control = FindItem(pm.handle, item); control && !Inert(*control))
			{
				ChangeValue(slot, item, option);
			}
			break;
		}
		case panorama_hud::Click::ControlTab:
		{
			std::vector<std::string> tabs;
			StudioControls(*Find(pm.handle), pm.controlTab, tabs);
			if (index >= 0 && index < static_cast<int>(tabs.size()))
			{
				pm.controlTab = tabs[index];
				Render(slot);
			}
			break;
		}
		case panorama_hud::Click::Help:
			pm.helpOpen = !pm.helpOpen;
			Render(slot);
			break;
		case panorama_hud::Click::HintToggle:
			pm.hintOff = !pm.hintOff;
			Render(slot);
			break;
		case panorama_hud::Click::Stage:
			// The cursor goes, so the mouse turns the view. PollButtons brings it back on the next attack press.
			pm.popup = {};
			pm.turning = true;
			pm.buttonsPrimed = false;
			Render(slot);
			break;
		default:
			break;
	}
}
