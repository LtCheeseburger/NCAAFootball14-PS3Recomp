// Our own entries in the game's menus. Translated by tools/menu_script.py, added by game/menus.cpp. How it works: docs/menus.md.
// Everything here runs after the classes of the menu file are there. Names of ours are in _global.recomp, or start with __recomp.
// The game's player does not tell capitals from small letters in a name: recomp.popup = ... also replaces recomp.Popup.

_global.recomp = {};

// A question or an order to our program (menus.cpp, command()). The answer is a text.
recomp.Ask = function (what, a, b) { return ncaa.Global.Game.GetMiscAdapter().GameTelemetryEventLongString("recomp", what, a, b); };

recomp.Popup = function (name, title, text)
{
    var popup = new ncaa.logic.struct.PopupInfo(ncaa.Global.Game.GetPopupManager(), name);
    popup.SetTitle(title);
    popup.SetMessage(text);
    return popup;
};

recomp.OnPress = function (action) { return cafe.utility.Delegate.Create(recomp, action); };

// ---- a screen of EA's with a script of ours. The screen asks for its script when it starts. One that we open has a mark, and gets ours.

recomp.Open = function (screen, mark)
{
    var base = ncaa.art.dynamo.screen.BaseScreen.prototype;
    if (!base.__recompInit) {
        base.__recompInit = base.BaseInit;
        base.BaseInit = function (framework, info)
        {
            var given = info.GetInitParams();
            if (given.Recomp == "board") this.MakeLogicModifier = recomp.MakeBoard;
            if (given.Recomp == "settings") this.MakeLogicModifier = recomp.MakeSettings;
            this.__recompInit(framework, info);
            if (given.Recomp == "about" || given.ExtraInfo.Recomp == "about") {
                var text = this.mParams.VisualModifiers[0];
                text.__recompInit = text.Init;
                text.Init = recomp.AboutInit;
            }
        };
    }
    ncaa.Global.Game.GetMetaScreenManager().GoToScreenByEnum(screen, {Recomp: mark}, ncaa.logic.enum.HistoryPolicy.ADD);
};

// ---- Quit

recomp.AskExit = function (event)
{
    var popup = recomp.Popup("RecompExit", "Quit", "Close the game and go back to Windows?");
    popup.AddButton("Quit", recomp.OnPress(recomp.Exit));
    popup.AddButton("Cancel");
    popup.Open();
};
recomp.Exit = function () { recomp.Ask("exit", "", ""); };

// ---- Mods: EA's recruiting board, with our mods as its rows. The program keeps the list (menus.cpp) and answers for a row. The last row
// is the program's own part, with a lock: it cannot be switched or moved.
// A dynasty's board is left alone.

recomp.Mod = function (i, what) { return recomp.Ask("mod", "" + i, what); };

recomp.ShowMods = function (event)
{
    recomp.Ask("mods", "", "");
    recomp.Open(ncaa.common.enum.adapterenums.FrontEnd.FrontEndScreen_FRONTENDSCREEN_RECRUITINGBOARD, "board");
};

recomp.MakeBoard = function (screenEnum)
{
    var logic = new ncaa.logic.screen.BaseLogicModifier();
    logic.InitAsync = recomp.BoardInit;
    logic.HandleInput = recomp.BoardInput;
    logic.OnSetupPrimaryItem = recomp.BoardRow;
    logic.OnSetupDataPrimaryItem = recomp.BoardNothing;
    logic.OnCleanupPrimaryItem = recomp.BoardNothing;
    logic.GetScreenName = recomp.BoardName;
    logic.RowChanged = recomp.BoardRowChanged;
    return logic;
};
recomp.BoardNothing = function () { };
// The panel on the right: EA's large text, made smaller, as it holds more words here.
recomp.AboutInit = function (given)
{
    this.__recompInit(given);
    this.txtDesc.SetExtraInfo({fontSize: 30, forceCaps: false, fontColor: ncaa.art.dynamo.style.Color.WHITE, hAlign: ncaa.art.dynamo.style.Font.HALIGN_CENTER,
        fontFace: ncaa.art.dynamo.style.Font.BLACK, resize: widget.part.Text.Resize.MULTILINE});
    recomp.about = this;
    recomp.BoardAbout(recomp.board.rows.GetCurrentIndex());
};
recomp.BoardName = function () { return "Mods"; };

// A list for one of the board's three parts. kind: the number by which the picture knows how a row of that part looks.
recomp.BoardList = function (art, kind)
{
    var list = new ncaa.logic.provider.DataProvider();
    list.Init();
    list.SetTemplateItem(art.HandleArtEvent(ncaa.common.enum.ArtEvent.TEMPLATE_ITEM, kind));
    return list;
};
recomp.BoardItem = function (text, key, more)
{
    var item = new widget.struct.WidgetData();
    item.display = text;
    item.key = key;
    if (more) item.ExtraInfo = more;
    return item;
};

recomp.BoardInit = function (finished, given)
{
    var art = this.GetNcaaArt();
    recomp.board = this;
    this.moving = false;
    this.asked = false;
    this.rows = art.GetSecondaryDataDisplay();
    this.mods = recomp.BoardList(art, 1);
    var i = 0;
    var name = recomp.Mod(0, "name");
    while (name != "") {
        this.mods.AddItem(recomp.BoardItem(name, i));
        i++;
        name = recomp.Mod(i, "name");
    }
    this.kinds = recomp.BoardList(art, 0);
    this.kinds.AddItem(recomp.BoardItem("All Mods (" + i + ")", 0));
    this.cards = recomp.BoardList(art, 2);
    this.cards.AddItem(recomp.BoardItem("About", ncaa.common.enum.adapterenums.FrontEnd.FrontEndScreen_FRONTENDPANEL_NODATA,
        {Recomp: "about", Message: recomp.Mod(0, "about")}));
    art.HandleArtEvent(ncaa.common.enum.ArtEvent.UPDATE_TITLE, "Mods Turned On");
    art.HandleArtEvent(ncaa.common.enum.ArtEvent.UPDATE_TEAM, ncaa.Global.Game.GetDynastyAdapter().Global_GetActiveTeamID());
    recomp.BoardCount();
    this.rows.AddOnChangeCallback(cafe.utility.Delegate.Create(this, this.RowChanged));
    art.GetPrimaryDataDisplay().SetDataProvider(this.kinds);
    this.rows.SetDataProvider(this.mods);
    art.GetTertiaryDataDisplay().SetDataProvider(this.cards);
    this.focus = new cafe.focus.FocusManager();
    this.focus.AddFocusable(this.rows);
    this.focus.FocusFirst();
    recomp.BoardHints();
};
recomp.BoardCount = function () { recomp.board.GetNcaaArt().HandleArtEvent(ncaa.common.enum.ArtEvent.UPDATE_DESC, recomp.Ask("mods-on", "", ""), true); };

recomp.BoardLocked = function () { return recomp.Mod(recomp.board.rows.GetCurrentIndex(), "locked") == "1"; };
// Rows with a lock come last, so the second row tells whether there are two to put in order.
recomp.BoardOrder = function () { return recomp.Mod(1, "locked") == "0" && !recomp.BoardLocked(); };
recomp.BoardHints = function ()
{
    var codes = ncaa.common.enum.Input;
    if (recomp.board.moving) recomp.board.SetHints([new ion.struct.HintData("Finish Re-Order", codes.CODE_PRIMARY_ACTION)]);
    else if (recomp.BoardLocked()) recomp.board.SetHints([new ion.struct.HintData("Back", codes.CODE_BACK_SCREEN)]);
    else if (!recomp.BoardOrder()) recomp.board.SetHints([new ion.struct.HintData("On / Off", codes.CODE_PRIMARY_ACTION), new ion.struct.HintData("Back", codes.CODE_BACK_SCREEN)]);
    else recomp.board.SetHints([new ion.struct.HintData("On / Off", codes.CODE_PRIMARY_ACTION), new ion.struct.HintData("Re-Order", codes.CODE_SENARY_ACTION),
        new ion.struct.HintData("Back", codes.CODE_BACK_SCREEN)]);
};

// The texts of a row. row: EA's clip for a recruit. Its icon is the box with or without a check mark.
recomp.BoardRow = function (row, data, i)
{
    var on = recomp.Mod(i, "on") == "1";
    var locked = recomp.Mod(i, "locked") == "1";
    row.txt1.SetLabel(locked ? "" : "" + (i + 1));
    row.txt2.SetLabel(on ? "On" : "Off");
    row.txt3.SetLabel(recomp.Mod(i, "version"));
    var more = row.mcIcon.GetExtraInfo();
    more.LogoLibrary = ncaa.common.enum.SwappableLibraries.icons;
    row.mcIcon.SetExtraInfo(more);
    row.mcIcon.SetValue(locked ? ncaa.common.enum.IconEnums.GLOBAL_LOCK : on ? ncaa.common.enum.IconEnums.GLOBAL_CHECKBOX_ON : ncaa.common.enum.IconEnums.GLOBAL_CHECKBOX_OFF);
    // The lock fills its whole picture (90 x 90) and would be cut off at the height of a row. A row's clip is used again for other rows.
    var icon = row.mcIcon;
    if (row.recompScale == undefined) {
        row.recompScale = icon._xscale;
        row.recompX = icon._x;
        row.recompY = icon._y;
    }
    icon._xscale = locked ? row.recompScale * 0.6 : row.recompScale;
    icon._yscale = icon._xscale;
    icon._x = row.recompX + (locked ? 18 : 0);
    icon._y = row.recompY + (locked ? 18 : 0);
    row.mIconVisible = true;
    row.txtValue._visible = false;
    row.txtBonus._visible = false;
    row.mcFocus.mcArrowLeft._visible = false;
    row.mcFocus.mcArrowRight._visible = false;
};
recomp.BoardShow = function (i)
{
    var item = recomp.board.rows.GetItem(i);
    if (item.GetVisible()) recomp.BoardRow(item.Movie, undefined, i);
};
recomp.BoardRowChanged = function (event)
{
    recomp.BoardAbout(event.Data.Index);
    recomp.BoardHints();
};
recomp.BoardAbout = function (i) { if (recomp.about) recomp.about.txtDesc.SetLabel(recomp.Mod(i, "about")); };

recomp.BoardInput = function (input)
{
    var key = input.KeyCode;
    var codes = ncaa.common.enum.Input;
    var i = this.rows.GetCurrentIndex();
    if (this.moving) {
        if (key == cafe.enum.Input.CODE_UP || key == cafe.enum.Input.CODE_LAS_UP) recomp.BoardMove(i, "up", -1);
        else if (key == cafe.enum.Input.CODE_DOWN || key == cafe.enum.Input.CODE_LAS_DOWN) recomp.BoardMove(i, "down", 1);
        else if (key == codes.CODE_PRIMARY_ACTION || key == codes.CODE_BACK_SCREEN || key == codes.CODE_SENARY_ACTION) recomp.BoardDrag(i, false);
        return true;
    }
    if (key == codes.CODE_PRIMARY_ACTION) {
        recomp.Ask("mod-switch", "" + i, "");
        recomp.BoardShow(i);
        recomp.BoardCount();
        return true;
    }
    if (key == codes.CODE_SENARY_ACTION) {
        if (recomp.BoardOrder()) recomp.BoardDrag(i, true);
        return true;
    }
    if (key == codes.CODE_BACK_SCREEN) {
        recomp.BoardDone();
        return true;
    }
    return this.focus.HandleInput(input);
};
recomp.BoardDrag = function (i, on)
{
    recomp.board.moving = on;
    widget.utility.VirtualItemAdapter.SetPropertyValue(recomp.board.rows.GetCurrentItem(), "isDragging", on);
    recomp.board.GetNcaaArt().HandleArtEvent("Dragging", on);
    recomp.BoardShow(i);
    recomp.BoardHints();
};
recomp.BoardMove = function (i, way, step)
{
    if (recomp.Ask("mod-move", "" + i, way) != "moved") return;
    recomp.board.mods.SwapItems(i, i + step);
    recomp.BoardShow(i);
    recomp.BoardShow(i + step);
};

recomp.BoardDone = function ()
{
    var answer = recomp.Ask("mods-done", "", "");
    if (answer == "" || recomp.board.asked) {       // asked, and Back came here again: the question did not show, as with a broken menu mod
        recomp.BoardLeave();
        return;
    }
    var popup;
    if (answer == "restart") {
        popup = recomp.Popup("RecompRestart", "Mods", "The game starts again to load your changes. It takes about half a minute.");
        popup.AddButton("Restart Now", recomp.OnPress(recomp.Restart));
        popup.AddButton("Later", recomp.OnPress(recomp.BoardLeave));
    } else {
        popup = recomp.Popup("RecompRestart", "Mods", "Your changes could not be saved: the file mods.txt in the folder mods cannot be written.");
        popup.AddButton("OK", recomp.OnPress(recomp.BoardLeave));
    }
    recomp.board.asked = true;
    popup.Open();
};
recomp.BoardLeave = function ()
{
    recomp.about = undefined;
    recomp.board.GoBackNumberOfScreens(1);
};
recomp.Restart = function () { recomp.Ask("restart", "", ""); };

// ---- PC Settings: EA's System Settings screen with pages of our own. A page is EA's list of settings, which takes its rows, their choices
// and what to do after a change from functions. Ours ask the program (options.cpp), which has the launcher's options and files.

recomp.Setting = function (i, what) { return recomp.Ask("setting", "" + i, what); };

recomp.ShowSettings = function (event)
{
    recomp.Ask("settings", "", "");
    recomp.Open(ncaa.common.enum.adapterenums.FrontEnd.FrontEndScreen_FRONTENDSCREEN_SYSTEMSETTINGS, "settings");
};

recomp.MakeSettings = function (screenEnum)
{
    var logic = new ncaa.logic.screen.settings.SystemSettings();
    logic._SetupData = recomp.SettingsPages;
    logic.HandleInput = recomp.SettingsInput;
    logic.GetScreenName = recomp.SettingsName;
    return logic;
};
recomp.SettingsName = function () { return "PC Settings"; };

recomp.SettingsPages = function ()
{
    recomp.settings = this;
    this.asked = false;
    this.mDataProvider = new ncaa.logic.provider.DataProvider();
    this.mDataProvider.Init();
    var i = 0;
    var name = recomp.Ask("settings-page", "0", "");
    while (name != "") {
        var item = new widget.struct.WidgetData();
        item.display = name;
        item.key = ncaa.common.enum.adapterenums.FrontEnd.FrontEndScreen_FRONTENDPANEL_USERSETTINGS;
        item.ExtraInfo = {SettingsInitParams: {recompPage: name, AddNotifyListenerCallback: recomp.SettingsListen, RemoveNotifyListenerCallback: recomp.BoardNothing,
            InitializeCategoryCallback: recomp.SettingsReady, ShutdownCategoryCallback: recomp.BoardNothing, GetSettingsListCallback: recomp.SettingsRows,
            GetToggleDetailsCallback: recomp.SettingsChoices, GetSliderDetailsCallback: recomp.SettingsRange,
            AdjustToggleCallback: recomp.SettingsChange, AdjustSliderCallback: recomp.SettingsChange,
            SaveToggleCallback: recomp.BoardNothing, SaveSliderCallback: recomp.BoardNothing}};
        this.mDataProvider.AddItem(item);
        i++;
        name = recomp.Ask("settings-page", "" + i, "");
    }
    this.mPrimaryDataDisplay.SetDataProvider(this.mDataProvider, true);
};

// The functions of a page. this: the page's own list of them. EA's settings answer later, with a message; ours are there at once.
recomp.SettingsListen = function (listener) { this.recompListener = listener; };
recomp.SettingsReady = function (given) { this.recompListener.Notify(this.NotifyModuleName, this.NotifyInitializedEventName); };
recomp.SettingsRows = function ()
{
    var rows = [];
    var i = 0;
    var page = recomp.Setting(0, "page");
    while (page != "") {
        if (page == this.recompPage) rows.push({type: recomp.Setting(i, "kind") - 0, key: i, display: recomp.Setting(i, "name"), description: recomp.Setting(i, "about")});
        i++;
        page = recomp.Setting(i, "page");
    }
    return rows;
};
recomp.SettingsChoices = function (i)
{
    var choices = [];
    var value = recomp.Setting(i, "value") - 0;
    var n = 0;
    var name = recomp.Ask("setting-choice", "" + i, "0");
    while (name != "") {
        choices.push({key: n, value: n, display: name, isDefault: n == value, isResetOption: n == 0});
        n++;
        name = recomp.Ask("setting-choice", "" + i, "" + n);
    }
    return choices;
};
// EA's bar stops at 100, and so showed half for a brightness of 110. The number beside it was always right.
recomp.LongBar = function (bar)
{
    if (!bar || bar.__recompSetValue) return;
    bar.__recompSetValue = bar.SetValue;
    bar.SetValue = function (value)
    {
        this.__recompSetValue(value);
        if (value > 100 && value <= this.mData.ExtraInfo.Max) {
            this.mData.value = value;
            this.Invalidate();
        }
    };
};
recomp.SettingsRange = function (i)
{
    recomp.LongBar(ncaa.art.dynamo.part.SliderBar.SliderBarGeneric.prototype);
    recomp.LongBar(ncaa.art.dynamo.part.SliderBar.SolidBoxedSlider.prototype);
    var low = recomp.Setting(i, "low") - 0;
    var high = recomp.Setting(i, "high") - 0;
    return {minValue: low, maxValue: high, Min: low, Max: high, Increment: recomp.Setting(i, "step") - 0, value: recomp.Setting(i, "value") - 0, resetValue: recomp.Setting(i, "original") - 0};
};
recomp.SettingsChange = function (i, value) { recomp.Ask("setting-set", "" + i, "" + value); return []; };

recomp.SettingsInput = function (input)
{
    if (input.KeyCode == ncaa.common.enum.Input.CODE_BACK_SCREEN) {
        recomp.SettingsDone();
        return true;
    }
    return this.mPrimaryDataDisplay.HandleInput(input);
};
recomp.SettingsDone = function ()
{
    var answer = recomp.Ask("settings-done", "", "");
    if (answer == "" || recomp.settings.asked) {
        recomp.SettingsLeave();
        return;
    }
    var popup;
    if (answer == "restart") {
        popup = recomp.Popup("RecompSettings", "PC Settings", "Your changes are saved. They show after the game starts again, which takes about half a minute.");
        popup.AddButton("Restart Now", recomp.OnPress(recomp.Restart));
        popup.AddButton("Later", recomp.OnPress(recomp.SettingsLeave));
    } else {
        popup = recomp.Popup("RecompSettings", "PC Settings", "Your changes could not be saved: the files in the folder run cannot be written.");
        popup.AddButton("OK", recomp.OnPress(recomp.SettingsLeave));
    }
    recomp.settings.asked = true;
    popup.Open();
};
recomp.SettingsLeave = function () { recomp.settings.GoBackNumberOfScreens(1); };

// ---- tiles

// like: the tile of EA's whose picture and colours ours gets.
recomp.AddTile = function (provider, like, key, text, action)
{
    var item = provider.mGetTemplateItemCallback(ncaa.common.enum.ArtEvent.TEMPLATE_ITEM, like);
    item.display = text;
    item.key = key;
    item.ExtraInfo.SelectedCallback = action;
    provider.AddItem(item);
    return item;
};
// picture: its number in EA's set of menu pictures.
recomp.AddSmallTile = function (provider, key, text, action, picture)
{
    var item = recomp.AddTile(provider, ncaa.common.enum.MainMenuOptions.SETTINGS, key, text, action);
    item.Width = 232;
    item.Height = 170;
    var art = item.ExtraInfo.CustomArtData;
    if (picture) art.value = picture;
    art.Width = 124; art.Height = 124;
    art.ExtraInfo.Offset = new widget.struct.Vector(0, 0 - 14);    // from the middle of the tile: centered, and above the text
    return item;
};

// The layout of the main menu has nine places. More tiles get more places, two in a column, to the right of the last one. That of the
// Settings menu has thirteen, and gets one more column for our tile.
recomp.AddPlaces = function ()
{
    var layout = widget.itemscontrol.layout.SlotLayout.prototype;
    if (layout.__recompPlace) return;
    layout.__recompPlace = layout._GetSlotForIndex;
    layout._GetSlotForIndex = function (index, focused)
    {
        var n = this.mNumSlots;
        if (n >= 9 && index >= n && this.mParams.LockSlotIndexToFocusIndex) {
            var x = 1210;
            var y = 0;
            if (recomp.inSettings) { x = 1936; n = 8; }
            for (var i = 8; i < n; i++) { if (y == 0) { y = 180; } else { y = 0; x += 242; } }
            this.GetSlotProvider().AddItemsByItemArray([{Loc: new widget.struct.Vector(x, y)}]);
        }
        return this.__recompPlace(index, focused);
    };
};

_global.recomp.menu = ncaa.logic.provider.FEMainMenuProvider.prototype;
recomp.menu.__recompMainMenu = recomp.menu._GetMainMenuDataProvider;
recomp.menu._GetMainMenuDataProvider = function ()
{
    this.__recompMainMenu();
    recomp.Ask("main-menu", "", "");
    recomp.inSettings = false;
    recomp.AddPlaces();
    var mods = recomp.AddSmallTile(this, 200, "Mods", recomp.ShowMods, 0);
    if (recomp.Ask("picture", "", "") == "yes") mods.ExtraInfo.CustomArtData.value = 2000;    // PICTURE in menus.cpp. EA's scripts have no Number()
    var quit = recomp.AddSmallTile(this, 201, "Quit", recomp.AskExit, ncaa.common.enum.MenuImageEnums.PAUSE_QUIT_GAME);
    quit.ExtraInfo.Color = 0x8C0A0A;
};
recomp.menu.__recompSettingsMenu = recomp.menu._GetSettingsDataProvider;
recomp.menu._GetSettingsDataProvider = function ()
{
    this.__recompSettingsMenu();
    recomp.inSettings = true;
    recomp.AddPlaces();
    recomp.AddTile(this, ncaa.common.enum.MainMenuOptions.VISUAL_SETTINGS, 202, "PC Settings", recomp.ShowSettings);
};
