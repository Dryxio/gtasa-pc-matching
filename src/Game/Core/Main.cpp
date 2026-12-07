#include <stdio.h>
#include <string.h>
#include <rwcore.h>
#include <rpworld.h>
#include "Camera.h"
#include "Game.h"
#include "Pad.h"
#include "TimeCycle.h"
#include "Timer.h"
#include "World.h"
#include "player.h"
#include "../Audio/AudioEngine.h"
#include "../FrontEnd/Frontend.h"
#include "../Maths/Maths.h"
#include "../Maths/Rect.h"
#include "../Peds/PlayerPed.h"
#include "../Renderer/Draw.h"
#include "../Renderer/color.h"
#include "../Renderer/pointlights.h"
#include "../Renderer/Sprite.h"
#include "../Renderer/sprite2d.h"
#include "../RwStuff/setup.h"
#include "../skeleton/skeleton.h"
#include "../Control/replay.h"
#include "../FrontEnd/loadingscreen.h"
#include "../Renderer/specialfx.h"
#include "../Pipes/PC_PlantsMgr.h"
#include "Renderer.h"
#include "../RwStuff/TxdStore.h"
#include "../Renderer/weather.h"

#include "../Renderer/2DEffect.h"
#include "../Renderer/birds.h"
#include "../Pipes/CarFXRenderer.h"
#include "../Renderer/clouds.h"
#include "../Collision/CollisionPlugin.h"
#include "../Renderer/Coronas.h"
#include "../Pipes/CustomBuildingRenderer.h"
#include "../Control/darkel.h"
#include "Debug.h"
#include "../Renderer/font.h"
#include "../Control/garages.h"
#include "../Renderer/glass.h"
#include "../Vehicles/Heli.h"
#include "../FrontEnd/hud.h"
#include "../Text/messages.h"
#include "../Renderer/fluff.h"
#include "../Control/onsctime.h"
#include "../Control/pickups.h"
#include "../Peds/PopCycle.h"
#include "../Renderer/PostEffects.h"
#include "../Renderer/RealTimeShadow.h"
#include "ropes.h"
#include "../Renderer/Shadows.h"
#include "../Renderer/skidmarks.h"
#include "../Control/script.h"
// credits.h after script.h: CHeli's and CTheScripts' search-light counts (53d590/a0), then CCredits::Render (53d5b0)
#include "../Renderer/credits.h"
#include "user.h"
#include "../Control/record.h"
#include "../RwStuff/VisibilityPlugins.h"
#include "../Renderer/watercannon.h"
#include "../Vehicles/WaterLevel.h"
#include "../Weapons/WeaponEffects.h"
#include "../Objects/BreakObject.h"
#include "../Effects/fx.h"
#include "../RwStuff/handy.h"
#include "../RwStuff/lights.h"
#include "../RwStuff/PipelinePlugin.h"
#include <rpskin.h>
#include <rtanim.h>
#include <rphanim.h>
#include <rpmatfx.h>
#include <rpuvanim.h>
#include <rpanisot.h>
#include <rtbmp.h>

class CWeapon_ { public: };
class CWorldPeds { public: };

// The DirectX 9.0b SDK's d3d9.h (#3339's way to deps) for Terminate3D's device, its gamma ramp and D3DSGR_CALIBRATE; the
// original's file has none of its IIDs (no <initguid.h>)
#ifdef PLATFORM_LINUX // the Linux port's stand-in (port/linux/include), until its GL renderer gives the ramp
#include <d3d9.h>
#else
#include "../../../deps/dx90bsdk/sdk/Include/d3d9.h"
#endif

// savedGamma, the gamma ramp that was in use before the game changed it, and bGammaSaved, whether it has
#include "../win/osw.h"

#include "../RwStuff/NodeNamePlugin.h"
#include "../Animation/RpAnimBlend.h"
#include "Init_overlay.h"
#include "../win/event.h"
#include "../RwStuff/RwCam.h"
#include "../win/protCheck.h"
#include "../Renderer/StencilShadows.h"

// Main.cpp's own values. Real names unknown: Android has the literals (PC's Idle and scope borders aren't Android's).
// RenderScene's black borders around the sniper's and the rocket launcher's first-person scopes, in 640x448 units from
// the screen's centre: the clear area's half width, the sniper's half height, and the rocket's top and bottom
#define SCOPE_CLEAR_HALF_WIDTH 210.0f  // real name unknown
#define SNIPER_SCOPE_CLEAR_HALF_HEIGHT 210.0f  // real name unknown
#define ROCKET_SCOPE_CLEAR_TOP 180.0f  // real name unknown
#define ROCKET_SCOPE_CLEAR_BOTTOM 170.0f  // real name unknown
// DoFade: the fade in after a load's wait, and the fade rectangle's overlap past each screen edge
#define LOAD_FADE_IN_TIME 3.0f  // real name unknown
#define FADE_RECT_MARGIN 5  // real name unknown
// Idle: the least time (ms) between two frames
#define MIN_FRAME_TIME 14  // real name unknown
// The numbers left bare here (#4452) are Android's literals too: PI / 360.0f takes half the field of view in radians,
// 1.0f / 16777216.0f is the 24-bit z buffer's unit, the 255s are full alpha and white fog, the horizon band is 4.0f
// wide, the shadows' 0.25f, the motion blur's 150, version 78 and the buffers' sizes

// Android's order (Main.cpp:112-125); under the precompiled header cl writes them last defined first, which is where
// the original has them (b72c28-b72c88)
// real name unknown: nothing reads it, and Android has nothing there; named from its place ahead of SkipAllMPEGs (was
// unk_b72c78)
uint8 MainUnusedBss[16];
RwBool SkipAllMPEGs;
extern "C" bool8 g_bUsingAnimViewer;
bool8 g_bUsingAnimViewer;
float gHorZ;
CRGBA gColourTop;
CRGBA gColourBottom;
uint16 version_number;
char version_name[64];
// real name unknown: two bytes of 1 nothing reads, with no Android or libGTASA counterpart; named from their place,
// first in Main.cpp's .data, ahead of NewTileRendererCB's statics (was 8cd4d0). They follow LoadMonitor.cpp's copy of
// the movie tool's table, so they're Main.cpp's or LoadMonitor.cpp's; nothing says which
uint8 MainUnusedData[2] = {1, 1};
#include "../SaveLoad/GenericGameStorage.h"

bool DoRWStuffStartOfFrame_Horizon(Int16 TopRed, Int16 TopGreen, Int16 TopBlue, Int16 BottomRed, Int16 BottomGreen,
                                   Int16 BottomBlue, Int16 alpha);

// PC-only stubs with no name or use in any source (was FAKEMATCH #2912; closed as unimprovable, maintainer 2026-11-19)
// EmptyMainFunction2 and EmptyMainFunction3 are written as free functions with
// invented names:
// nothing in the exe refers to any of them, so their class, names and parameters are unknown, and only their addresses
// put them here. The first, 53d480, is Draw.h's CDraw::InitialiseFog (called from somewhere in Main.cpp)
void EmptyMainFunction2() // real name unknown: an empty function nothing calls (was sub_53D5D0)
{
}

void EmptyMainFunction3() // real name unknown: an empty function nothing calls (was sub_53D5E0)
{
}

void IdleThread(void *pData)
{
    while (true)
        ;
}

void CreateIdleThread()
{
}

RwBool RwGrabScreen(RwCamera *camera, RwChar *filename)
{
    char temp[255];
    RwImage *pImage = RsGrabScreen(camera);
    RwBool rt = TRUE;

    if (pImage)
    {
        strcpy(temp, filename);

        if (!RtBMPImageWrite(pImage, temp))
            rt = FALSE;

        RwImageDestroy(pImage);

        return rt;
    }
    return FALSE;
}

// Android returns ms_bTakePhoto as it is; the original normalises it (test al, al / setne al), as this form does
bool TakeJPegPhoto(RwCamera *pCamera)
{
    if (CWeapon::ms_bTakePhoto)
        return true;
    return false;
}

bool DoRWStuffStartOfFrame(Int16 TopRed, Int16 TopGreen, Int16 TopBlue, Int16 BottomRed, Int16 BottomGreen,
                           Int16 BottomBlue, Int16 alpha)
{
    CDraw::CalculateAspectRatio();
    CRGBA ColourTop;
    CRGBA ColourBottom;

    CFont::SetAlphaFade(255.0f);

    ColourTop.red = TopRed;
    ColourTop.green = TopGreen;
    ColourTop.blue = TopBlue;
    ColourTop.alpha = alpha;
    ColourBottom.red = BottomRed;
    ColourBottom.green = BottomGreen;
    ColourBottom.blue = BottomBlue;
    ColourBottom.alpha = alpha;

    float ViewWindow = CMaths::Tan(CDraw::GetFOV() * (PI / 360.0f));

    CameraSize(Scene.camera, NULL, ViewWindow, CDraw::GetAspectRatio());

    CVisibilityPlugins::SetRenderWareCamera(Scene.camera);

    RwCameraClear(Scene.camera, (RwRGBA *)&ColourTop, rwCAMERACLEARZ);

    if (!RsCameraBeginUpdate(Scene.camera))
        return false;

    CSprite2d::InitPerFrame();

    if (alpha != 0)
    {
        CSprite2d::DrawRect(CRect(0.0f, 0.0f, RsGlobal.screenWidth, RsGlobal.screenHeight), ColourBottom, ColourBottom,
                            ColourTop, ColourTop);
    }

    return true;
}

// ViewWindow's product is bracketed whole: without, cl loads the aspect ratio ahead of the fld and pushes it before the
// fptan (7 bytes). With it, Android's and the DWARF's form (the tangent in ViewWindow's initialiser, inlined at 1169)
// matches: cl folds the one-use float into CameraSize's argument past CalculateAspectRatio (fm-b5, #2808). libGTASA has
// one column on the line (1169:51, the multiply), which a bracket shifts like any other character
bool DoRWStuffStartOfFrame_Horizon(Int16 TopRed, Int16 TopGreen, Int16 TopBlue, Int16 BottomRed, Int16 BottomGreen,
                                   Int16 BottomBlue, Int16 alpha)
{
    // Accepted as the original's: UB, a bracket libGTASA's columns can't see
    // (maintainer, 2026-11-20, #3296; was FAKEMATCH #2808).
    // The whole-product bracket. libGTASA's one column on 1169 is the multiply at 51; with the
    // original's tab, Android's unbracketed text puts it at 49 and this bracket at 50, so nothing backs it. Without it
    // (or with `(CDraw::GetFOV()) *`, which would put the multiply at 51) it's 7 bytes off at +18
    float ViewWindow = CMaths::Tan((CDraw::GetFOV() * (PI / 360.0f)));

    CDraw::CalculateAspectRatio();

    CameraSize(Scene.camera, NULL, ViewWindow, CDraw::GetAspectRatio());

    CVisibilityPlugins::SetRenderWareCamera(Scene.camera);

    // RV: libGTASA declares CRGBA clearColor (DWARF line 1188, the sky-top colour mobile clears with); declared, it
    // calls PC's out-of-line CRGBA::CRGBA(r, g, b, a) (7170c0), and PC's function makes no such call (it clears with
    // gColourTop), so PC's source didn't have it
    RwCameraClear(Scene.camera, (RwRGBA *)&gColourTop, rwCAMERACLEARZ | rwCAMERACLEARSTENCIL);

    if (!RsCameraBeginUpdate(Scene.camera))
        return false;

    DefinedState();
    TheCamera.UpdateViewMatrix();

    CClouds::RenderSkyPolys();

    return true;
}

void PrintMetrics()
{
}

void DoRWStuffEndOfFrame()
{
    CDebug::DebugDisplayTextBuffer();

    FlushObrsPrintfs();

    RwCameraEndUpdate(Scene.camera);

    RsCameraShowRaster(Scene.camera);
}


RwBool PluginAttach()
{
    if (!RpWorldPluginAttach())
        return FALSE;

    if (!RpSkinPluginAttach())
        return FALSE;

    if (!RtAnimInitialize())
        return FALSE;

    if (!RpHAnimPluginAttach())
        return FALSE;

    if (!NodeNamePluginAttach())
        return FALSE;

    if (!CVisibilityPlugins::PluginAttach())
        return FALSE;

    if (!RpAnimBlendPluginAttach())
        return FALSE;

    if (!CTxdStore::PluginAttach())
        return FALSE;

    if (!RpMatFXPluginAttach())
        return FALSE;

    if (!RpUVAnimPluginAttach())
        return FALSE;

    if (!CCustomBuildingRenderer::PluginAttach())
        return FALSE;

    if (!CCarFXRenderer::RegisterPlugins())
        return FALSE;

    RpAnisotPluginAttach();

    if (!BreakablePluginAttach())
        return FALSE;

    if (!CCollisionPlugin::PluginAttach())
        return FALSE;

    if (!C2dEffect::PluginAttach())
        return FALSE;

    if (!PipelinePluginAttach())
        return FALSE;

    return TRUE;
}

void Terminate3D(void *param)
{
    CGame::ShutdownRenderWare();

    if (bGammaSaved)
    {
        IDirect3DDevice9 *pDevice = (IDirect3DDevice9 *)RwD3D9GetCurrentD3DDevice();
        if (pDevice)
            pDevice->SetGammaRamp(0, D3DSGR_CALIBRATE, &savedGamma);
        bGammaSaved = false;
    }

    RsRwTerminate();
}

RwCamera *NewTileRendererCB(RwCamera *camera, RwInt32 x, RwInt32 y, void *data)
{
    RwCamera *SaveCamera = Scene.camera;
    Scene.camera = camera;
    CDraw::CalculateAspectRatio();

    RpWorld *CamTileWorld = RpWorldAddCamera(Scene.world, Scene.camera);

    UInt8 alpha;
    CVisibilityPlugins::SetRenderWareCamera(Scene.camera);

    RwCameraClear(Scene.camera, (RwRGBA *)&gColourTop, rwCAMERACLEARZ | rwCAMERACLEARSTENCIL);

    RsCameraBeginUpdate(Scene.camera);

    gHorZ = CSprite::CalcHorizonCoors();

    if (gHorZ < 0.0f)
    {
        gColourTop.red = CTimeCycle::GetFogRed();
        gColourTop.green = CTimeCycle::GetFogGreen();
        gColourTop.blue = CTimeCycle::GetFogBlue();
        gColourTop.alpha = 255;
        gColourBottom.red = CTimeCycle::GetFogRed();
        gColourBottom.green = CTimeCycle::GetFogGreen();
        gColourBottom.blue = CTimeCycle::GetFogBlue();
        gColourBottom.alpha = 255;

        CSprite2d::DrawRect(CRect(0.0f, 0.0f, RsGlobal.screenWidth, RsGlobal.screenHeight), gColourBottom,
                            gColourBottom, gColourTop, gColourTop);
    }
    else if (gHorZ > RsGlobal.screenHeight)
    {
        gColourTop.red = CTimeCycle::GetSkyTopRed();
        gColourTop.green = CTimeCycle::GetSkyTopGreen();
        gColourTop.blue = CTimeCycle::GetSkyTopBlue();
gColourTop.alpha = 255;
        gColourBottom.red = CTimeCycle::GetSkyBottomRed();
        gColourBottom.green = CTimeCycle::GetSkyBottomGreen();
        gColourBottom.blue = CTimeCycle::GetSkyBottomBlue();
gColourBottom.alpha = 255;

        CSprite2d::DrawRect(CRect(0.0f, 0.0f, RsGlobal.screenWidth, gHorZ), gColourBottom, gColourBottom, gColourTop,
                            gColourTop);
    }
    else
    {
        if (y == 1)
        {
            gColourTop.red = CTimeCycle::GetSkyTopRed();
            gColourTop.green = CTimeCycle::GetSkyTopGreen();
            gColourTop.blue = CTimeCycle::GetSkyTopBlue();
gColourTop.alpha = 255;
            gColourBottom.red = CTimeCycle::GetSkyBottomRed();
            gColourBottom.green = CTimeCycle::GetSkyBottomGreen();
            gColourBottom.blue = CTimeCycle::GetSkyBottomBlue();
gColourBottom.alpha = 255;

            CSprite2d::DrawRect(CRect(0.0f, -RsGlobal.screenHeight, RsGlobal.screenWidth,
                                      gHorZ + 4.0f < RsGlobal.screenWidth ? gHorZ + 4.0f : RsGlobal.screenWidth),
                                gColourBottom, gColourBottom, gColourTop, gColourTop);
        }
        else
        {
            gColourTop.red = CTimeCycle::GetSkyTopRed();
            gColourTop.green = CTimeCycle::GetSkyTopGreen();
            gColourTop.blue = CTimeCycle::GetSkyTopBlue();
gColourTop.alpha = 255;
            gColourBottom.red = CTimeCycle::GetSkyBottomRed();
            gColourBottom.green = CTimeCycle::GetSkyBottomGreen();
            gColourBottom.blue = CTimeCycle::GetSkyBottomBlue();
gColourBottom.alpha = 255;

            CSprite2d::DrawRect(CRect(0.0f, 0.0f, RsGlobal.screenWidth,
                                      gHorZ + 4.0f < RsGlobal.screenWidth ? gHorZ + 4.0f : RsGlobal.screenWidth),
                                gColourBottom, gColourBottom, gColourTop, gColourTop);
        }

        gColourTop.red = CTimeCycle::GetFogRed();
        gColourTop.green = CTimeCycle::GetFogGreen();
        gColourTop.blue = CTimeCycle::GetFogBlue();
        gColourBottom.red = CTimeCycle::GetFogRed();
        gColourBottom.green = CTimeCycle::GetFogGreen();
        gColourBottom.blue = CTimeCycle::GetFogBlue();
    }

    DefinedState();

    RwCameraSetFarClipPlane(Scene.camera, CTimeCycle::GetFarClip());
    Scene.camera->fogPlane = CTimeCycle::GetFogStart();

    CMovingThings::Render_BeforeClouds();

    CClouds::Render();

    CRenderer::RenderRoads();

    CCoronas::RenderReflections();

    DefinedState();

    RwCameraSetFarClipPlane(Scene.camera, CTimeCycle::GetFarClip());
    Scene.camera->fogPlane = CTimeCycle::GetFogStart();

    RwRenderStateSet(rwRENDERSTATEFOGENABLE, (void *)TRUE);
    RwRenderStateSet(rwRENDERSTATEFOGTYPE, (void *)rwFOGTYPELINEAR);
    RwRenderStateSet(rwRENDERSTATEFOGCOLOR, (void *)RWRGBALONG(CTimeCycle::GetFogRed(), CTimeCycle::GetFogGreen(),
                                                               CTimeCycle::GetFogBlue(), 255));

    CRenderer::RenderEverythingBarRoads();

    DefinedState();

    CWaterLevel::RenderWater();

    // the function's statics in libGTASA's DWARF: gDegreeShadowZBufferFix (1993; was gBufferFixAmount, which is
    // RenderScene's) and smallestZUnit (1994), unused by mobile's code; PC reads them at 8cd4d8 and 8cd4d4
    static float gDegreeShadowZBufferFix = 2.0f;
    static float smallestZUnit = 1.0f / 16777216.0f;
    {
        float shadowZ = smallestZUnit * gDegreeShadowZBufferFix;
        float clipNearOld = RwCameraGetNearClipPlane(Scene.camera);
        float clipFarOld = RwCameraGetFarClipPlane(Scene.camera);
        float z = TheCamera.Cams[TheCamera.ActiveCam].Front.z;
        z = z > 0.0f ? 0.0f : -z;
        float n = (shadowZ + (shadowZ * 0.25f - shadowZ) * z) * (clipFarOld - clipNearOld);

        RwCameraSetNearClipPlane(Scene.camera, clipNearOld + n);
        RwCameraSetFarClipPlane(Scene.camera, clipFarOld + n);

        CShadows::UpdateStaticShadows();
        if (!CMirrors::bRenderingReflection)
            CShadows::RenderStaticShadows();
        if (!CMirrors::bRenderingReflection)
            CShadows::RenderStoredShadows();

        RwCameraSetNearClipPlane(Scene.camera, clipNearOld);
        RwCameraSetFarClipPlane(Scene.camera, clipFarOld);
    }

    CBirds::Render();
    CGlass::Render();
    CWaterCannons::Render();
    CSpecialFX::Render();
    CRopes::Render();
    CVehicleRecording::Render();

    if (CHeli::GetNumberOfHeliSearchLights() || CTheScripts::GetNumberOfSearchLights())
    {
        CHeli::Pre_SearchLightCone();
        CHeli::RenderAllHeliSearchLights();
        CTheScripts::RenderAllSearchLights();
        CHeli::Post_SearchLightCone();
    }

    CSkidmarks::Render();

    CWeaponEffects::Render();
    CPointLights::RenderFogEffect();
    CMovingThings::Render();

    g_fx.Render(TheCamera.m_pRwCamera, false);

    RwCameraEndUpdate(Scene.camera);

    RpWorldRemoveCamera(Scene.world, Scene.camera);

    Scene.camera = SaveCamera;

    return camera;
}

char *GetLevelSplashScreen(int32 level)
{
    static char *splashScreens[4] = {NULL, "splash1", "splash2", "splash3"};

    return splashScreens[level];
}

void LoadingScreen(const char *pMsg, const char *pMsg2, const char *pSplashName)
{
    if (pMsg)
        CLoadingScreen::SetLoadingBarMsg(pMsg, pMsg2);

    CLoadingScreen::NewChunkLoaded();
}

void PrintRwUsageInfo()
{
}

void MemoryCardVersionCheck()
{
}

void TheGame()
{
    printf("Into TheGame!!!\n");

    CTimer::Initialise();

    CGame::Initialise("DATA\\GTA.DAT");

    LoadingScreen("Starting Game", NULL, NULL);
}

void RenderScene()
{
    bool bUnderWater = CWeather::UnderWaterness > 0.0f;

    // statics of the function in libGTASA's DWARF (3278, 3283), not of the file; mobile's code doesn't use them
    static float gBufferFixAmount = 2.0f;
    static float smallestZUnit = 1.0f / 16777216.0f;

    RwRenderStateSet(rwRENDERSTATETEXTURERASTER, (void *)NULL);
    RwRenderStateSet(rwRENDERSTATEZTESTENABLE, (void *)FALSE);
    RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, (void *)FALSE);
    RwRenderStateSet(rwRENDERSTATEVERTEXALPHAENABLE, (void *)FALSE);

    if (CMirrors::TypeOfMirror == CMirrors::MIRTYPE_NONE)
    {
        CMovingThings::Render_BeforeClouds();
        CClouds::Render();
    }

    RwRenderStateSet(rwRENDERSTATEZTESTENABLE, (void *)TRUE);
    RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, (void *)TRUE);
    RwRenderStateSet(rwRENDERSTATESHADEMODE, (void *)rwSHADEMODEGOURAUD);

    DoRWRenderHorizon();

    CRenderer::RenderRoads();

    CCoronas::RenderReflections();

    CRenderer::RenderEverythingBarRoads();

    g_breakMan.Render(false);

    CRenderer::RenderFadingInUnderwaterEntities();

    if (!bUnderWater)
    {
        RwRenderStateSet(rwRENDERSTATECULLMODE, (void *)rwCULLMODECULLNONE);
        CWaterLevel::RenderWater();
        RwRenderStateSet(rwRENDERSTATECULLMODE, (void *)rwCULLMODECULLBACK);
    }

    CRenderer::RenderFadingInEntities();

    if (!CMirrors::bRenderingReflection)
    {
        float zFix = smallestZUnit * gBufferFixAmount;
        float clipNearOld = RwCameraGetNearClipPlane(Scene.camera);
        float lookDownAmount = TheCamera.Cams[TheCamera.ActiveCam].Front.z;
        lookDownAmount = lookDownAmount > 0.0f ? 0.0f : -lookDownAmount;
        float n = (zFix + (zFix * 0.25f - zFix) * lookDownAmount) * (RwCameraGetFarClipPlane(Scene.camera) - clipNearOld);

        RwCameraEndUpdate(Scene.camera);
        RwCameraSetNearClipPlane(Scene.camera, clipNearOld + n);
        RwCameraBeginUpdate(Scene.camera);

        CShadows::UpdateStaticShadows();
#if defined(GTA_FIXES)
        // Fix from SilentPatch (MIT, by Silent): the static and stored shadows are drawn with the alpha test off. PC
        // leaves it on, and the shadow functions set its reference to 0, so a pixel needs some alpha: the light patches
        // the fires and the pickups store (SHAD_TYPE_ADDITIVE) carry their light in the colour, with a brightness, the
        // vertices' alpha, of 0, so every pixel of them was thrown away and the glow on the ground never showed
        void *alphaTestFunction;
        RwRenderStateGet(rwRENDERSTATEALPHATESTFUNCTION, &alphaTestFunction);
        RwRenderStateSet(rwRENDERSTATEALPHATESTFUNCTION, (void *)rwALPHATESTFUNCTIONALWAYS);
        CShadows::RenderStaticShadows();
        CShadows::RenderStoredShadows();
        RwRenderStateSet(rwRENDERSTATEALPHATESTFUNCTION, alphaTestFunction);
#else
        CShadows::RenderStaticShadows();
        CShadows::RenderStoredShadows();
#endif

        RwCameraEndUpdate(Scene.camera);
        RwCameraSetNearClipPlane(Scene.camera, clipNearOld);
        RwCameraBeginUpdate(Scene.camera);
    }

    g_breakMan.Render(true);

    CPlantMgr::Render();

    RwRenderStateSet(rwRENDERSTATECULLMODE, (void *)rwCULLMODECULLNONE);

    if (CMirrors::TypeOfMirror == CMirrors::MIRTYPE_NONE)
    {
        CClouds::RenderBottomFromHeight();
        CWeather::RenderRainStreaks();
        CCoronas::RenderSunReflection();
    }

    if (bUnderWater)
    {
        RwRenderStateSet(rwRENDERSTATECULLMODE, (void *)rwCULLMODECULLNONE);
        CWaterLevel::RenderWater();
        RwRenderStateSet(rwRENDERSTATECULLMODE, (void *)rwCULLMODECULLBACK);
    }

    RenderStencilShadows();
}

void RenderDebugShit()
{
}

void RenderEffects()
{
    CBirds::Render();

    CSkidmarks::Render();

    CRopes::Render();

    CGlass::Render();

    CMovingThings::Render();

    CVisibilityPlugins::RenderReallyDrawLastObjects();

    CCoronas::Render();

    g_fx.Render(TheCamera.m_pRwCamera, false);

    CWaterCannons::Render();

    CWaterLevel::RenderWaterFog();

    CClouds::MovingFogRender();
    CClouds::VolumetricCloudsRender();

    if (CHeli::GetNumberOfHeliSearchLights() || CTheScripts::GetNumberOfSearchLights())
    {
        CHeli::Pre_SearchLightCone();
        CHeli::RenderAllHeliSearchLights();
        CTheScripts::RenderAllSearchLights();
        CHeli::Post_SearchLightCone();
    }

    CWeaponEffects::Render();

    if (CReplay::Mode != REPLAY_MODE_PLAYBACK && !CPad::GetPad(0)->IsDisabled())
        FindPlayerPed()->DrawTriangleForMouseRecruitPed();

    CSpecialFX::Render();
    CVehicleRecording::Render();

    CPointLights::RenderFogEffect();

    CRenderer::RenderFirstPersonVehicle();

    CPostEffects::Render();
}

// the scaled sizes go through SCALE_HUD_X and SCALE_HUD_Y: written out as `h / 2 + 170.0f * (h / 448.0f)`, cl does each sum's fiadd
// after the first argument's push, and the macro's brackets round the product put it where the original has it
#if defined(GTA_MP)
extern "C" void MpGameDrawUi(void);  // mp/client/src/game_bridge.cpp
#endif

void Render2dStuff()
{
    RwRenderStateSet(rwRENDERSTATEZTESTENABLE, (void *)FALSE);
    RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, (void *)FALSE);
    RwRenderStateSet(rwRENDERSTATEVERTEXALPHAENABLE, (void *)TRUE);
    RwRenderStateSet(rwRENDERSTATESRCBLEND, (void *)rwBLENDSRCALPHA);
    RwRenderStateSet(rwRENDERSTATEDESTBLEND, (void *)rwBLENDINVSRCALPHA);
    RwRenderStateSet(rwRENDERSTATEFOGENABLE, (void *)FALSE);

    RwRenderStateSet(rwRENDERSTATECULLMODE, (void *)rwCULLMODECULLNONE);

    CReplay::Display();

    CPopCycle::Display();

    CPickups::RenderPickUpText();

    if (TheCamera.m_WideScreenOn && !FrontEndMenuManager.m_PrefsUseWideScreen)
    {
        TheCamera.DrawBordersForWideScreen();
    }

    eWeaponType weaponType;
    CPed *pPed = FindPlayerPed();
    if (pPed)
        weaponType = pPed->GetWeapon()->m_eWeaponType;

    Int16 mode = TheCamera.Cams[TheCamera.ActiveCam].Mode;
    bool bFirstPersonWeapon = false;
    if (mode == CCam::MODE_SNIPER || mode == CCam::MODE_SNIPER_RUNABOUT || mode == CCam::MODE_ROCKETLAUNCHER ||
        mode == CCam::MODE_ROCKETLAUNCHER_RUNABOUT || mode == CCam::MODE_CAMERA ||
        mode == CCam::MODE_HELICANNON_1STPERSON)
        bFirstPersonWeapon = true;

    if ((weaponType == WEAPONTYPE_SNIPERRIFLE || weaponType == WEAPONTYPE_ROCKET) && bFirstPersonWeapon)
    {
        CRGBA black(0, 0, 0, 255);

        if (weaponType == WEAPONTYPE_ROCKET)
        {
            CSprite2d::DrawRect(CRect(0.0f, 0.0f, RsGlobal.screenWidth,
                                      HUD_CENTER_Y(ROCKET_SCOPE_CLEAR_TOP)),
                                black);
            CSprite2d::DrawRect(CRect(0.0f, RsGlobal.screenHeight / 2 + SCALE_HUD_Y(ROCKET_SCOPE_CLEAR_BOTTOM),
                                      RsGlobal.screenWidth, RsGlobal.screenHeight),
                                black);
        }
        else
        {
            CSprite2d::DrawRect(CRect(0.0f, 0.0f, RsGlobal.screenWidth,
                                      HUD_CENTER_Y(SNIPER_SCOPE_CLEAR_HALF_HEIGHT)),
                                black);
            CSprite2d::DrawRect(CRect(0.0f, RsGlobal.screenHeight / 2 + SCALE_HUD_Y(SNIPER_SCOPE_CLEAR_HALF_HEIGHT),
                                      RsGlobal.screenWidth, RsGlobal.screenHeight),
                                black);
        }
        CSprite2d::DrawRect(CRect(0.0f, 0.0f, RsGlobal.screenWidth / 2 - SCALE_HUD_X(SCOPE_CLEAR_HALF_WIDTH),
                                  RsGlobal.screenHeight),
                            black);
        CSprite2d::DrawRect(CRect(RsGlobal.screenWidth / 2 + SCALE_HUD_X(SCOPE_CLEAR_HALF_WIDTH), 0.0f,
                                  RsGlobal.screenWidth, RsGlobal.screenHeight),
                            black);
    }

    AudioEngine.DisplayRadioStationName();

    CHud::Draw();

    CSpecialFX::Render2DFXs();
    CUserDisplay::OnscnTimer.ProcessForDisplay();
    CMessages::Display(true);
    CDarkel::DrawMessages();
    CGarages::PrintMessages();
    RenderFontBuffer();
}

void drawMenu()
{
    if (FrontEndMenuManager.m_field5c)
        FrontEndMenuManager.DrawFrontEnd();
}

void Render2dStuffAfterFade()
{
    CHud::DrawAfterFade();

    CMessages::Display(false);
    RenderFontBuffer();
    CCredits::Render();
#if defined(GTA_MP)
    // mp/client: the chat, the kill feed, the players' names and the scores, over the fade too (a dead player
    // still reads the chat)
    MpGameDrawUi();
#endif
}

// libGTASA's DWARF declares MultiPlayerMapDatFiles (4739, no location), as Android's text does. With no parameters
// its DIE's place can't tell a removed static from a local (#3549). This exe has no table of map .dat names that an
// initialised static would leave (an uninitialised one cl drops too), so it's written as Android's unused local
void InitialiseGame()
{
    char *MultiPlayerMapDatFiles[8];

    version_number = 78;

    // Main.obj's copy of InitialiseFog (53d480) shows some code in Main.cpp called it, but an empty inline's call
    // leaves no bytes, so nothing shows where: this call may not be the original's, only one that gives its copy
    CDraw::InitialiseFog();

    CGame::Initialise("DATA\\GTA.DAT");

    AudioEngine.Restart();

    if (FrontEndMenuManager.WantsToLoad)
    {
        FrontEndMenuManager.m_WantsToRestartGame = true;
    }
}

void DoFade()
{
    if (TIMER_PAUSED)
        return;

    if (JustLoadedDontFadeInYet == true)
    {
        TimeStartedCountingForFade = CTimer::GetTimeInMilliseconds();
        JustLoadedDontFadeInYet = false;
    }

    if (StillToFadeOut == true)
    {
        if (CTimer::GetTimeInMilliseconds() - TimeStartedCountingForFade > TimeToStayFadedBeforeFadeOut)
        {
            StillToFadeOut = false;
            TheCamera.Fade(LOAD_FADE_IN_TIME, CCamera::FADE_IN);
            TheCamera.ProcessFade();
            TheCamera.ProcessMusicFade();
        }
        else
        {
            TheCamera.SetFadeColour(0, 0, 0);
            TheCamera.Fade(0.0f, CCamera::FADE_OUT);
            TheCamera.ProcessFade();
        }
    }

    if (CDraw::FadeValue != 0)
    {
        CRGBA FadeColour;
        Int32 FadeVal32 = CDraw::FadeValue;
        CRect ScreenRect;

        if (TheCamera.m_FadeTargetIsSplashScreen)
            FadeVal32 = 0;

        if (FadeVal32 == 0)
        {
            FadeColour.alpha = 0;
            FadeColour.blue = 0;
            FadeColour.green = 0;
            FadeColour.red = 0;
        }
        else
        {
            FadeColour.red = CDraw::FadeRed * FadeVal32 / FadeVal32;
            FadeColour.green = CDraw::FadeGreen * FadeVal32 / FadeVal32;
            FadeColour.blue = CDraw::FadeBlue * FadeVal32 / FadeVal32;
            FadeColour.alpha = FadeVal32 < 0 ? 0 : FadeVal32;
        }

        ScreenRect.left = -FADE_RECT_MARGIN;
        ScreenRect.right = RsGlobal.screenWidth + FADE_RECT_MARGIN;
        ScreenRect.top = -FADE_RECT_MARGIN;
        ScreenRect.bottom = RsGlobal.screenHeight + FADE_RECT_MARGIN;

        CSprite2d::DrawRect(ScreenRect, FadeColour);
    }
}

void FrontendIdle()
{
    CDraw::CalculateAspectRatio();
    CTimer::Update();
    CSprite2d::SetRecipNearClip();
    CSprite2d::InitPerFrame();
    CFont::InitPerFrame();
    CPad::UpdatePads();

    if (FrontEndMenuManager.m_field33)
        FrontEndMenuManager.m_field5c = true;

    FrontEndMenuManager.Process();

    if (RsGlobal.quit)
        return;

    AudioEngine.Service();

    float ViewWindow = CMaths::Tan(CDraw::GetFOV() * (PI / 360.0f));
    CameraSize(Scene.camera, NULL, ViewWindow, CDraw::GetAspectRatio());
    CVisibilityPlugins::SetRenderWareCamera(Scene.camera);
    RwCameraClear(Scene.camera, (RwRGBA *)&gColourTop, rwCAMERACLEARZ);
    if (!RsCameraBeginUpdate(Scene.camera))
        return;

    DefinedState();

    drawMenu();

    SecuromStateDisplay();

    DoFade();
    Render2dStuffAfterFade();
    RenderFontBuffer();
    DoRWStuffEndOfFrame();
}

void Idle(void *param)
{
#if defined(GTA_FIXES)
    // A fix of PC's own frame pacing (#4932, GTA_FIXES: docs/decompiling.md). GetCurrentTimeInMilleseconds is the time
    // since the last CTimer::Update, not a clock, so PC's test below compares it with the previous frame's length:
    // after a long frame it passes at once (the unsigned difference wraps), after a short one it waits that frame's
    // length and MIN_FRAME_TIME more. The frames alternate, 1 ms and 15 ms with the frame limiter off (the follow
    // camera then jumps 6 cm back and forth each frame, as its time step goes 0.05 and 0.75), 33 and 47 ms with it
    // on (25 fps, not 30). Here there's no wait: the main loop (osw.cpp's, osw_linux.cpp's WaitForFrameLimit) starts
    // the frames at the menu's frame limit on a real clock, or at once when it's uncapped
#else
    static uint32 lastTickTime;
    uint32 timeNow = CTimer::GetCurrentTimeInMilleseconds();

    while (CTimer::GetCurrentTimeInMilleseconds() - lastTickTime < MIN_FRAME_TIME)
        ;
    lastTickTime = CTimer::GetCurrentTimeInMilleseconds();
#endif

    CTimer::Update();

    CSprite2d::InitPerFrame();
    CFont::InitPerFrame();

    CPointLights::InitForFrame();

    CGame::Process();

    AudioEngine.Service();

    SetLightsWithTimeOfDayColour(Scene.world);

    if (param == NULL)
        return;

    if (!FrontEndMenuManager.m_field5c && TheCamera.GetScreenFadeStatus() != DARK_SCREEN)
    {
        RwV2d pos;
        pos.x = RsGlobal.screenWidth * 0.5f;
        pos.y = RsGlobal.screenHeight * 0.5f;
        RsMouseSetPos(&pos);

        CRenderer::ConstructRenderList();

        CRenderer::PreRender();
        CWorld::ProcessPedsAfterPreRender();

        g_realTimeShadowMan.Update();

        CMirrors::BeforeMainRender();

        if (CWeather::LightningFlash)
        {
            CTimeCycle::SetFogRed(255);
            CTimeCycle::SetFogGreen(255);
            CTimeCycle::SetFogBlue(255);
            if (!DoRWStuffStartOfFrame_Horizon(255, 255, 255, 255, 255, 255, 255))
                return;
        }
        else
        {
            if (!DoRWStuffStartOfFrame_Horizon(
                    CTimeCycle::m_CurrentColours.m_nSkyTopRed, CTimeCycle::m_CurrentColours.m_nSkyTopGreen,
                    CTimeCycle::m_CurrentColours.m_nSkyTopBlue, CTimeCycle::m_CurrentColours.m_nSkyBottomRed,
                    CTimeCycle::m_CurrentColours.m_nSkyBottomGreen, CTimeCycle::m_CurrentColours.m_nSkyBottomBlue, 255))
                return;
        }

        DefinedState();

        RwCameraSetFarClipPlane(Scene.camera, CTimeCycle::GetFarClip());
        Scene.camera->fogPlane = CTimeCycle::GetFogStart();

        CMirrors::RenderMirrorBuffer();

        RenderScene();

        CVisibilityPlugins::RenderWeaponPedsForPC();
        CVisibilityPlugins::ResetWeaponPedsForPC();

        RenderEffects();

        if ((TheCamera.GetBlurType() == 0 || TheCamera.GetBlurType() == 2) && TheCamera.m_ScreenReductionPercentage > 0.0f)
            TheCamera.SetMotionBlurAlpha(150);

        TheCamera.RenderMotionBlur();

        Render2dStuff();
    }
    else
    {
        CDraw::CalculateAspectRatio();
        CameraSize(Scene.camera, NULL, CMaths::Tan(CDraw::GetFOV() * (PI / 360.0f)), CDraw::GetAspectRatio());
        CVisibilityPlugins::SetRenderWareCamera(Scene.camera);
        RwCameraClear(Scene.camera, (RwRGBA *)&gColourTop, rwCAMERACLEARZ);
        if (!RsCameraBeginUpdate(Scene.camera))
            return;
    }

    drawMenu();

    RwRenderStateSet(rwRENDERSTATETEXTURERASTER, (void *)NULL);
    DoFade();

    Render2dStuffAfterFade();
    CCredits::Render();

    DoRWStuffEndOfFrame();
}

RsEventStatus AppEventHandler(RsEvent event, void *param)
{
    switch (event)
    {
    case rsINITIALIZE:
        CGame::InitialiseOnceBeforeRW();
        return RsInitialize() ? rsEVENTPROCESSED : rsEVENTERROR;

    case rsCAMERASIZE:
    {
        float ViewWindow = CMaths::Tan(CDraw::GetFOV() * (PI / 360.0f));
        CameraSize(Scene.camera, (RwRect *)param, ViewWindow, DEFAULT_ASPECTRATIO);
        return rsEVENTPROCESSED;
    }

    case rsRWINITIALIZE:
    {
        RwBool rt = Initialise3D(param);
        return rt ? rsEVENTPROCESSED : rsEVENTERROR;
    }

    case rsRWTERMINATE:
        Terminate3D(param);
        return rsEVENTPROCESSED;

    case rsTERMINATE:
        CGame::FinalShutdown();
        return rsEVENTPROCESSED;

    case rsPLUGINATTACH:
        return PluginAttach() ? rsEVENTPROCESSED : rsEVENTERROR;

    case rsINPUTDEVICEATTACH:
        AttachInputDevices();
        return rsEVENTPROCESSED;

    case rsIDLE:
        Idle(param);
        return rsEVENTPROCESSED;

    case rsFRONTENDIDLE:
        FrontendIdle();
        return rsEVENTPROCESSED;

    case rsACTIVATE:
        return rsEVENTPROCESSED;

    default:
        return rsEVENTNOTPROCESSED;
    }
}
