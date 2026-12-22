#ifndef _INCLUDE_MENU_PANORAMA_HUD_H_
#define _INCLUDE_MENU_PANORAMA_HUD_H_

#include "interfaces/cs2menus/ics2menus.h"

#include <cstdint>
#include <string>
#include <vector>

class CCheckTransmitInfo;

// Menus in our workshop addon's windows (workshop/panorama/layout/custom_game/cs2menus/),
// one custom_hud_layout per player and layout, hidden from everyone but its owner. At most one shown.
// Menus go in the global state since the per-player states follow whoever a client watches.
namespace panorama_hud
{
	// Own file and id prefix each, since the client matches ids by name across every custom HUD layout.
	enum class Layout
	{
		List,     // menu.xml, "cm_": a row per item, with cells under column headings when the menu has them
		Grid,     // grid.xml, "cg_"
		Showcase, // showcase.xml, "cx_"
		Studio,   // studio.xml, "cs_": the showcase's buttons at the right edge, the rest of the screen a 3D preview
		Columns,  // columns.xml, "cl_": a column per section, each scrolling on its own
		Notice,   // notice.xml, "cn_". Last, see kMenuLayouts.
		Count,
	};

	// Fixed by the layouts.
	// The game interns at most 1024 panel ids and dialog variable names per layout.
	constexpr int kItemSlots = 18;
	// Grid tiles (6 x 4 at the smallest size).
	constexpr int kGridSlots = 24;
	constexpr int kTabSlots = 10;

	// The grid's cg_tiles gets no class, "size-m", "size-l" or "size-xl".
	int TileSlots(MenuTileSize size);
	// Showcase and studio buttons. A page holds 3 x 6 items: the slots past those are for the ones that
	// take more than one, a Choice drawn as a segment per option.
	constexpr int kShowcaseSlots = 24;
	constexpr int kShowcasePage = 18;
	// The most options a Choice is drawn in place with, a row of segments. More open the list popup.
	constexpr int kSegments = 5;
	// Studio control panel buttons (3 x 6), and its tabs, one per section of the control items.
	constexpr int kStudioControls = 18;
	constexpr int kStudioControlTabs = 4;
	// Columns, and tiles in each. A tile's slot is column * kColumnRows + its place in the column.
	constexpr int kColumns = 4;
	constexpr int kColumnRows = 16;
	constexpr int kColumnSlots = kColumns * kColumnRows;
	// The cells in a list row and the column headings over them.
	constexpr int kRowCells = 12;
	constexpr int kRowHeads = 6;
	// The info card's label and value pairs, and its bar's bands.
	constexpr int kInfoRows = 10;
	constexpr int kInfoBands = 5;
	// The studio's hint pill: parts, and key caps in each.
	constexpr int kHintParts = 5;
	constexpr int kHintKeys = 4;
	// The studio's key list: rows, and key caps in each.
	constexpr int kHelpRows = 9;
	constexpr int kHelpKeys = 3;
	// Chips at the tab row's end, under the tabs in the studio.
	constexpr int kChipSlots = 6;
	// Showcase and studio pages of image tiles (3 x 4), out of the buttons.
	constexpr int kStudioImageSlots = 12;
	// The heights of their lines in buttons.css, margins included, and what a page of them has on the screen, in pixels.
	constexpr int kButtonLine = 64;
	constexpr int kImageLine = 134;
	constexpr int kHeadingLine = 26;
	constexpr int kShowcaseHeight = 640;
	constexpr int kStudioHeight = 576;
	// Popups are shared by every row, so their ids don't grow with rows.
	constexpr int kListSlots = 16;
	constexpr int kStepButtons = 4;
	constexpr int kJumpSlots = 36; // the jump popup's letters

	// CCSUsrMsg_CustomHudClicked's id.
	int ClickMessageId();

	// Text is plain, colors are palette classes, see PaletteClass.
	struct View
	{
		struct Cell
		{
			std::string text;
			std::string color;
			int tier = 0;       // 1-10: the tier scale's own color in place of `color`
			bool toned = false; // drawn on a pill, as its tone isn't the row's
		};

		struct Row
		{
			std::string text;
			std::string color;
			std::vector<Cell> cells; // list with columns: at most kRowCells
			bool details = false;    // list with columns: the button at the row's end
			std::string value;       // right-aligned, in the text's color
			bool disabled = false;
			MenuItemKind control = MenuItemKind::Button;
			bool on = false;       // Toggle
			std::string image;     // an image tile's picture, like "ak47". Not in the list.
			std::string imageTint; // a tint-<token> class on the image
			// Image tiles' badges: a rar-<rarity> class, the tag label with a tag-<token> class, team dots, a lock and the
			// corner button. A showcase or studio button without an image takes the tag and the rarity only.
			std::string rarity;
			std::string tag;
			std::string tagStyle; // a class-safe token, "" for the plain look
			int teams = 0;        // bit 1 T, bit 2 CT
			bool locked = false;
			MenuCorner corner = MenuCorner::None;
			// Showcase and studio buttons: a readout shows `value` as a small label over its text and isn't pressed,
			// a highlight takes the accent, a span is how many of the three columns it takes.
			bool readout = false;
			bool highlight = false;
			int span = 1;
			// One option of a Choice drawn in place: how many options it has and which this is. 0 for any other button.
			int segCount = 0;
			int segIndex = 0;
			// A label over what follows: a row of its own among buttons, a sub-heading in a column.
			bool heading = false;
			// Columns: the tile's slot, -1 when its column is full, and half a row wide.
			int slot = -1;
			bool half = false;
		};

		struct Nav
		{
			std::string label;
			bool selected = false;
			bool marked = false; // a dot on the tab
			bool pinned = false; // kept in the row by FitTabs
		};

		// Columns: one's heading and how many items are in it.
		struct Column
		{
			std::string label;
			int count = 0;
		};

		struct Chip
		{
			std::string label;
			std::string value; // the selected option beside the label, a note's text
			bool on = false;
			bool menu = false; // has options, a caret after it
			bool note = false; // says something, takes no click
		};

		struct StepButton
		{
			std::string label; // like "-5", empty hides the button
			bool enabled = false;
		};

		// Beside the menu, at most one open.
		struct StepPopup
		{
			bool open = false;
			std::string title;
			std::string readout;
			StepButton buttons[kStepButtons];
		};

		struct ListRow
		{
			std::string label;
			std::string sub;                   // a second line
			bool selected = false;             // the current option
			bool marked = false;               // a dot before it
			MenuTone tone = MenuTone::Default; // only Ok, Warn and Bad show
			std::string image;                 // an icon before the text
		};

		struct ListPopup
		{
			bool open = false;
			std::string title;
			std::vector<ListRow> rows; // at most kListSlots
			std::string page;          // like "2/3", empty hides the page arrows
			bool prev = false;
			bool next = false;
		};

		Layout layout = Layout::List;
		std::string title;
		std::string titleColor;
		std::string navColor;
		bool closeButton = true;
		// History buttons left of the close button. Dimmed when unavailable.
		bool backButton = false;
		bool forwardButton = false;
		bool refreshButton = false;
		// Everything but the header hidden, from the collapse button left of close.
		bool collapsed = false;
		std::vector<Row> rows; // at most ItemSlots(layout): list rows or grid tiles
		MenuTileSize tiles = MenuTileSize::Small;
		std::vector<Nav> nav; // at most NavSlots(layout): the tab row, empty hides it
		// The tab the ones without room hide behind, like "+3": its place among `nav`, -1 for none.
		int navMore = -1;
		std::vector<Chip> chips; // at most kChipSlots, empty hides the row

		// The list's and the grid's letter grid, from the jump chip.
		struct Jump
		{
			bool open = false;
			std::string title;
			std::vector<std::string> letters; // at most kJumpSlots
			int selected = -1;                // the page's
		} jump;

		// List with columns: the first is over the rows' text, each one after it over `cells` of their cells.
		struct Head
		{
			std::string label;
			int cells = 0;
			int sort = 0; // an arrow: 1 up, -1 down
		};

		std::vector<Head> heads; // at most kRowHeads
		bool headButtons = false;
		// Some row of the menu has details, so every row keeps the button's place.
		bool details = false;
		std::vector<Column> columns; // columns only, at most kColumns

		// The input field: a menu's Input item, or a prompt while waiting for chat.
		struct Input
		{
			bool shown = false;
			bool typing = false;
			bool overlay = false;     // no Input item, laid over the first row while typing
			bool placeholder = false; // nothing typed, the text is the item's subtext
			bool clear = false;       // the clear button at its end
			std::string text;
			std::string hint; // at the end: a range while typing, a result count after
		};

		Input input;
		// At the screen's bottom, empty hides it. Only Ok, Warn and Bad show.
		std::string message;
		MenuTone messageTone = MenuTone::Default;
		// In the item area when there are no rows, an empty title hides it. Loading pulses.
		std::string emptyTitle;
		std::string emptyText;
		bool emptyLoading = false;
		// The header's marker for unsaved changes, empty hides it.
		std::string edited;

		// Showcase and studio: the card for what's being edited. Percentages are whole, 0 to 100.
		struct Info
		{
			bool shown = false;
			std::string title;
			std::string subtitle;
			std::string subtitleRarity; // a rarity token or empty
			bool meter = false;
			int mark = 0;    // where the marker sits
			int rangeLo = 0; // dimmed outside these
			int rangeHi = 100;
			std::vector<int> bands; // each band's width, at most kInfoBands, empty for one plain bar
			std::string meterLabel;
			std::string meterValue;

			struct Row
			{
				std::string label;
				std::string value;
				bool wide = false; // takes the whole line
			};

			std::vector<Row> rows; // at most kInfoRows
		};

		Info info;

		// Studio: the hint pill, key caps and what they do. No keys is a caption.
		struct HintPart
		{
			std::vector<std::string> keys; // at most kHintKeys
			std::string text;
		};

		std::vector<HintPart> hint; // at most kHintParts, none hides the pill
		// Studio: the key list behind the "?" button at the control tabs' end, rows as the hint's parts, at most
		// kHelpRows. Open, it takes the info card's place under `helpTitle`, `hintToggle` labels the pill's switch under it.
		std::vector<HintPart> help;
		bool helpOpen = false;
		std::string helpTitle;
		std::string hintToggle;
		// Studio: the box at the left edge, the control panel at the right.
		bool mirrored = false;
		// The header's scope chip, empty hides it. Teams bit 1 T, bit 2 CT, a button when it takes clicks.
		std::string scope;
		int scopeTeams = 0;
		bool scopeButton = false;

		struct Dialog
		{
			bool open = false;
			std::string title;
			std::string body;
			std::string cancel;
			std::string confirm;
			bool danger = false;
		};

		Dialog dialog;
		// The page arrows, an empty page hides them.
		std::string page;
		bool prev = false;
		bool next = false;
		std::string fontClass; // from fonts.css, empty for the layout default
		// Large beside the menu box like the popups, which hide it while open. Showcase draws it inside. Grid image names.
		std::string image;
		// Showcase and studio: the pinned item's button under the buttons, empty text hides it.
		std::string action;
		std::string actionColor;
		bool actionDisabled = false;
		// The secondary item's small button before it, empty text hides it.
		std::string action2;
		bool action2Disabled = false;
		// Studio: the cursor off so the mouse turns the view, from a click on the preview.
		bool turning = false;

		// Studio: the control panel's buttons, at most kStudioControls. None hides it.
		struct ControlButton
		{
			std::string label;
			bool disabled = false;
			// As Row's.
			std::string sub;
			MenuItemKind control = MenuItemKind::Button;
			bool on = false;
			bool readout = false;
			bool highlight = false;
			int span = 1;
			int segCount = 0;
			int segIndex = 0;
			bool heading = false;
		};

		std::vector<ControlButton> controls;
		// At most kStudioControlTabs. A lone tab shows when it has a name.
		std::vector<Nav> controlTabs;
		bool sounds = true;
		StepPopup step;
		ListPopup list;
	};

	enum class Click
	{
		None,
		Close,
		Back,
		Forward,
		Refresh,
		Collapse,
		Action,     // the showcase's pinned item
		Action2,    // the secondary item beside it
		Stage,      // the studio's preview, anywhere off the box
		Control,    // index = studio control panel button
		ControlTab, // index = studio control panel tab
		Help,       // the studio's key list button
		HintToggle, // the hint pill's switch in the key list
		Nav,        // index = tab
		Item,       // index = row or tile on the page
		ItemDec,    // index = list row, the button before its value
		ItemInc,    // the one after it
		Corner,     // index = tile on the page, its corner button; in the list the row's details button
		Chip,       // index = filter chip
		Input,      // the input field
		InputClear, // its clear button
		Scope,      // the header's scope chip
		DialogYes,  // the confirm dialog's confirm button
		DialogNo,   // its cancel button, or anywhere off it
		PopupClose, // either popup's close button
		Step,       // index = step button
		ListRow,    // index = list popup row
		ListPrev,
		ListNext,
		PagePrev, // the page arrows
		PageNext,
		Notice,
		Column, // index = list column heading
		Jump,   // index = jump popup letter
	};

	// Plain text, an empty line is left out.
	struct Notice
	{
		std::string title;
		std::string time; // at the title's end
		std::string text;
		std::string hint;
		std::string fontClass;
	};

	int ItemSlots(Layout layout);
	int NavSlots(Layout layout);
	// The tabs the row has room for beside the chips, in order, selected and pinned ones kept; the rest go behind "+N".
	// `paged`: the page arrows are at the row's end.
	std::vector<int> FitTabs(Layout layout, const std::vector<View::Nav> &tabs, const std::vector<View::Chip> &chips, bool paged);

	// The palette class nearest a "#RRGGBB" or "#RRGGBBAA" color.
	std::string PaletteClass(const std::string &hex);
	// A tone's palette class, nullptr for Default and Muted.
	const char *ToneColorClass(MenuTone tone);

	// How wide a text runs, in characters: 2 for the wide ones (CJK, fullwidth), 0 for what takes no room.
	// The server can't measure text, this is what its guesses at what fits go by.
	int TextCells(const std::string &text);

	// No-op once the schema resolves.
	bool Init();
	// The custom HUD layout schema resolved, menus can be drawn once the addon is mounted.
	bool Ready();
	// Ready and the layout mounted.
	bool Available(Layout layout = Layout::List);
	// A map is up, so windows can be spawned.
	bool HasWorld();

	// Also enables cursor mode and hides the player's other layout. False without a usable window.
	bool Show(int slot, const View &view);
	// Gives movement back. No-op if not shown.
	void Hide(int slot);
	bool IsShown(int slot);

	bool IsNoticeShown(int slot);
	// Never enables cursor mode. False without a usable window.
	bool ShowNotice(int slot, const Notice &notice);
	void HideNotice(int slot);

	bool DecodeClick(const void *buf, uint32_t size, uint32_t &layoutHandle, std::string &buttonId);
	// None for a click on anyone else's window.
	Click ParseClick(int slot, uint32_t layoutHandle, const char *buttonId, int &index);

	void OnCheckTransmit(CCheckTransmitInfo **infos, int count);

	// Multi-line status for the diagnostic command: signatures, layout, clicks and every live window.
	std::string Describe();

	void OnClientDisconnect(int slot);
	// The entities die with the map, only their handles are dropped.
	void OnLevelShutdown();
	// Removes windows a previous load left behind. Call on a late load.
	void RemoveOrphans();
	void Shutdown();
} // namespace panorama_hud

#endif // _INCLUDE_MENU_PANORAMA_HUD_H_
