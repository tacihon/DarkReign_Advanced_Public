#pragma once

#include "dk_structs.h"

namespace dk {

void IGI_DisplayMultiplayerMessages(std::uint32_t unused, const char* sender, const char* message);
void IGI_SetUpdateForEntireScreen();
void IGI_VertBar(int x, int y, int width, int height, int value, int maximum, int color, const GRAPH_CLIP_RECT* clip);
void IGI_HorizBar(int x, int y, int width, int height, int value, int maximum, int limit, int color, const GRAPH_CLIP_RECT* clip);
void IGI_PlaceGraphic(int index, int x, int y);
void IGI_DisplaySubTitle(int y, const char* title);
int IGI_ScreenToMapX(int y);
// Recovered internal entries, used by event processing.
int IGI_ScreenToMapHorizontal(int x);
int IGI_GetMinimapTileX(int coordinate);
void IGI_ApproachResourceValue(int target, int* displayed);
int IGI_MapToScreenX(int x);
int IGI_MapToScreenY(int y);
void IGI_ScrToMapTile(int x, int y, std::uint16_t* tile_x, std::uint16_t* tile_y);
UNIT* IGI_GetUnitAtMapXY(int x, int y);
BUILDING* IGI_GetBuildingAtMapXY(int x, int y);
int IGI_UnitOnScreen(const UNIT* unit);
void IGI_CentredText(const char* string, int x, int y, int font, const GRAPH_CLIP_RECT* clip);
int IGI_GetStandardDisplayOffset(int index);
std::uint8_t IGI_NeedsUpdate(int index);
void IGI_ZoneUpdateOn(int index);
void IGI_ZoneUpdateOff(int index);
void IGI_DispSunkenBox(int x, int y, int width, int height, int color);
void IGI_DispTipBox(int x, int y, int width, int height);
void IGI_BoxedText(int x, int y, const char* string);
void IGI_TipBoxToLeftPlusPrereqs(int x, int y, int tip_x, const char* string, std::uint16_t prerequisite);
void IGI_TipBoxToLeft(int x, int y, int tip_x, const char* string);
void IGI_ButtonBarTip(int index, const char* string);
void IGI_DisplayBorder(int left, int top, int right, int bottom, int mode);
struct SListRect;
void IGI_SListDisplayText(int unused, int x, int y, char* string, void* data, int value, int selected, SListRect* clip);
void IGI_SListDisplayUnit(int unused, int x, int y, char* string, void* data, int value, int selected, SListRect* clip);
void IGI_SListDisplayBld(int unused, int x, int y, char* string, void* data, int value, int selected, SListRect* clip);
void IGI_RemoveFirstMessage();
void IGI_AddMessage(const char* message);
void IGI_DisplayMessages();
void TxtWnd_DrawItem(int unused, int x, int y, char* string, void* data, int value, int selected, SListRect* clip);
void TxtWnd_CreateWindowFromFile(int index, const char* path, const char* fallback);
void TxtWnd_CreateWindowFromBRFFile(const char* path, int briefing);
int TxtWnd_BrfFontWidth(int character);
int TxtWnd_BrfJapaneseFontWidth(int character);
void TxtWnd_BrfAddLine(const char* line);
int TxtWnd_AddRules(const char* line, int unused);
void TxtWnd_CloseWindow(int unused);
int IGI_IsPopupWindowActive();
void IGI_DisplayFpsInfo();
void IGI_TotalUnitsInGame(char* output);
void IGI_DisplayLine(const int* x, int* y, const char* line);
void IGI_DisplayNetworkInfo();
void IGI_DisplayDebugInfo();
void IGI_DisplayResourceBars();
void IGI_DisplayFlagMap(int label, int tile_x, int tile_y);
void IGI_DisplayWaypoint(const WAYPOINT* waypoint, std::uint8_t style);
void IGI_DisplayTrail(const TRAIL* trail, std::uint8_t style);
int IGI_GetMMX(int coordinate);
void IGI_InitMiniMap();
void IGI_BuildingOnSmallMap(MINI_BUILDING* mini);
void IGI_UpdateMiniMap();
int IGI_GetHealthColour(int hp, int maximum);
void IGI_DoUnitBorder(UNIT* unit, std::uint8_t hovered);
void IGI_DoBuildingBorder(BUILDING* building, std::uint8_t hovered);
bool IGI_ShowBuildingExitPoint();
void IGI_SetShowBuildingExitPoint(bool show);
void IGI_DisplayMainViewDetail();
bool IGI_MiniMapAvailable();
void IGI_DisplayMiniMap();
void IGI_DisplayTestZone(int index);
void IGI_DispStdBtn(int index);
void IGI_DispTopBtn(int index);
void IGI_DispMfdBtn(int index);
void IGI_DispMiscZone(int index);
void IGI_DispToolTip(int index);
void IGI_DispCommsZone(int index);
void IGI_DisplayEditZone(int index);
void IGI_DisplayTextWndZone(int index);
void IGI_DisplayBuildingPreview();
void IGI_DisplayTrailOnMiniMap(const TRAIL* trail, std::uint8_t style);
void IGI_DoEdgeScroll(int left, int right, int top, int bottom);
void IGI_DisplayGridOnMap();
void IGI_UpdateGameView();
void IGI_DisplayTabBar(int mode);
void IGI_UpdateMfdBackground(int mode);
void IGI_UpdateStaticScreenRegions();
void IGI_UpdateNonZones();
void IGI_UpdateScreenRegions();
void IGI_UpdateCursor();
void IGI_UpdateDisplay();
void IGI_LoadFont(const char* name, int slot);
void IGI_LoadBmp(TILE_BITMAP* bitmap, const char* name, int width, int height);
void IGI_FreeBmp(TILE_BITMAP* bitmap);
void IGI_LoadDefinedBitmaps();
void IGI_FreeDefinedBitmaps();
void IGI_LoadStaticAnimation();
void IGI_FreeStaticAnimation();
void IGI_LoadGraphics();
void IGI_FreeGraphics();
void IGI_InitDisplayInfo();
void IGI_InitClocks();
void IGI_DoneClocks();
void IGI_InitDisp();
void IGI_CloseDisp();
// Advanced: 1 = help button, 2 = hold button of the top bar at this screen point, else 0.
int IGI_AdvTopBarButtonAt(int x, int y);
// Advanced: redraw the whole interface (top bar, panels, every zone) on the next update.
void IGI_AdvRedrawAll();

// The 0x00431190 match is inside UpdateMfdBackground's jump table.

} // namespace dk
