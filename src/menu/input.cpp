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
	PlayerMenu &pm = m_players[slot];
	const MenuHandle handle = pm.handle;
	MenuDef *def = Find(handle);
	if (!def || chip < 0 || chip >= static_cast<int>(def->chips.size()))
	{
		return;
	}
	if (def->chips[chip].kind != MenuChip::Kind::Action)
	{
		def->chips[chip].selected = selected;
	}
	const auto onChip = def->onChip;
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
	DepthGuard guard(m_callbackDepth);
	if (ended.menu != kInvalidMenuHandle && ended.onCancel && guard.enter())
	{
		ended.onCancel(ended.menu, slot);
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
	const MenuHandle handle = pm.handle;
	return ShowMenuConfirm(slot, MENU_Label(slot, "Discard your edits?").c_str(), body.c_str(), MENU_Label(slot, "Keep editing").c_str(),
						   MENU_Label(slot, "Discard").c_str(), true,
						   [this, handle, leave](int s, bool confirmed)
						   {
							   if (confirmed && m_players[s].active && m_players[s].handle == handle)
							   {
								   leave();
							   }
						   });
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
	// Like a click: this press only stops typing.
	if (pm.inputMenu != kInvalidMenuHandle)
	{
		const MenuHandle handle = pm.handle;
		TellInputEnded(slot, TakeInput(slot));
		if (pm.active && pm.handle == handle)
		{
			RenderPanorama(slot);
		}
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
		RenderPanorama(slot);
		return;
	}
	const auto onTab = def->onTab;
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
			AnswerDialog(slot, click == panorama_hud::Click::DialogYes);
		}
		return;
	}

	// A click calls off typing first. On the field that's all it does.
	if (pm.inputMenu != kInvalidMenuHandle)
	{
		TellInputEnded(slot, TakeInput(slot));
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

	// Button ids are client input: studio clicks count only on the studio.
	const bool studio = PanoramaLayout(*Find(pm.handle)) == panorama_hud::Layout::Studio;
	switch (click)
	{
		case panorama_hud::Click::Close:
		{
			// The window's own X closes the whole display, history included. Back has its own button here.
			pm.popup = {};
			const MenuDef *shown = Find(pm.handle);
			if (shown && shown->closeButton && !GuardLeave(slot, true, [this, slot] { EndDisplay(slot, MenuEndReason::Exit); }))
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
			pm.popup = {};
			if (!GuardLeave(slot, false, [this, slot] { GoBack(slot); }))
			{
				GoBack(slot);
			}
			break;
		case panorama_hud::Click::Forward:
			if (!HasForward(slot))
			{
				break;
			}
			pm.popup = {};
			GoForward(slot);
			break;
		case panorama_hud::Click::Collapse:
			pm.popup = {};
			pm.collapsed = !pm.collapsed;
			Render(slot);
			break;
		case panorama_hud::Click::Refresh:
		{
			// The owner rebuilds the page, usually with Show(..., MenuShow::Replace).
			const MenuHandle handle = pm.handle;
			const MenuDef *shown = Find(handle);
			const auto onRefresh = shown ? shown->onRefresh : nullptr;
			DepthGuard guard(m_callbackDepth);
			if (onRefresh && guard.enter())
			{
				const bool hadPopup = pm.popup.kind != Popup::Kind::None;
				pm.popup = {};
				onRefresh(handle, slot);
				if (hadPopup && pm.active && pm.handle == handle)
				{
					RedrawPanorama(slot);
				}
			}
			break;
		}
		case panorama_hud::Click::PopupClose:
			StopEdit(slot);
			break;
		case panorama_hud::Click::Step:
		{
			const MenuItem *edited = EditedItem(slot);
			if (edited && edited->kind == MenuItemKind::Stepper && index >= 0 && index < panorama_hud::kStepButtons)
			{
				const int count = StepCounts(*edited)[index];
				if (count != 0)
				{
					StepValue(slot, pm.popup.index, count);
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
										   [](const MenuItem &item) { return item.kind == MenuItemKind::Input && !item.text.empty(); });
			const auto onClear = shown.onInputClear;
			DepthGuard guard(m_callbackDepth);
			if (drawn && onClear && guard.enter())
			{
				const bool hadPopup = pm.popup.kind != Popup::Kind::None;
				pm.popup = {};
				onClear(handle, slot);
				if (hadPopup && pm.active && pm.handle == handle)
				{
					RedrawPanorama(slot);
				}
			}
			break;
		}
		case panorama_hud::Click::Scope:
		{
			const MenuHandle handle = pm.handle;
			const auto onScope = Find(handle)->onScope;
			DepthGuard guard(m_callbackDepth);
			if (onScope && guard.enter())
			{
				const bool hadPopup = pm.popup.kind != Popup::Kind::None;
				pm.popup = {};
				onScope(handle, slot);
				if (hadPopup && pm.active && pm.handle == handle)
				{
					RedrawPanorama(slot);
				}
			}
			break;
		}
		case panorama_hud::Click::Input:
		{
			const MenuDef &shown = *Find(pm.handle);
			for (int i = 0; i < static_cast<int>(shown.items.size()); i++)
			{
				if (shown.items[i].kind == MenuItemKind::Input)
				{
					pm.popup = {};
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
				pm.popup = pm.popup.kind == Popup::Kind::Jump ? Popup {} : Popup {Popup::Kind::Jump};
				RenderPanorama(slot);
				break;
			}
			if (index < 0 || index >= static_cast<int>(shown.chips.size()))
			{
				break;
			}
			const MenuChip &chip = shown.chips[index];
			if (chip.kind == MenuChip::Kind::Note)
			{
				break;
			}
			if (chip.options.empty())
			{
				pm.popup = {};
				PickChip(slot, index, chip.kind == MenuChip::Kind::Action ? 0 : chip.selected > 0 ? 0 : 1);
				break;
			}
			// A second click closes its list.
			const Popup options {Popup::Kind::Chip, index};
			const bool open = pm.popup == options;
			pm.popup = open ? Popup {} : options;
			pm.editPage = open || chip.kind == MenuChip::Kind::Action || chip.selected < 0 ? 0 : chip.selected / panorama_hud::kListSlots;
			RenderPanorama(slot);
			break;
		}
		case panorama_hud::Click::Jump:
		{
			const MenuDef &shown = *Find(pm.handle);
			const std::vector<IndexRange> letters = JumpLetters(shown, Pages(shown));
			if (pm.popup.kind == Popup::Kind::Jump && index >= 0 && index < static_cast<int>(letters.size()))
			{
				pm.popup = {};
				pm.page = PageOf(shown, letters[index].first);
				RenderPanorama(slot);
			}
			break;
		}
		case panorama_hud::Click::ListRow:
		{
			if (pm.popup.kind == Popup::Kind::Tabs)
			{
				PickTab(slot, pm.editPage * panorama_hud::kListSlots + index);
				break;
			}
			if (const int chip = pm.popup.kind == Popup::Kind::Chip ? pm.popup.index : -1; chip >= 0)
			{
				const MenuDef &shown = *Find(pm.handle);
				const int option = pm.editPage * panorama_hud::kListSlots + index;
				if (chip < static_cast<int>(shown.chips.size()) && index >= 0 && option < static_cast<int>(shown.chips[chip].options.size()))
				{
					// Like a dropdown, and a filter's selected option again clears it.
					const int selected = shown.chips[chip].kind != MenuChip::Kind::Action && option == shown.chips[chip].selected ? -1 : option;
					pm.popup = {};
					pm.editPage = 0;
					PickChip(slot, chip, selected);
				}
				break;
			}
			const MenuItem *edited = EditedItem(slot);
			const int option = pm.editPage * panorama_hud::kListSlots + index;
			if (edited && edited->kind == MenuItemKind::Choice && index >= 0 && option < static_cast<int>(edited->options.size()))
			{
				// A pick closes the list, like a dropdown.
				const int itemIndex = pm.popup.index;
				pm.popup = {};
				pm.editPage = 0;
				ChangeValue(slot, itemIndex, option);
			}
			break;
		}
		case panorama_hud::Click::ListPrev:
		case panorama_hud::Click::ListNext:
			if (EditedItem(slot) || (pm.popup.kind != Popup::Kind::None && pm.popup.kind != Popup::Kind::Value))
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
				pm.popup = pm.popup.kind == Popup::Kind::Tabs ? Popup {} : Popup {Popup::Kind::Tabs};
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
				pm.popup = {};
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
			if (item >= 0 && shown.items[item].kind != MenuItemKind::Toggle)
			{
				pm.popup = {};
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
					const Popup details {Popup::Kind::Details, item};
					pm.popup = pm.popup == details ? Popup {} : details;
					pm.editPage = 0;
					RenderPanorama(slot);
				}
				break;
			}
			const auto onCorner = Find(handle)->onCorner;
			DepthGuard guard(m_callbackDepth);
			if (item >= 0 && Find(handle)->items[item].corner != MenuCorner::None && onCorner && guard.enter())
			{
				const std::string id = Find(handle)->items[item].id;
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
			if (!studio || index < 0 || index >= static_cast<int>(pm.controlSlots.size()))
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
		case panorama_hud::Click::Help:
			if (studio)
			{
				pm.helpOpen = !pm.helpOpen;
				RenderPanorama(slot);
			}
			break;
		case panorama_hud::Click::HintToggle:
			if (studio)
			{
				pm.hintOff = !pm.hintOff;
				RenderPanorama(slot);
			}
			break;
		case panorama_hud::Click::ControlTab:
		{
			std::vector<std::string> tabs;
			StudioControls(*Find(pm.handle), pm.controlTab, tabs);
			if (studio && index < static_cast<int>(tabs.size()))
			{
				pm.controlTab = tabs[index];
				RenderPanorama(slot);
			}
			break;
		}
		case panorama_hud::Click::Stage:
			if (!studio)
			{
				break;
			}
			// The cursor goes, so the mouse turns the view. PollButtons brings it back on the next attack press.
			pm.popup = {};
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
			const auto onColumn = shown.onColumn;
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
