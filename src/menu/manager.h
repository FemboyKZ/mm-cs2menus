#ifndef _INCLUDE_MENU_MANAGER_H_
#define _INCLUDE_MENU_MANAGER_H_

#include "common.h"
#include "render/panorama_hud.h"
#include "interfaces/cs2menus/ics2menus.h"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

struct MenuPanoramaCfg;

// Backing store for the public ICS2Menus API. Holds menus by handle plus per-player display state,
// renders them as panorama windows, and routes clicks.
class MenuManager
{
public:
	// --- API ---
	// ICS2Menus::ShowFor: a new menu from `spec`, shown at once on the game thread, else on the next frame.
	// `owner` is the Metamod plugin the callbacks point into, 0 for none. Invalid when refused.
	MenuHandle Show(PluginId owner, int slot, const MenuSpec &spec, MenuShow how, float curtime);
	// The menu's contents from `spec`, its viewer keeping their page. False once it's gone.
	bool Update(MenuHandle menu, const MenuSpec &spec);
	void CancelMenu(int slot);
	void SuspendMenu(int slot);
	void ResumeMenu(int slot);
	bool BeginMenuInput(int slot, const char *prompt, const char *hint, MenuInputCancelFn onCancel, PluginId owner = 0);
	// onCancel isn't called.
	void EndMenuInput(int slot);
	bool ShowMenuMessage(int slot, const char *text, MenuTone tone, float seconds);
	bool ShowMenuConfirm(int slot, const char *title, const char *body, const char *cancel, const char *confirm, bool danger, MenuConfirmFn onDone,
						 PluginId owner = 0);
	bool ShowNotice(int slot, const char *title, const char *text, const char *hint, float seconds, MenuNoticeFn onMouse1, PluginId owner = 0);
	// Only a notice shown with this `owner`, kAnyOwner for whoever's.
	static constexpr PluginId kAnyOwner = -1;
	void HideNotice(int slot, PluginId owner = kAnyOwner);
	bool AddMenuHint(int slot, const char *keys, const char *text);
	void ClearMenuHint(int slot);
	void HideMenuHint(int slot);
	bool AddMenuHelp(int slot, const char *keys, const char *text);
	void ClearMenuHelp(int slot);
	void SetMenuMirrored(int slot, bool mirrored);
	bool StepBack(int slot, int steps);
	MenuHandle GetActiveMenu(int slot) const;

	// True if `slot` needs per-frame button polling: a notice with a Mouse1 callback, or a turning studio.
	bool WantsButtonInput(int slot) const;

	// Feed a player's current held-button bitmask (read from the pawn each frame).
	void PollButtons(int slot, uint64_t heldButtons, uint64_t pressedButtons, float curtime);

	// Back or close, like the window's buttons. No-op without an open menu.
	void CommandClose(int slot, float curtime);

	// From panorama_hud::ParseClick.
	void OnPanoramaClick(int slot, panorama_hud::Click click, int index, float curtime);

	// Expire timed-out menus and hide ended windows. Call every GameFrame.
	void Tick(float curtime);

	// Ends the display (Disconnect) and forgets the player. Also on connect, for a display queued while the slot was empty.
	void ResetSlot(int slot);

	// Yield this slot to another plugin's own menus.
	// When busy is set, any open cs2menus menu for the slot is cancelled
	// and further Show calls for it are refused until every owner that set it cleared it or unloaded.
	// The host drives this off its own menu open/close. cs2menus never auto-reopens on clear.
	void SetExternalBusy(PluginId owner, int slot, bool busy);

	// Drop everything without firing callbacks. Call from plugin Unload().
	void Shutdown();

	// Takes an unloaded plugin's menus and notices out of use, without calling or destroying anything of theirs.
	// Main thread. Returns how many of its menus hadn't ended.
	int DropOwnedBy(PluginId owner);

	void Configure(const MenuPanoramaCfg &config);

	// Record the calling thread as the main/game thread. Call once from Load.
	// Lets the API run engine-touching work inline, or defer it to GameFrame off-thread.
	void SetMainThread();

private:
	// The popup beside the window: a Stepper's or Choice's, a chip's options, every tab, the jump letters or a row's details.
	struct Popup
	{
		enum class Kind
		{
			None,
			Value,
			Chip,
			Tabs,
			Jump,
			Details,
		};

		Kind kind = Kind::None;
		int index = -1; // the item, or the chip

		bool operator==(const Popup &) const = default;
	};

	// The spec as Fill leaves it: codes stripped, values in range, class-safe tokens.
	struct MenuDef : MenuSpec
	{
		// The plugin that showed it, and the only slot it's shown on.
		PluginId owner = 0;
		int slot = -1;
		// Per item, into `sections`, -1 for none.
		std::vector<int> itemSections;
		std::vector<std::string> sections;
		// `pinned` and `secondary` as item indexes, -1 for none.
		int pinnedItem = -1;
		int secondaryItem = -1;
		int startItem = -1; // the first selected item, -1 for none
		// Out of every display, freed on the next Tick. Update refuses it.
		bool ended = false;
		unsigned revision = 0;
		// An Update from off the game thread, applied on the next frame.
		std::optional<MenuSpec> pendingUpdate;
	};

	// A menu in a display's history, and where the player was in it.
	struct HistoryEntry
	{
		MenuHandle handle = kInvalidMenuHandle;
		int page = 0;
	};

	struct PlayerMenu
	{
		// The last display queued off the game thread, see Show.
		MenuHandle queued = kInvalidMenuHandle;
		// Counts the slot's connects and disconnects.
		unsigned connection = 0;
		// The click rate limit, see OnPanoramaClick.
		float clickTokens = 0.0f;
		float clickAt = 0.0f;
		bool active = false;
		// Active but hidden and deaf to input, see SuspendMenu.
		bool suspended = false;
		// Panorama shows only the header. Kept while the display moves through its history.
		bool collapsed = false;
		// Studio: the cursor is off so the mouse turns the view, until the next attack press.
		bool turning = false;
		// Studio: the control panel's tab, by section name so it stays across the menus shown.
		std::string controlTab;
		MenuHandle handle = kInvalidMenuHandle;
		int page = 0;
		float expireTime = 0.0f; // absolute MenuNow time, 0 = no expire
		uint64_t prevButtons = 0;
		bool buttonsPrimed = false;
		// The plugins whose own menus have this slot's screen, see SetExternalBusy.
		std::vector<PluginId> busyOwners;
		// Which of Tabs each tab row button is, kNavMore for "+N".
		std::vector<int> panoramaNav;
		// Panorama columns, showcase and studio: the item in each tile or button slot, -1 for none. For a Choice drawn in
		// place, panoramaOptions has the option the slot stands for.
		std::vector<int> panoramaSlots;
		std::vector<int> panoramaOptions;
		// Studio: the same for the control panel's slots.
		std::vector<int> controlSlots;
		std::vector<int> controlOptions;
		Popup popup;
		// Waiting for chat with the menu up, see BeginMenuInput. Only while inputMenu is still the one shown.
		MenuHandle inputMenu = kInvalidMenuHandle;
		std::string inputPrompt;
		std::string inputHint;
		MenuInputCancelFn onInputCancel;
		// onInputCancel's plugin, 0 for unknown.
		PluginId inputOwner = 0;
		// The message line, see ShowMenuMessage. Gone at messageUntil.
		std::string message;
		MenuTone messageTone = MenuTone::Default;
		float messageUntil = 0.0f;
		// The studio's hint pill, keys and text per part, see AddMenuHint. Hidden: no pill at all, see HideMenuHint.
		std::vector<std::pair<std::string, std::string>> hint;
		bool hintHidden = false;
		// The studio's key list, keys and text per row, see AddMenuHelp, and whether the player has it open.
		std::vector<std::pair<std::string, std::string>> help;
		bool helpOpen = false;
		// The player switched the hint pill off in the key list, until they leave.
		bool hintOff = false;
		// The studio's box and control panel swapped, see SetMenuMirrored.
		bool mirrored = false;

		struct Dialog
		{
			bool open = false;
			std::string title;
			std::string body;
			std::string cancel;
			std::string confirm;
			bool danger = false;
			MenuConfirmFn onDone;
			// onDone's plugin, 0 for unknown.
			PluginId owner = 0;
			// GuardLeave's, about the menu it was asked over: gone once the player is at another place in the history.
			bool leaving = false;
		};

		Dialog dialog;
		// The list popup's page: a Choice's options, a chip's, every tab or a row's details.
		int editPage = 0;
		// Menus behind and ahead of the current one, like a browser's history. Back retraces the player's own path.
		std::vector<HistoryEntry> back;
		std::vector<HistoryEntry> forward;
		// The menu whose onSelect is running after the pick closed it (no keepOpen), so a Push from there still stacks it.
		HistoryEntry selecting;
	};

	// See ICS2Menus::ShowNotice.
	struct Notice
	{
		bool shown = false;
		std::string title;
		std::string text;
		std::string hint;
		float until = 0.0f; // absolute MenuNow time, 0 = until hidden
		MenuNoticeFn onMouse1;
		int drawn = -1; // seconds left as drawn
		PluginId owner = 0;
	};

	// Told once the change that ended it is done: onCancel may show menus.
	struct EndedInput
	{
		MenuHandle menu = kInvalidMenuHandle;
		MenuInputCancelFn onCancel;
	};

	EndedInput TakeInput(int slot);
	void TellInputEnded(int slot, EndedInput ended);

	// False when the slot has no window for it.
	bool RenderNotice(int slot);

	MenuDef *Find(MenuHandle menu);
	const MenuDef *Find(MenuHandle menu) const;

	// Resolve a menu + item index to the item, or nullptr if the menu is gone or the index is out of range.
	MenuItem *FindItem(MenuHandle menu, int item);
	const MenuItem *FindItem(MenuHandle menu, int item) const;

	bool OnMainThread() const;

	// Assumes m_mutex held, runs on main, schedules off m_curtime.
	bool ShowLocked(MenuHandle menu, int slot, MenuShow how, float duration);
	bool DisplayLocked(MenuHandle menu, int slot, float duration);

	// Close slot's display and fire its MenuEnd. The callbacks may show or cancel menus meanwhile.
	void EndDisplay(int slot, MenuEndReason reason);
	// What a display holds besides its menus, so the slot's next one doesn't open with it. Returns the typing it ended.
	EndedInput ClearDisplayState(int slot);

	// Runs a plugin's callback. False when there is none or callbacks are nested too deep.
	// All by value: the callback may free the menu they come from.
	template<typename... P, typename... A>
	bool Call(std::function<void(P...)> callback, A... args);
	// Closes the popup and calls one of the window's callbacks with the menu, the slot and `args`.
	template<typename... P, typename... A>
	void CallFromWindow(int slot, const std::function<void(P...)> &callback, A... args);

	// Run a selection: invoke onSelect, then close + fire End(Selected)
	// unless keepOpen, else re-render.
	void Select(int slot, int itemIndex);

	static int ClampValue(const MenuItem &item, int value);
	std::string ValueText(int slot, const MenuItem &item) const;
	// Stores a player's change and fires onChange. Re-renders even when the value didn't move.
	void ChangeValue(int slot, int itemIndex, int value);
	// A Stepper moves by steps * step (clamped), a Choice by steps options (wrapping), a Toggle flips.
	void StepValue(int slot, int itemIndex, int steps);
	// A Stepper's button steps, 0 for no button. Big steps only for a wide enough range.
	static std::array<int, panorama_hud::kStepButtons> StepCounts(const MenuItem &item);
	// Flips a Toggle, starts editing a Stepper or Choice.
	void ActivateValueItem(int slot, int itemIndex);
	// The item behind a Value popup, or nullptr once it's gone, disabled or not a Stepper/Choice.
	const MenuItem *EditedItem(int slot) const;
	void PickChip(int slot, int chip, int selected);
	// Close or Back with unsaved changes: asks first and calls `leave` on Discard. False when nothing is edited.
	bool GuardLeave(int slot, bool wholeDisplay, std::function<void()> leave);
	void DropLeaveDialog(int slot);
	void StopEdit(int slot);
	void AnswerDialog(int slot, bool confirmed);

	// Swap the slot's displayed menu to `handle` without firing end callbacks.
	// Used for history navigation. `restore` puts the player back where they were, else the menu's start item.
	void SwitchMenu(int slot, MenuHandle handle, const HistoryEntry *restore = nullptr);

	bool PushLocked(MenuHandle menu, int slot, float duration);
	bool ReplaceLocked(MenuHandle menu, int slot, float duration);
	// Where `after` has page `page` of `before`:
	// the page starting with its first item in its section, else the same page in the same section. -1 when neither.
	int PageLike(const MenuDef &before, const MenuDef &after, int page) const;

	// Where the player is in the displayed menu.
	HistoryEntry Here(int slot) const;
	// Every menu behind and ahead of it, which the slot's history then forgets.
	std::vector<MenuHandle> TakeHistory(int slot);
	bool InHistory(int slot, MenuHandle menu) const;

	// Step through the history. False when there is nothing that way.
	bool GoBack(int slot);
	bool GoForward(int slot);
	bool HasBack(int slot) const;
	bool HasForward(int slot) const;

	// Ends the forward history, as opening something new does in a browser.
	void DropForward(int slot);
	// Ends the ones the slot no longer has on screen or in its history.
	void EndMenus(int slot, const std::vector<MenuHandle> &menus, MenuEndReason reason);

	void Render(int slot);
	// After a callback, which may have shown another menu.
	void RenderIfShown(int slot, MenuHandle menu);

	// OnPanoramaClick's, once the click is known to be for the menu.
	void ClickMenu(int slot, panorama_hud::Click click, int index);
	void ClickStep(int slot, int button);
	void ClickInput(int slot);
	void ClickChip(int slot, int index);
	void ClickLetter(int slot, int letter);
	void ClickListRow(int slot, int row);
	void ClickNav(int slot, int index);
	void ClickItem(int slot, int index);
	void ClickItemStep(int slot, int index, int steps);
	void ClickCorner(int slot, int index);
	void ClickPager(int slot, int pages);
	// The buttons only the studio has.
	void ClickStudio(int slot, panorama_hud::Click click, int index);

	// The item behind row, tile or button `index` of the page as last drawn, -1 for none.
	int ClickedItem(int slot, int index) const;

	// A new page starts at every section.
	struct Page
	{
		int first = 0;
		int end = 0; // one past the last item
		int section = -1;
	};

	std::vector<Page> Pages(const MenuDef &def) const;
	int PageOf(const MenuDef &def, int item) const;
	// -1 for none, and for an empty id.
	static int IndexOf(const MenuDef &def, const std::string &id);

	struct IndexRange
	{
		int first = 0;
		std::string label;
	};

	// The first letters of the items, at most `most`, the smallest neighbors sharing one. Empty when not in letter order.
	std::vector<IndexRange> Groups(const MenuDef &def, int most) const;
	// A list or grid in letter order without sections or tabs, longer than a page:
	// the letters the jump chip offers, at most kJumpSlots, the smallest neighbors sharing one. Empty for any other menu.
	// Empty too when the plugin's chips leave no room for the jump chip.
	std::vector<IndexRange> JumpLetters(const MenuDef &def, const std::vector<Page> &pages) const;
	// A Choice the showcase and the studio draw in place, as that many segments. 0 for any other item.
	static int Segments(const MenuItem &item);
	// An option's own text, and the second line it carries after a line break.
	static std::string OptionLabel(const std::string &option);
	static std::string OptionSub(const std::string &option);

	// The tab row: the plugin's own tabs, else one per section.
	// A sorted menu without sections has none, the jump chip goes to a letter.
	// `target` is the plugin's tab index, or the page a section's tab opens.
	struct TabEntry
	{
		std::string label;
		bool selected = false;
		bool marked = false;
		bool pinned = false;
		int target = 0;
	};

	std::vector<TabEntry> Tabs(int slot, const MenuDef &def, const std::vector<Page> &pages, int page) const;
	void PickTab(int slot, int tab);

	void DrawHeader(int slot, const MenuDef &def, panorama_hud::View &view) const;
	void DrawInput(int slot, const MenuDef &def, panorama_hud::View &view) const;
	static void DrawInfo(const MenuInfo &info, panorama_hud::View &view);
	void DrawPinned(const MenuDef &def, panorama_hud::View &view) const;
	void DrawControls(int slot, const MenuDef &def, panorama_hud::View &view);
	void DrawHints(int slot, panorama_hud::View &view) const;
	void DrawItems(int slot, const MenuDef &def, const Page &page, panorama_hud::View &view);
	panorama_hud::View::Row ItemRow(int slot, const MenuDef &def, const MenuItem &item) const;
	void DrawHeads(const MenuDef &def, const Page &page, panorama_hud::View &view) const;
	static void DrawChips(const MenuDef &def, panorama_hud::View &view);
	static void DrawPager(const std::vector<Page> &pages, int page, panorama_hud::View &view);
	void DrawTabs(int slot, const std::vector<TabEntry> &tabs, panorama_hud::View &view);
	static void DrawStepper(const MenuItem &item, panorama_hud::View::StepPopup &step);
	// Closes a popup that has nothing left to show, or it would take the next close press unseen.
	// `letter` is the page's among `letters`.
	void DrawPopup(int slot, const MenuDef &def, const std::vector<TabEntry> &tabs, const std::vector<IndexRange> &letters, int letter,
				   panorama_hud::View &view);
	// The layout the menu asks for when the addon has it, else the list.
	panorama_hud::Layout PanoramaLayout(const MenuDef &def) const;
	// The item a showcase draws under its buttons instead of on its page, -1 for none.
	int PinnedItem(const MenuDef &def) const;
	// The item drawn beside it, -1 for none.
	int SecondaryItem(const MenuDef &def) const;
	// Drawn off the pages: the pinned and secondary items, a studio's controls, the input field.
	bool OffPage(const MenuDef &def, int item) const;
	// Whether a showcase or studio section has image tiles among its buttons, an item with an image. Its pages hold fewer.
	static bool StudioImages(const MenuDef &def, int section);
	// The control items on the panel's `tab`, or its first tab when the menu has no such section. `tabs` gets every section in order.
	static std::vector<int> StudioControls(const MenuDef &def, const std::string &tab, std::vector<std::string> &tabs);
	// The item behind the `index`th row of `page`, skipping those off the pages. -1 past the end.
	int PageItem(const MenuDef &def, const Page &page, int index) const;
	// The biggest size every section fits one page of, at least the menu's own.
	MenuTileSize TileSize(const MenuDef &def) const;
	// Runs `change` on a menu's paging while its viewer keeps their page's first item.
	void Repage(MenuHandle menu, MenuDef &def, const std::function<void()> &change);
	// Shown after an item's text: a value item's value, else its subtext. Nothing for a readout, its subtext leads.
	std::string SuffixText(int slot, const MenuItem &item) const;
	// A readout as "subtext: text".
	static std::string LineText(const MenuItem &item);
	// Never picked: disabled, or a readout.
	static bool Inert(const MenuItem &item);

	// An open dialog, typing or popup first, then Back, or exit at the root.
	void NavClose(int slot);
	// Back or exit, asking first with unsaved changes. False with nowhere to go.
	bool LeaveMenu(int slot);

	// A menu from a spec. Main thread or the lock held.
	MenuHandle NewMenu(PluginId owner, int slot, const MenuSpec &spec);
	// Everything `spec` says, over what `def` held.
	void Fill(MenuDef &def, const MenuSpec &spec);
	// Text without color codes, telling the owner's log once that it had some. `lines` keeps line breaks.
	std::string Plain(const MenuDef &def, const std::string &text, bool lines = false);
	// A menu no display holds any more.
	// False while a display still holds it.
	bool FreeMenu(MenuHandle menu);
	// A tone's palette class, `base` for Default.
	std::string ToneColor(MenuTone tone, const std::string &base) const;

	// Tells a player the server lacks the addon, with its link. At most every kAddonWarnSeconds.
	void WarnNoAddon(int slot);
	static constexpr float kAddonWarnSeconds = 30.0f;

	std::unordered_map<MenuHandle, MenuDef> m_menus;
	MenuHandle m_nextHandle = 1;
	PlayerMenu m_players[MAXPLAYERS];
	Notice m_notices[MAXPLAYERS];
	float m_addonWarned[MAXPLAYERS] = {};
	// Owners told their text had color codes.
	std::vector<PluginId> m_colorWarned;
	// Ended menus to free, see Tick.
	std::vector<MenuHandle> m_dead;

	// Guards all of the above. Recursive: a callback fired while held may re-enter the API.
	mutable std::recursive_mutex m_mutex;

	// The game thread (render/callbacks must run here). Set by SetMainThread in Load.
	std::thread::id m_mainThread;

	// Queued by off-thread callers, drained on main at the top of Tick (lock held).
	std::vector<std::function<void()>> m_pending;

	std::string m_fontClass;
	bool m_sounds = false;
	// The addon's workshop page, given to players when the server lacks it. Empty without a workshop id.
	std::string m_addonUrl;
	std::string m_titleClass;
	std::string m_itemClass;
	std::string m_disabledClass;
	// Guards against unbounded reentrancy when a consumer callback re-enters API.
	int m_callbackDepth = 0;
	// Latest MenuNow time, refreshed by Tick/PollButtons/Show so scheduling doesn't need it threaded through every call.
	float m_curtime = 0.0f;
};

extern MenuManager g_MenuManager;

#endif // _INCLUDE_MENU_MANAGER_H_
