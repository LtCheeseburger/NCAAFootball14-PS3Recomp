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

// ---- Exit Game

recomp.AskExit = function (event)
{
    var popup = recomp.Popup("RecompExit", "Exit Game", "Close the game and go back to Windows?");
    popup.AddButton("Exit Game", recomp.OnPress(recomp.Exit));
    popup.AddButton("Cancel");
    popup.Open();
};
recomp.Exit = function () { recomp.Ask("exit", "", ""); };

// ---- Mods: EA's recruiting board, with our mods as its rows. The program keeps the list (menus.cpp) and answers for a row.
// The board's picture (HubArt) asks for its script when it starts. For a board that we open it gets ours, MakeBoard. A dynasty's
// board is left alone.

recomp.Mod = function (i, what) { return recomp.Ask("mod", "" + i, what); };

recomp.ShowMods = function (event)
{
    if (recomp.Ask("mods", "", "") == "0") {
        var none = recomp.Popup("RecompMods", "Mods", "There are no mods yet. Install one with the launcher: a mod is a file that ends in .cfbrmod.");
        none.AddButton("OK");
        none.Open();
        return;
    }
    var base = ncaa.art.dynamo.screen.BaseScreen.prototype;
    if (!base.__recompInit) {
        base.__recompInit = base.BaseInit;
        base.BaseInit = function (framework, info)
        {
            var given = info.GetInitParams();
            if (given.Recomp == "board") this.MakeLogicModifier = recomp.MakeBoard;
            this.__recompInit(framework, info);
            if (given.Recomp == "about" || given.ExtraInfo.Recomp == "about") {
                var text = this.mParams.VisualModifiers[0];
                text.__recompInit = text.Init;
                text.Init = recomp.AboutInit;
            }
        };
    }
    ncaa.Global.Game.GetMetaScreenManager().GoToScreenByEnum(ncaa.common.enum.adapterenums.FrontEnd.FrontEndScreen_FRONTENDSCREEN_RECRUITINGBOARD,
        {Recomp: "board"}, ncaa.logic.enum.HistoryPolicy.ADD);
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
    this.count = i;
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

recomp.BoardHints = function ()
{
    var codes = ncaa.common.enum.Input;
    if (recomp.board.moving) recomp.board.SetHints([new ion.struct.HintData("Finish Re-Order", codes.CODE_PRIMARY_ACTION)]);
    else recomp.board.SetHints([new ion.struct.HintData("On / Off", codes.CODE_PRIMARY_ACTION), new ion.struct.HintData("Re-Order", codes.CODE_SENARY_ACTION),
        new ion.struct.HintData("Back", codes.CODE_BACK_SCREEN)]);
};

// The texts of a row. row: EA's clip for a recruit. Its icon is the box with or without a check mark.
recomp.BoardRow = function (row, data, i)
{
    var on = recomp.Mod(i, "on") == "1";
    row.txt1.SetLabel("" + (i + 1));
    row.txt2.SetLabel(on ? "On" : "Off");
    row.txt3.SetLabel(recomp.Mod(i, "version"));
    var more = row.mcIcon.GetExtraInfo();
    more.LogoLibrary = ncaa.common.enum.SwappableLibraries.icons;
    row.mcIcon.SetExtraInfo(more);
    row.mcIcon.SetValue(on ? ncaa.common.enum.IconEnums.GLOBAL_CHECKBOX_ON : ncaa.common.enum.IconEnums.GLOBAL_CHECKBOX_OFF);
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
recomp.BoardRowChanged = function (event) { recomp.BoardAbout(event.Data.Index); };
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
        if (this.count > 1) recomp.BoardDrag(i, true);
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

// ---- the main menu

recomp.AddTile = function (provider, key, text, action)
{
    var item = provider.mGetTemplateItemCallback(ncaa.common.enum.ArtEvent.TEMPLATE_ITEM, ncaa.common.enum.MainMenuOptions.SETTINGS);
    item.display = text;
    item.key = key;
    item.Width = 232;
    item.Height = 170;
    item.ExtraInfo.CustomArtData.ExtraInfo.Offset = new widget.struct.Vector(66, 12);
    item.ExtraInfo.SelectedCallback = action;
    provider.AddItem(item);
};

// The layout of the main menu has nine places. More tiles get more places, two in a column, to the right of the last one.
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
    recomp.AddPlaces();
    recomp.AddTile(this, 200, "Mods", recomp.ShowMods);
    recomp.AddTile(this, 201, "Exit Game", recomp.AskExit);
};
