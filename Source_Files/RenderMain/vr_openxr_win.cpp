// Stub implementations of the VR API for non-Android (Windows/desktop) builds.
// On Android the real implementation lives in vr_openxr.cpp.
#include "vr_openxr.h"

extern "C" bool VR_InitOpenXR(void)     { return false; }
extern "C" bool VR_IsActive(void)       { return false; }
extern "C" void VR_InvalidatePanelPlacement(void) {}
extern "C" void VR_SetTerminalActive(int) {}
extern "C" int   VR_GetRefreshRates(float*, int) { return 0; }
extern "C" float VR_GetRefreshRate(void)         { return 0.0f; }
extern "C" bool  VR_SetRefreshRate(float)        { return false; }
extern "C" vr_settings_t* VR_Settings(void) {
	// Positional -- keep in step with vr_settings_t's field ORDER (vr_openxr.h). Inserting a field
	// mid-struct without adding its value here silently shifts every value after it.
	// screenDistanceM, screenHeightM, worldScaleWUM, heightAdjustM, snapTurn, turnDegrees,
	// smoothTurnSpeed, brightness, roomScale, dominantHand, switchSticks, aimPitchAdjust,
	// hudDistanceM, hudSizeM, hudTiltDeg, hudTextScale
	static vr_settings_t s = { 2.5f, 2.0f, 512.0f, 0.0f, 1, 30.0f, 90.0f, 1.0f, 0, 0, 0, -20.0f, 0.8f, 0.55f, 30.0f, 0 };
	return &s;
}
extern "C" const vr_settings_t* VR_DefaultSettings(void) { return VR_Settings(); }
extern "C" float VR_GetYawOffset(void)   { return 0.0f; }
extern "C" void  VR_UpdateTurn(float, float) {}
extern "C" void  VR_SetYawOffset(float)  {}
extern "C" void  VR_RequestYawRecenter(int) {}
extern "C" bool  VR_TakeYawRecenter(int*) { return false; }
extern "C" bool  VR_TakeSystemRecenter(void) { return false; }
extern "C" void  VR_DimCurrentEye(void)  {}
extern "C" bool VR_RenderTestFrame(void){ return false; }
extern "C" bool VR_InitEGL(void)        { return false; }
extern "C" void VR_RequestSwapchainRebuild(void) {}
extern "C" void VR_RequestEyeBufferRebuild(void) {}
extern "C" bool VR_GetEyeResolution(int* w, int* h) { (void)w; (void)h; return false; }
extern "C" bool VR_GetHmdYawPitch(float* y, float* p) { if (y) *y = 0; if (p) *p = 0; return false; }
extern "C" void VR_GetMove(float* x, float* y) { if (x) *x = 0; if (y) *y = 0; }
extern "C" void VR_GetTurn(float* x)           { if (x) *x = 0; }
extern "C" void VR_GetAnalogMove(float* s, float* f) { if (s) *s = 0; if (f) *f = 0; }
extern "C" void VR_LatchHeadMove(void) {}
extern "C" void VR_GetHeadMove(float* x, float* y) { if (x) *x = 0; if (y) *y = 0; }
extern "C" void VR_RecenterHead(void) {}
extern "C" void VR_GetHeadOffset(float* x, float* y) { if (x) *x = 0; if (y) *y = 0; }
extern "C" void VR_GetHeadOffsetInterp(float, float* x, float* y) { if (x) *x = 0; if (y) *y = 0; }
extern "C" void VR_SetRenderCamera(float, float, float) {}
extern "C" bool VR_GetRenderCamera(float*, float*, float*) { return false; }
extern "C" float VR_GetEyeZOffset(void) { return 0.0f; }
extern "C" float VR_EyeHeightM(void) { return 0.0f; }
extern "C" void VR_SetGameEyeHeightWU(float) {}
extern "C" void VR_SetPlayerRadiusWU(float) {}
extern "C" bool VR_GetFire(void)               { return false; }
extern "C" bool VR_GetSecondaryFire(void)      { return false; }
extern "C" bool VR_GetAction(void)             { return false; }
extern "C" bool VR_GetAdvance(void)            { return false; }
extern "C" bool VR_GetBack(void)               { return false; }
extern "C" bool VR_GetButtonX(void)            { return false; }
extern "C" bool VR_GetButtonY(void)            { return false; }
extern "C" bool VR_GetRawHandInput(int, float*, float*, float*, float*, bool*) { return false; }
extern "C" bool VR_GetOffhandWeaponFire(void) { return false; }
extern "C" bool VR_GetOffhandWeaponSecondaryFire(void) { return false; }
extern "C" bool VR_GetHandVelocityStage(int, float*) { return false; }
extern "C" void VR_SetTwoHandedGrabInRange(bool) {}
extern "C" void VR_SetSupportSecondaryFire(bool) {}
extern "C" void VR_SetHandChargeMode(int, bool) {}
extern "C" bool VR_GetHeadFwdStage(float*) { return false; }
extern "C" bool VR_GetMoveStickClick(void)     { return false; }
extern "C" bool VR_GetTurnStickClick(void)     { return false; }
extern "C" bool VR_ActionHeld(int)             { return false; }
extern "C" bool VR_ActionHeldOnHand(int, int)  { return false; }
extern "C" void VR_SetMapActive(bool, bool)    {}
extern "C" bool VR_WristHudActive(void)        { return false; }
extern "C" void VR_ClearWristRegions(void)     {}
extern "C" void VR_SetWristRegion(int, float, float, float, float, float, float) {}
extern "C" void VR_SetWristAnchor(int, const float*, const float*, const float*) {}
extern "C" void VR_PresentWristHud(const float*) {}
extern "C" void VR_GetWristTune(int, vr_wrist_tune_t* t)        { if (t) *t = vr_wrist_tune_t{}; }
extern "C" void VR_GetWristTuneDefault(int, vr_wrist_tune_t* t) { if (t) *t = vr_wrist_tune_t{}; }
extern "C" void VR_SetWristTune(int, const vr_wrist_tune_t*)    {}
extern "C" void VR_SetWristTuneMode(bool, int)                  {}
extern "C" void VR_SetWristTuneLegacy(int, float, float, float, float, float, float) {}
extern "C" bool VR_UpdateWristTuneGrab(int* s, bool* g) { if (s) *s = -1; if (g) *g = false; return false; }
extern "C" bool VR_GetWristTuneMode(void)                       { return false; }
extern "C" unsigned VR_MapLayerFramebuffer(void) { return 0; }
extern "C" int  VR_MapLayerWidth(void)         { return 0; }
extern "C" int  VR_MapLayerHeight(void)        { return 0; }
extern "C" void VR_PresentMapEye(int)          {}
extern "C" bool VR_BeginFrame(void)     { return false; }
extern "C" void VR_BeginEye(int)        {}
extern "C" void VR_FinishEye(int)       {}
extern "C" void VR_GetEyeProjection(int, float*, float, float) {}
extern "C" void VR_GetEyeViewMetres(int, float*) {}
extern "C" void VR_SubmitFrame(void)    {}
extern "C" bool VR_EyeResolutionForScale(float, int*, int*) { return false; }
extern "C" int  VR_EyeWidth(void)       { return 0; }
extern "C" int  VR_EyeHeight(void)      { return 0; }
extern "C" unsigned VR_CurrentEyeFramebuffer(void) { return 0; }
extern "C" bool VR_EyeHasStencil(void) { return false; }
extern "C" int  VR_CurrentEye(void)     { return 0; }
extern "C" void VR_MarkWorldFramePresented(void) {}
extern "C" bool VR_TakeWorldFramePresented(void) { return false; }
extern "C" unsigned VR_ScreenLayerFramebuffer(void) { return 0; }
extern "C" void VR_PresentScreenLayer(void) {}
extern "C" bool VR_GetPointerScreen(int* x, int* y) { (void)x; (void)y; return false; }
extern "C" bool VR_GetPointerClick(void) { return false; }
extern "C" bool VR_GetPointerGrip(void) { return false; }
extern "C" void VR_SetKeyboardInputHint(int) {}
extern "C" void VR_KeyboardDismiss(void) {}
extern "C" void VR_SetInGameKeyboard(bool) {}
extern "C" bool VR_InGameKeyboardActive(void) { return false; }
extern "C" void VR_UpdateInGameKeyboard(void) {}
extern "C" void VR_DrawInGameKeyboardEye(int) {}
extern "C" bool VR_GetAimPoseStage(int, float*, float*) { return false; }
extern "C" bool VR_GetAimOrientStage(int, float*, float*) { return false; }
extern "C" void VR_SetIsDualWield(bool) {}
extern "C" void VR_SetTwoHandedDisabled(bool) {}
extern "C" void VR_SetSupportGripOnly(bool) {}
extern "C" bool VR_IsSupportGripActive() { return false; }
extern "C" void VR_SetTwoHandedOffset(float, float) {}
extern "C" void VR_SetSpriteViewOrigin(const struct world_point3d*) {}
extern "C" bool VR_GetSpriteViewOrigin(struct world_point3d*) { return false; }
extern "C" void VR_SetOffHandHasWeapon(bool) {}
extern "C" void VR_SetGripAltFireEnabled(bool) {}
extern "C" bool VR_IsTwoHandedActive() { return false; }
extern "C" bool VR_GetTwoHandedFwdStage(float*) { return false; }
extern "C" bool VR_GetHeadPosStage(float*) { return false; }
extern "C" bool VR_GetWeaponAim(float*) { return false; }
extern "C" bool VR_GetWeaponOriginOffset(float*, float*, float*) { return false; }
extern "C" bool VR_GetSecondaryWeaponOriginOffset(float*, float*, float*) { return false; }
extern "C" bool VR_GetSecondaryWeaponAim(float*) { return false; }
extern "C" bool VR_TakeMenuButton(void) { return false; }
extern "C" bool VR_HasFocus(void) { return false; }
extern "C" int  VR_ScreenLayerWidth(void)  { return 0; }
extern "C" int  VR_ScreenLayerHeight(void) { return 0; }
extern "C" unsigned VR_HudLayerFramebuffer(void) { return 0; }
extern "C" int  VR_HudLayerWidth(void)  { return 0; }
extern "C" int  VR_HudLayerHeight(void) { return 0; }
extern "C" void VR_PresentHudEye(int)   {}
extern "C" void VR_RenderLoadingFrame(void) {}
