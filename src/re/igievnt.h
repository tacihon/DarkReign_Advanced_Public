#pragma once

#include "dk_structs.h"
#include "igizone.h"

#ifdef DARKREIGN_PORTMASTER
#include <optional>
#endif

namespace dk {

struct SList;
struct GameplayLayout;
#ifdef DARKREIGN_PORTMASTER
enum class PadAction;
struct HudFocusTarget {
    int zone{};
    SList* list{};
    int row{-1}, column{-1};
    const void* item{};
    int item_value{};
    int left{}, top{}, right{}, bottom{}; // Half-open, in gameplay pixels.

    bool visible() const { return left < right && top < bottom; }
    int x() const { return (left + right - 1) / 2; }
    int y() const { return (top + bottom - 1) / 2; }
};

void IGI_PadAction(PadAction action);
bool IGI_PadRepeat();
void IGI_PadPointer();
bool IGI_PadHasFocus();
std::optional<HudFocusTarget> IGI_PadFocusedTarget();
bool IGI_PadCanPan();
int IGI_PadCyclePanel(int panel, int direction, bool multiplayer);
void IGI_PadRestoreSlider(IgiSlider& slider, std::uint16_t value, std::uint16_t offset);
#endif

int IGI_PlayEffectAtLocation(const SOUND_EFFECT* effect, int x, int y, int owner);
void IGI_SelUnitsRefreshInfo();
int IGI_SelUnitsAdd(UNIT* unit);
int IGI_SelUnitsAddCheckDuplicate(UNIT* unit);
int IGI_SelUnitsFind(UNIT* unit);
void IGI_SelUnitsDelete(UNIT* unit);
int IGI_SelUnitsToggle(UNIT* unit);
void IGI_SelUnitsClearAll();
int IGI_SelUnitsJustOne();
void IGI_SelUnitsValidate();
void IGI_UnitGroupAdd(int group, UNIT* unit);
void IGI_UnitGroupRemove(int group, UNIT* unit, int id);
void IGI_UnitGroupClear(int group);
void IGI_UnitGroupAddList(int group, const UNIT_LIST* units);
void IGI_CalcGroupsFromUnitData();
void IGI_NotifyUnitChange(int id, UNIT* replacement);
void IGI_SelBuildValidate();
void IGI_SelBuildClear();
void IGI_SelBuildSelect(BUILDING* building);
void IGI_NotifyBuildingChange(int id, BUILDING* building);
int IGI_GetPlanType(std::uint16_t id, UNIT* spy);
// These pinned entries contain only RET and are not registered as hooks.
void IGI_SpeedOrders(int speed);
void IGI_DonePauseHandler();
void IGI_SListBuildUpdateUnits();
void IGI_SListBuildUpdateBld();
void IGI_SListBuildUpdateSpyUnit();
void IGI_SListBuildUpdateSpyBld();
void IGI_UpdateCurrentBuildList();
void IGI_SetActionMode(int mode);
void IGI_SetBuildMfdMode(int mode);
void IGI_SetPrimaryFacility(BUILDING* building);
void IGI_ZHandlerBUUPGR(int event);
void IGI_ZHandlerBUDECO(int event);
void IGI_ZHandlerSPPACK(int event);
void IGI_DoKeypadOperations();
std::uint8_t IGI_ProcessEditZoneEvents(int zone);
void IGI_ZHandlerORPRE1(int event);
void IGI_ZHandlerORPRE2(int event);
void IGI_ZHandlerORPRE3(int event);
void IGI_ZHandlerORSELF(int event);
void IGI_ZHandlerORAUTO(int event);
void IGI_ZHandlerORTENA(int event);
std::uint8_t IGI_ChangeMfdMode(int mode);
void IGI_ZHandlerAPPAUS(int event);
void IGI_SelectUnitsOnGlobalPath(int index);
void IGI_ZHandlerAPTEAM(int event);
void IGI_ZHandlerMEBACK(int event);
void IGI_ZHandlerSPMORP(int event);
void IGI_ZHandlerSPREVE(int event);
void IGI_ZHandlerSPSELF(int event);
void IGI_ZHandlerSPPHAS(int event);
void IGI_ZHandlerSPUNPH(int event);
void IGI_SetCommsMessageBox(int row, int checked);
void IGI_SetCommsMessagesForRelation(int relation);
void IGI_SetCommsMessageMode(int mode);
void IGI_ZHandlerCOPLAY(int event);
void IGI_ZHandlerCOMESS(int event);
void IGI_ZHandlerTRDELA(int event);
void IGI_ZHandlerTREXEC(int event);
void IGI_ZHandlerTRDESE(int event);
void IGI_QuitHandler(int answer);
void IGI_Quit(int first, int second, const char* message);
void IGI_ZHandlerMEEXIT(int event);
void IGI_InitEventInfo();
void IGI_SendChatMessage(char* message);
void IGI_CloseJapChat(int send);
void IGI_GiveUnitsCallback(int answer);
void IGI_GiveCashCallback(int answer);
void IGI_ZHandlerCOUNIT(int event);
void IGI_ZHandlerCOCASH(int event);
SList* IGI_CreateSListFromTextFile(int zone, const char* filename, const char* fallback);
void IGI_DoMissionCompleteWindow(int success);
void IGI_DoOutOfSyncWindow();
void IGI_ZHandlerKIBACK(int event);
void IGI_ZHandlerKIDOIT(int event);
void IGI_ZHandlerSIBACK(int event);
void IGI_ZHandlerSIDOIT(int event);
void IGI_ZIStdBtn(int zone, IGI_ZoneHandler handler, const char* label, int style,
                            std::uint16_t x, std::uint16_t y, std::uint16_t flags);
void IGI_ZICusBtn(int zone, IGI_ZoneHandler handler, std::uint16_t x, std::uint16_t y,
                            std::uint16_t width, std::uint16_t height, std::uint16_t flags);
void IGI_ZICustom(int zone, IGI_ZoneHandler handler, std::uint16_t x, std::uint16_t y,
                             std::uint16_t width, std::uint16_t height, std::uint16_t flags);
void IGI_ZIPopUp(int zone, IGI_ZoneHandler handler, std::uint16_t x, std::uint16_t y,
                            std::uint16_t width, std::uint16_t height, std::uint16_t flags);
void IGI_ZIText(int zone, IGI_ZoneHandler handler, int x, int y, std::uint16_t width,
                          std::uint16_t height, std::uint16_t x_padding, std::uint16_t y_padding,
                          char* buffer, int capacity, const char* initial, std::uint16_t edit_flags,
                          int font, std::uint16_t flags);
using IGI_SliderCallback = void (*)(std::uint16_t);
void IGI_ZISlider(int zone, IGI_ZoneHandler handler, IGI_SliderCallback callback,
                            std::uint8_t live, std::uint16_t x, std::uint16_t y, std::uint16_t width,
                            std::uint16_t height, std::uint16_t maximum, std::uint16_t value,
                            std::uint8_t notify, std::uint16_t flags);
void IGI_SetupZonesBuildMfd();
void IGI_SetupZonesCommsMfd();
void IGI_SetupZonesOrdersMfd();
void IGI_SetupZonesTrailsMfd();
void IGI_SetupZonesSpecialMfd();
void IGI_SetupZones();
void IGI_SetupZonesMisc();
void IGI_SetupZonesMenuMfd();
void IGI_InitScrollLists();
void IGI_InitEvent();
void IGI_ApplyLayout(const GameplayLayout& layout);
void IGI_TriggerInterfaceEvent(int event);
void IGI_TriggerInterfaceEventEx(int event, int team);
void IGI_ProcessDebugKeys();
void IGI_ZHandlerCOCHAT_World(int event);
void IGI_ZHandlerCOCHAT_Japan(int event);
void IGI_ZHandlerCOCHAT(int event);
int IGI_GetEventAction(UNIT* target, BUILDING* building, WAYPOINT* waypoint,
                                 std::uint16_t x, std::uint16_t y, int modifiers);
void IGI_ProcessMainViewLeftClick();
void IGI_ScreenShot(int full_map);
void IGI_ZHandlerMEOBJE(int event);
void IGI_ZHandlerAPJAPC(int event);
void IGI_ZHandlerMELIST(int event);
void IGI_ZHandlerTRLIST(int event);
struct IGI_NETWORK_EVENT {
    int type;
    int active_slots[8];
};
void IGI_TriggerNetworkEvent(const IGI_NETWORK_EVENT* event);
// Internal zone callbacks. Their native addresses are not object-map hook pins.
void IGI_CommsSelectAll(int event);
void IGI_CommsSelectNone(int event);
void IGI_CommsSelectAllies(int event);
void IGI_CommsSelectNeutral(int event);
void IGI_CommsSelectEnemies(int event);
void IGI_MenuRestart(int event);
void IGI_MenuRelinquish(int event);
void IGI_MenuSurrender(int event);
void IGI_ZHandlerAPTXTW(int event);
void IGI_ZHandlerAPMINI(int event);
void IGI_ZHandlerAPGAME(int event);
void IGI_ZHandlerBULIST(int event);
void IGI_ProcessKeyboardEvents();
void IGI_ZHandlerAPTRAI(int event);
void IGI_ZHandlerTRGLOB(int event);
void IGI_ProcessOneEvent(const INPUT_EVENT* event);
void IGI_ProcessEvents();
void IGI_FlagMap(int team, int flag, int x, int y);
void IGI_ZHandlerAPBARS(int event);
void IGI_DoForcedWaterSale();
void IGI_ZHandlerSPFORM(int event);
void IGI_ZHandlerSPWATE(int event);
void IGI_ZHandlerSPEXIT(int event);
void IGI_ZHandlerTRMODE(int event);
void IGI_ZHandlerTRCURR(int event);
void IGI_ZHandlerKILIST(int event);
void IGI_SetSelectedGlobalTrail(int index);
void IGI_AddNewMoveWaypoint(int x, int y);
void IGI_AddNewFireWaypoint(int x, int y);
void IGI_MoveEditWaypoint(WAYPOINT* waypoint, std::uint16_t x, std::uint16_t y);
void IGI_ZHandlerCORELA(int event);
void IGI_SListUpdateSaveGames();
int IGI_NoCurrentOperation();
int IGI_PopUpRequested(int zone);
void IGI_PopUpSetRequestedState(int zone, int requested);
int IGI_TogglePopUp(int zone);
void IGI_TriggerOKWindow(void (* callback)(), const char* first, const char* second);
void IGI_TriggerConfirmWindow(void (* callback)(int), const char* message);
void IGI_OKHandlerExitToShell();
void IGI_DisplaySkip(int skip);
void IGI_ForceToolTipDisplay();
void IGI_TurnDebugModeOn();
void IGI_SimulateMouseEvent(int zone, int flags, int require_active);
int IGI_GetFreeGlobalIndex(int team);
void IGI_ClearEditTrail();
void IGI_SetFullScreenMouseBounds();
void IGI_LockMouseToZone(int zone);
void IGI_StdBtnToggle(int zone);
void IGI_SetStdBtnAvailability(int zone, int available);
void IGI_StdBtnTurnOn(int zone);
void IGI_StdBtnTurnOff(int zone);
void IGI_StdBtnSetOnOff(int zone, int on);
int IGI_StdBtnHnd(int zone, int event, int mode);
void IGI_SliderUpdateUserValue(int zone);
void IGI_SliderSetUserValue(int zone, std::uint16_t value, std::uint8_t update);
void IGI_SliderEventAndUpdate(int zone, int event);
void IGI_RightClickDeselect();
void IGI_SetTenacity(int value);
void IGI_SetSelfPres(int value);
void IGI_SetAutonomy(int value);
void IGI_SetViewTeamResource(int resource);
void IGI_ChangeDigitalVolume(std::uint16_t volume);
void IGI_ChangeVoiceVolume(std::uint16_t volume);
void IGI_ChangeMusicVolume(std::uint16_t volume);
void IGI_ChangeGameSpeed(std::uint16_t speed);
void IGI_ChangeScrollSpeed(std::uint16_t speed);
BUILDING* IGI_GetFirstActiveBuilding();
int IGI_OverLimit(int x1, int x2, int y1, int y2, int limit);
void IGI_ClearActionModesOnSelect();
void IGI_DoActionsOnUnitSelect();
void IGI_GroupSelectUnits(int left, int top, int right, int bottom, UNIT_TYPE* type);
void IGI_GroupSelectUnitsInPixelRect(int left, int top, int right, int bottom, UNIT_TYPE* type);
int IGI_GetFireMode();
void IGI_TriggerUnitSpecialFunction();
void IGI_DoSaveFile(int proceed);
void IGI_ZHandlerMELOAD(int event);
void IGI_ZHandlerMESAVE(int event);
void IGI_ZHandlerMEDELE(int event);
void IGI_ZHandlerMETEXT(int event);
void IGI_ZHandlerMEPGUP(int event);
void IGI_ZHandlerMEPGDN(int event);
void IGI_ZHandlerMEPOPU(int event);
void IGI_ZHandlerMESOUN(int event);
void IGI_ZHandlerMEVOIC(int event);
void IGI_ZHandlerMEMUSI(int event);
void IGI_ZHandlerMEGAME(int event);
void IGI_ZHandlerMESCRL(int event);
void IGI_ClearEventSpecificInfo();
void IGI_FreeScrollLists();
void IGI_CloseEvent();
void IGI_InitPauseHandler();
void IGI_RetryPause();
void IGI_ZHandlerOKBACK(int event);
void IGI_ZHandlerOKBUTT(int event);
void IGI_ZHandlerCFBACK(int event);
void IGI_ZHandlerCFBUTY(int event);
void IGI_ZHandlerCFBUTN(int event);
void IGI_ZHandlerAPSELL(int event);
void IGI_ZHandlerAPPOWE(int event);
void IGI_ZHandlerAPREPA(int event);
void IGI_ZHandlerAPCRED(int event);
void IGI_ZHandlerAPFIRE(int event);
void IGI_ZHandlerAPNOMV(int event);
void IGI_ZHandlerAPSTOP(int event);
void IGI_ZHandlerAPBUIL(int event);
void IGI_ZHandlerAPCOMM(int event);
void IGI_ZHandlerAPMENU(int event);
void IGI_ZHandlerAPORDE(int event);
void IGI_ZHandlerAPSPEC(int event);
void IGI_ZHandlerBUPGUP(int event);
void IGI_ZHandlerBUPGDN(int event);
void IGI_ZHandlerORBASI(int event);
void IGI_ZHandlerORADVA(int event);
void IGI_ZHandlerORORD1(int event);
void IGI_ZHandlerORORD2(int event);
void IGI_ZHandlerORORD3(int event);
void IGI_ZHandlerORSETD(int event);
void IGI_ZHandlerTRBASI(int event);
void IGI_ZHandlerTRADVA(int event);
void IGI_ZHandlerTRMOVE(int event);
void IGI_ZHandlerTRDELO(int event);
void IGI_ZHandlerCOVALU(int event);
void IGI_HandlePause(const char* name, int state);

// Advanced: building groups (number keys) for the save sidecar.
void IGI_AdvClearBuildingGroups();
int IGI_AdvBuildingGroupIds(int group, int* ids, int capacity);
void IGI_AdvAddToBuildingGroup(int group, BUILDING* building);
int IGI_AdvBuildingGroupOf(const BUILDING* building);

} // namespace dk

// GroupSelectUnitsInPixelRect starts at 0x004AF180; 0x004AF170 is in the preceding jump table.
