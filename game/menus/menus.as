// Our own entries in the game's menus. Translated by tools/menu_script.py, added by game/menus.cpp. How it works: docs/menus.md.
// Everything here runs after the classes of the menu file are there. Names of ours are in _global.recomp, or start with __recomp.

_global.recomp = {};

// A question or an order to our program (menus.cpp, command()). The answer is a text.
recomp.Ask = function (what, a, b) { return ncaa.Global.Game.GetMiscAdapter().GameTelemetryEventLongString("recomp", what, a, b); };

recomp.Popup = function (name, title, text)
{
    recomp.popup = new ncaa.logic.struct.PopupInfo(ncaa.Global.Game.GetPopupManager(), name);
    recomp.popup.SetTitle(title);
    recomp.popup.SetMessage(text);
    return recomp.popup;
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

// ---- Mods: a row for each mod. The program keeps the list (menus.cpp) and gives the text of a row.

// EA's popup does not tell which row has the focus, so it is noted here.
recomp.list = ion.screen.linelook07.popup.Generic.prototype;
recomp.list.__recompFocus = recomp.list._OnFocusChange;
recomp.list._OnFocusChange = function (event)
{
    this.mPopupInfo.__recompRow = event.Data.NewFocusableIndex;
    this.__recompFocus(event);
};

recomp.ShowMods = function (event)
{
    recomp.Ask("mods", "", "");
    var i = 0;
    var row = recomp.Ask("mod", "0", "");
    if (row == "") {
        var none = recomp.Popup("RecompMods", "Mods", "There are no mods yet. Install one with the launcher: a mod is a file that ends in .cfbrmod.");
        none.AddButton("OK");
        none.Open();
        return;
    }
    var popup = recomp.Popup("RecompMods", "Mods", "When two mods change the same thing, the one higher up wins.");
    popup.SetCloseOnButtonPress(false);
    while (row != "") {
        popup.AddButton(row, recomp.OnPress(recomp.SwitchMod));
        i++;
        row = recomp.Ask("mod", "" + i, "");
    }
    popup.__recompRow = 0;
    popup.AddInputEvent(cafe.enum.Input.CODE_L1, recomp.OnPress(recomp.ModUp));
    popup.AddInputEvent(cafe.enum.Input.CODE_R1, recomp.OnPress(recomp.ModDown));
    popup.AddHint({InputCodes: cafe.enum.Input.CODE_L1, Label: "Move Up"});
    popup.AddHint({InputCodes: cafe.enum.Input.CODE_R1, Label: "Move Down"});
    popup.SetInitCallback(recomp.OnPress(recomp.ModsOpen));
    popup.SetCancelCallback(recomp.OnPress(recomp.ModsDone));
    popup.Open();
};
recomp.ModsOpen = function (screen) { recomp.screen = screen; };

recomp.ShowRow = function (i) { recomp.screen.GetObject(i).SetLabel(recomp.Ask("mod", "" + i, "")); };
recomp.SwitchMod = function (label, i)
{
    recomp.Ask("mod-switch", "" + i, "");
    recomp.ShowRow(i);
};
recomp.ModUp = function () { recomp.MoveMod("up", -1); };
recomp.ModDown = function () { recomp.MoveMod("down", 1); };
recomp.MoveMod = function (way, step)
{
    var i = recomp.popup.__recompRow;
    if (recomp.Ask("mod-move", "" + i, way) != "moved") return;
    recomp.ShowRow(i);
    recomp.ShowRow(i + step);
    recomp.screen.mcList.FocusIndex(i + step);
};

recomp.ModsDone = function (input)
{
    var answer = recomp.Ask("mods-done", "", "");
    if (answer == "") return;
    var popup;
    if (answer == "restart") {
        popup = recomp.Popup("RecompRestart", "Mods", "The game starts again to load your changes. It takes about half a minute.");
        popup.AddButton("Restart Now", recomp.OnPress(recomp.Restart));
        popup.AddButton("Later");
    } else {
        popup = recomp.Popup("RecompRestart", "Mods", "Your changes could not be saved: the file mods.txt in the folder mods cannot be written.");
        popup.AddButton("OK");
    }
    popup.Open();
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
