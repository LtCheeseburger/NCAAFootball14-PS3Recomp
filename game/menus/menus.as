// Our own entries in the game's menus. Translated by tools/menu_script.py, added by game/menus.cpp. How it works: docs/menus.md.
// Everything here runs after the classes of the menu file are there. Names of ours are in _global.recomp, or start with __recomp.

_global.recomp = {};

// A question or an order to our program (menus.cpp, command()). The answer is a text.
recomp.Ask = function (what, a, b) { return ncaa.Global.Game.GetMiscAdapter().GameTelemetryEventLongString("recomp", what, a, b); };

recomp.Popup = function (title, text)
{
    recomp.popup = new ncaa.logic.struct.PopupInfo(ncaa.Global.Game.GetPopupManager(), "RecompPopup");
    recomp.popup.SetTitle(title);
    recomp.popup.SetMessage(text);
    return recomp.popup;
};

recomp.OnPress = function (action) { return cafe.utility.Delegate.Create(recomp, action); };

// ---- Exit Game

recomp.AskExit = function (event)
{
    var popup = recomp.Popup("Exit Game", "Close the game and go back to Windows?");
    popup.AddButton("Exit Game", recomp.OnPress(recomp.Exit));
    popup.AddButton("Cancel");
    popup.Open();
};
recomp.Exit = function () { recomp.Ask("exit", "", ""); };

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
    recomp.AddTile(this, 200, "Mods", recomp.AskExit);
    recomp.AddTile(this, 201, "Exit Game", recomp.AskExit);
};
