#pragma once

namespace rr {
class Plugin;
}

#include "ui/i18n.h"

namespace rr::ui {

// Draws the configuration panel (when open) or the compact statistics HUD (debug mode, panel closed).
void DrawPanel(Plugin& plugin, bool panelOpen);

// Pages (sections) of the panel. tools/panel_preview renders every page offline through these three functions, so any
// layout of the panel (tabs, sidebar, cards...) must keep implementing them.
int PanelPageCount();
// Short, stable ASCII id of a page ("general", "rain"...), used in file names; nullptr when out of range.
const char* PanelPageId(int page);
// Shows `page` from the next DrawPanel on, as if the user had picked it (out of range: ignored).
void SetPanelPage(int page);
// Shows the sub-tab of the GRAPHICS page (0 rain, 1 quality, 2 windows); tools/panel_preview renders each one.
void SetGraphicsTab(int tab);
// The panel's UI font at this size (logical pixels), for the developer DLL's window (src/core/dev_api.h).
void PushPanelFont(float size);
void PopPanelFont();
// The language highlighted in the first-opening language chooser (it starts as the Windows UI language when that is one of the
// seven, else English); tools/panel_preview uses it to render the chooser in each language.
void SetChooserLang(Lang lang);
// Shows or hides the developer DLL's window next to the open panel (DIAGNOSTICS > Tests; nothing without that DLL).
void ShowDevWindow(bool show);

} // namespace rr::ui
