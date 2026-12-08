#include <windows.h>
#include <prerelease/ddraw.h>
#include <prerelease/dsound.h>
#include <prerelease/evcode.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <rwcore.h>
#include <rwplcore.h>
#include <stdio.h>
#if defined(GTA_PORT)
#include "../../RenderWare/driver/common/portcpu.h"
#endif
// Direct3D 9 (the DirectX 9.0b SDK's), ahead of <initguid.h> below so that its IIDs are only declared
#include "../../../deps/dx90bsdk/sdk/Include/d3d9.h"

// the original's file works out Camera.h and handlingMgr.h's constants at startup (855f00-855fa0, #383); Camera.h first
// for MIN_HORIZONTAL_ACCEL's place among them
#include "../Core/Camera.h"
#include "GameState.h"
#include "osw.h"
#include "win.h"
#include "../skeleton/skeleton.h"
#include "../skeleton/platform.h"
#include "../Core/controllerconfig.h"
#include "../Core/Pad.h"
// libGTASA's line table for osw.cpp names Ped.h
#include "../Peds/Ped.h"
#include "../FrontEnd/Frontend.h"
#include "../FrontEnd/loadingscreen.h"
#if defined(GTA_MP)
#include "mp_client.h"  // mp/client (mp/README.md)
#include "../Core/Timer.h"
static bool mpSkipChar;      // the key that opened the chat isn't its first letter
static bool mpPointerShown;  // a display script's menu has the pointer
static bool MpServed();
#endif
#include "../RwStuff/MemoryMgr.h"
#include "../RwStuff/setup.h"
#include "../SaveLoad/pcsave.h"
#include "../Text/text.h"
#include "../Core/FileMgr.h"
#include "../Core/Game.h"
#include "../Control/cheat.h"
#include "../Audio/AudioEngine.h"
#include "../Audio/AEAudioHardware.h"
#include "../Animation/CutsceneMgr.h"
#include "../Control/replay.h"
// The DirectX 9.0b SDK's strmif.h (#3339's way to deps): its one EXTERN_GUID, IID_IAMFilterGraphCallback, is defined
// wherever it's included (selectany, with or without <initguid.h>), and the original's file has it ahead of its
// MAX_HORIZ_MOUSE_ACCEL (874738). After the game's headers, as the precompiled header writes the file's data last
// defined first. Nothing reads it
#include "../../../deps/dx90bsdk/sdk/Include/strmif.h"
// The original's file defines control.h's 18 GUIDs and uuids.h's 370 (ksuuids.h's among them) at 872ef8-874738,
// between its AppClassName string and IID_IAMFilterGraphCallback, in its .rdata's run: the DirectX 9.0b SDK's
// control.h and uuids.h read under INITGUID after strmif.h give exactly those, in that order (cl writes the last
// defined first, so control.h's come last), and uuids.h leaves out its DirectDraw GUIDs as ddraw.h came in first.
// strmiids.lib has the same GUIDs, which LINK would pull and put among the libraries' data
#include <initguid.h>
#include "../../../deps/dx90bsdk/sdk/Include/control.h"
#include "../../../deps/dx90bsdk/sdk/Include/uuids.h"

#include "../Renderer/PostEffects.h"

// The file's constants are win.h's (the dialog, the video modes, DirectX and Windows versions, key bits) and
// WinUser.h's. Left bare on purpose (#4452): CPUID's registers and leaves; the local text and path buffers; Windows'
// own version numbers; the waits in milliseconds, each used once (the single-instance check's 50 tries 100 ms apart,
// the restart's 30 s, the media control's 10 ms); the pads' axis scale (0.0005f, 1 / JOYSTICK_AXIS_RANGE) and dead
// zone; CGamma's ramp; the 32-bit images and pixels written; and 1000 ms a second.

// The file's .bss (c8cf68-c92164). Under the precompiled header its plain globals come out in the reverse of the order
// they're first touched, so they're defined here, ahead of the code, from the original's last (c92118) to its first
// (c8cf68); the header constants, gamma and AllValidWinJoys follow them
RwBool bMultipleMonitors; // real name unknown: named from its use in psSelectDevice (was unk_c92118)
// real name unknown: nothing refers to them, named from their place (was unk_c9210c)
RwUInt32 oswUnreferencedWords[3];
RwUInt32 dwTimeStampLow; // real name unknown: named from its use in psSelectDevice (was unk_c92108)
RwUInt32 dwTimeStampHigh; // real name unknown: named from its use in psSelectDevice (was unk_c92104)
RwUInt32 oswUnreferencedWord2; // real name unknown: nothing refers to it, named from its place (was unk_c92100)
static RwBool multiMonitor;
RwUInt32 oswUnreferencedWord1; // real name unknown: nothing refers to it, named from its place (was unk_c920f8)
// Android has these as GsubSysInfo, GnumSubSystems (not a monitor count, in spite of its label) and GcurSel
RwInt32 uiAdapter;
RwInt32 monitorCount;
// real name unknown: named from its use in WinMain's message loop and isForegroundWindow (was unk_c920ec)
RwBool bWindowActive;
RwBool bRWInitialised;
IUnknown *videoFilter;
IVideoWindow *videoWindow;
IMediaEventEx *mediaEvent;
IMediaControl *mediaControl;
IUnknown *graphBuilder;
extern "C"
{
char **arrayOfVideomode;
}
RwBool dontCreateVideoPlayer;
bool8 bGammaSaved; // real name unknown: named from its use in CGamma::setGamma (was unk_c920c8)
// libGTASA's int PC_Scratch[16384] (osw.cpp:142); PC's is 16384 bytes (c8e0c8-c920c8, MemoryMgr's scratch heap over it
// is that long), so 4096 ints. The bytes can't tell this from a byte array of 16384: Android's indices at four sites
// (Renderer's &PC_Scratch[24] and [8192], ClothesBuilder's [1024], entryexits' [256]) are PC's BYTE offsets, as a byte
// array with Android's text gives, while CollisionPlugin reads PC_Scratch[0] and [8] as ints (aud19)
int32 PC_Scratch[4096];
extern "C"
{
D3DGAMMARAMP gammaTable;
D3DGAMMARAMP savedGamma;
}
uint32 gGameState;
RwSubSystemInfo subsystemInfo[MAX_SUBSYSTEMS];
float padY1;
float padX1;
float padY2;
float padX2;
psGlobalType PsGlobal;
// real name unknown: named from its use in psInitialize (ddrawGetAvailableVidMem) (was unk_c8cf84)
DWORD dwAvailVideoMemory;
// real name unknown: named from its use in psInitialize (ddrawGetAvailableVidMem) (was unk_c8cf80)
RwUInt32 dwTotalVideoMemory;
#if defined(GTA_PORT)
// MEMORYSTATUS's fields are SIZE_T, which a 64-bit build has 64 bits wide (#4471)
SIZE_T dwAvailVirtualMemory;
SIZE_T dwTotalVirtualMemory;
SIZE_T dwAvailPhysMemory;
SIZE_T dwTotalPhysMemory;
#else
DWORD dwAvailVirtualMemory;
DWORD dwTotalVirtualMemory;
DWORD dwAvailPhysMemory;
DWORD dwTotalPhysMemory;
#endif
extern "C"
{
DWORD DXVersion;
}
int windowsVersion;

// osw.cpp's .data (8d6214-8d624c), in the original's order
int nCodeCheckEnabled = 32; // real name unknown: named from its use in CheckCodeSum (was unk_8d6214)
RwBool videoModeNotSelected = TRUE;
RwBool ForegroundApp = TRUE;
static RwInt32 GcurSelVM = -1;
extern "C" char *AppClassName = "Grand theft auto San Andreas";
RwMemoryFunctions memFuncs = {CMemoryMgr::Malloc, CMemoryMgr::Free, CMemoryMgr::Realloc, CMemoryMgr::Calloc};
// real name unknown: named from GetCPUVendor, which cpuid fills (was cpuVendor)
extern "C" char cpuVendor[16] = "UnknownVendr";
RwInt32 nVideoModeListSubSystem = -1; // real name unknown: named from its use in FreeVideoModeList (was unk_8d6248)

#define PSDINPUT ((LPDIRECTINPUT8A)PSGLOBAL(m_field18))
#define PSMOUSE ((LPDIRECTINPUTDEVICE8A)PSGLOBAL(m_field1c))

// TxdLoad.cpp's, which the texture loader reads (#4819: under the name it's defined by, as the original's object asked
// for it)
extern bool AnisoAvailable;

CGamma gamma;

#include <new>

// after the constructor, which its static initialiser (855fd0) inlines
CJoySticks AllValidWinJoys;

// the filter graph manager as uuids.h names the GUID the original reads (873ee8): CLSID_FilgraphManager has the same
// value, at 874668
extern "C" const CLSID CLSID_FilterGraph;
extern "C" const GUID IID_IGraphBuilder;
extern "C" const GUID IID_IMediaSeeking;
extern "C" const GUID IID_IMediaControl;
extern "C" const GUID IID_IMediaEventEx;
extern "C" const GUID IID_IVideoWindow;

struct IGraphBuilderSlots : public IUnknown
{
    virtual void __stdcall slot3() = 0;
    virtual void __stdcall slot4() = 0;
    virtual void __stdcall slot5() = 0;
    virtual void __stdcall slot6() = 0;
    virtual void __stdcall slot7() = 0;
    virtual void __stdcall slot8() = 0;
    virtual void __stdcall slot9() = 0;
    virtual void __stdcall slot10() = 0;
    virtual void __stdcall slot11() = 0;
    virtual void __stdcall slot12() = 0;
    virtual HRESULT __stdcall RenderFile(LPCWSTR lpcwstrFile, LPCWSTR lpcwstrPlayList) = 0;
};

#include "../Core/Main.h"

// PC-only function with no name or use in any source (was FAKEMATCH #2950; closed as unimprovable, maintainer
// 2026-11-19)
// GetFirstByte is the copy of a thiscall getter of an unknown class's first byte (`mov al, [ecx]`),
// among osw.cpp's header inline copies, which nothing in the exe calls. Without the class it's a free function with its
// invented name, and `__fastcall` passes its object in ecx as `this` would be. Not one of Android's first-byte getters:
// those of plain classes are all placed elsewhere (506d80, 53ed40, 4102f0, 407320), so it's a PC-only class's
// (journal 2026-11-18-2144).
// real name unknown: named from what it does (PC only); nothing calls it (was sub_744DC0)
char __fastcall GetFirstByte(const char *p)
{
    return *p;
}

// libGTASA defines this in osw.cpp (:315, after CJoySticks' constructor), as Android does (:130), and exports it as a
// strong symbol, so it isn't `inline`. PC's osw.cpp has its own functions around it: the original's code for it (744dd0)
// comes between GetFirstByte's (744dc0) and OpenSettingsRegistryKey's (744df0), so the body is here, ahead of the
// constructor
void CJoySticks::ClearJoyInfo(int JoyNumber)
{
    JoyStickNum[JoyNumber].wDeviceID = 0;
    JoyStickNum[JoyNumber].bJoyAttachedToPort = false;
    JoyStickNum[JoyNumber].bZAxisPresent = false;
    JoyStickNum[JoyNumber].bZRotPresent = false;
}

HKEY OpenSettingsRegistryKey() // real name unknown: named from what it does (PC only) (was sub_744DF0)
{
    HKEY game = NULL;
    HKEY software = NULL;
    HKEY company = NULL;
    DWORD disposition;

    if (RegOpenKeyExA(HKEY_CURRENT_USER, "SOFTWARE", 0, KEY_READ | KEY_WRITE, &software) == ERROR_SUCCESS &&
        RegCreateKeyExA(software, "Rockstar North Ltd", 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &company, &disposition) ==
            ERROR_SUCCESS)
    {
        RegCreateKeyExA(company, "GTA:San Andreas", 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &game, &disposition);
    }

    if (software)
    {
        RegCloseKey(software);
    }

    if (company)
    {
        RegCloseKey(company);
    }

    return game;
}

// real name unknown: named from what it does (PC only) (was sub_744EA0)
LONG ReadRegistryValue(const char *name, void *data, DWORD *type, DWORD size)
{
    HKEY key = OpenSettingsRegistryKey();

    if (key)
    {
        LONG result = RegQueryValueExA(key, name, NULL, type, (LPBYTE)data, &size);

        RegCloseKey(key);

        return result;
    }

    return -1;
}

// real name unknown: named from what it does (PC only) (was sub_744EE0)
LONG WriteRegistryString(const char *name, const char *value)
{
    HKEY key = OpenSettingsRegistryKey();

    if (key)
    {
        LONG result = RegSetValueExA(key, name, 0, REG_SZ, (const BYTE *)value, (DWORD)strlen(value) + 1);

        RegCloseKey(key);

        return result;
    }

    return -1;
}

// real name unknown: named from what it does (PC only) (was sub_744F30)
LONG WriteRegistryDword(const char *name, DWORD value)
{
    HKEY key = OpenSettingsRegistryKey();

    if (key)
    {
        LONG result = RegSetValueExA(key, name, 0, REG_DWORD, (const BYTE *)&value, sizeof(value));

        RegCloseKey(key);

        return result;
    }

    return -1;
}

void CreateDirectoryIfMissing(const char *path) // real name unknown: named from what it does (PC only) (was sub_744F70)
{
    HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                              FILE_FLAG_BACKUP_SEMANTICS | FILE_ATTRIBUTE_NORMAL, NULL);

    if (file == INVALID_HANDLE_VALUE)
    {
        CreateDirectoryA(path, NULL);
    }
    else
    {
        CloseHandle(file);
    }
}

char *InitUserDirectories()
{
    // the original has these after the file's .bss, each 8-aligned, as a function's statics are
    static char gUserTracksDir[256]; // real name unknown: named from its use here (was unk_c92168)
    static char gGalleryDir[256]; // real name unknown: named from its use here (was unk_c92268)
    static char gUserFilesDir[256]; // real name unknown: named from its use here (was unk_c92368)
    HKEY key = NULL;
    DWORD size;
    DWORD type;

    if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Shell Folders", 0, KEY_READ,
                      &key) == ERROR_SUCCESS)
    {
        size = sizeof(gUserFilesDir);

        if (RegQueryValueExA(key, "Personal", NULL, &type, (LPBYTE)gUserFilesDir, &size) == ERROR_SUCCESS)
        {
            HANDLE file;

            RegCloseKey(key);

            strcat(gUserFilesDir, "\\GTA San Andreas User Files");

            file = CreateFileA(gUserFilesDir, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS | FILE_ATTRIBUTE_NORMAL, NULL);

            if (file == INVALID_HANDLE_VALUE)
            {
                CreateDirectoryA(gUserFilesDir, NULL);
            }
            else
            {
                CloseHandle(file);
            }

            strcpy(gGalleryDir, gUserFilesDir);
            strcat(gGalleryDir, "\\Gallery");

            file = CreateFileA(gGalleryDir, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS | FILE_ATTRIBUTE_NORMAL, NULL);

            if (file == INVALID_HANDLE_VALUE)
            {
                CreateDirectoryA(gGalleryDir, NULL);
            }
            else
            {
                CloseHandle(file);
            }

            strcpy(gUserTracksDir, gUserFilesDir);
            strcat(gUserTracksDir, "\\User Tracks");

            file = CreateFileA(gUserTracksDir, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS | FILE_ATTRIBUTE_NORMAL, NULL);

            if (file == INVALID_HANDLE_VALUE)
            {
                CreateDirectoryA(gUserTracksDir, NULL);
            }
            else
            {
                CloseHandle(file);
            }

            return gUserFilesDir;
        }

        RegCloseKey(key);
    }

    strcpy(gUserFilesDir, "data");

    return gUserFilesDir;
}

void psWindowSetText(const RwChar *text)
{
    SetWindowTextA((HWND)PSGLOBAL(m_field0), text);
}

void psErrorMessage(const RwChar *message)
{
    MessageBoxA(NULL, message, RsGlobal.appName, MB_ICONERROR | MB_TASKMODAL | MB_TOPMOST);
}

void psWarningMessage(const RwChar *message)
{
    MessageBoxA(NULL, message, RsGlobal.appName, MB_ICONWARNING | MB_TASKMODAL | MB_TOPMOST);
}

RwBool psCameraBeginUpdate(RwCamera *pCamera)
{
    if (!RwCameraBeginUpdate(Scene.camera))
    {
        RsEventHandler(rsACTIVATE, (void *)FALSE);

        return FALSE;
    }

    return TRUE;
}

#if defined(GTA_FIXES)
int32 GetFrameLimit();  // Frontend_PC.cpp's: the menu's frame limit, 0 uncapped (#4932)

// The frame limit's wait (#4932, GTA_FIXES; PC's is the main loop's test of CTimer's time since its last update and
// Idle's MIN_FRAME_TIME, which together make frames of 33 and 47 ms, or 1 and 15 ms with the limiter off): each frame
// starts 1000 / limit ms after the one before, on QueryPerformanceCounter, sleeping to the last millisecond or two
// and spinning through those. A frame later than that by more than a frame starts the count again, so a long frame
// isn't followed by a burst of short ones. Uncapped: no wait. A replay's playback and a dance's or lowrider's beat
// keep PC's 30 at most, as PC's limiter does with the limiter off
static void WaitForFrameLimit()
{
    static LARGE_INTEGER frequency;
    static LONGLONG next;
    LARGE_INTEGER now;
    int32 limit = GetFrameLimit();

    if ((limit == 0 || limit > RsGlobal.maxFPS) &&
        (CReplay::Mode == REPLAY_MODE_PLAYBACK || AudioEngine.IsBeatInfoPresent()))
        limit = RsGlobal.maxFPS;
    QueryPerformanceCounter(&now);
    if (limit <= 0)
    {
        next = 0;
        return;
    }
    if (frequency.QuadPart == 0)
    {
        QueryPerformanceFrequency(&frequency);
        timeBeginPeriod(1);  // Sleep to the millisecond, not the scheduler's 15.6 ms
    }
    LONGLONG period = frequency.QuadPart / limit;
    if (next == 0 || now.QuadPart - next > period)
        next = now.QuadPart;
    for (;;)
    {
        QueryPerformanceCounter(&now);
        LONGLONG left = next - now.QuadPart;
        if (left <= 0)
            break;
        LONGLONG ms = left * 1000 / frequency.QuadPart;
        if (ms >= 2)
            Sleep((DWORD)(ms - 1));
    }
    next += period;
}
#endif

void psCameraShowRaster(RwCamera *camera)
{
#if defined(GTA_FIXES)
    // the limit is kept by WaitForFrameLimit (#4932): vsync only for the loading screens, as with PC's limiter off
    if (CLoadingScreen::IsActive())
#else
    if (FrontEndMenuManager.m_PrefsFrameLimiter || CLoadingScreen::IsActive())
#endif
    {
        RwCameraShowRaster(camera, PSGLOBAL(m_field0), rwRASTERFLIPWAITVSYNC);
    }
    else
    {
        RwCameraShowRaster(camera, PSGLOBAL(m_field0), 0);
    }
}

RwUInt32 psTimer()
{
    TIMECAPS caps;
    RwUInt32 time;

    timeGetDevCaps(&caps, sizeof(caps));
    timeBeginPeriod(caps.wPeriodMin);
    time = timeGetTime();
    timeEndPeriod(caps.wPeriodMin);

    return time;
}

// here, after psTimer, as the original has it (7452b0, ahead of psMouseSetVisibility): cl lists a function's imports
// after it, so defined here osw.cpp asks for GetWindowRect between MessageBoxA and ShowCursor, the original's IAT
// order (#3736)
#if defined(GTASA_RENDER_SETS)
// modern.py --link's renderers (tools/modernrender.py): the one in use
extern "C" const char *PortRenderSetSelected();

// The clang-built exe's OpenGL (and RWMBR's other renderers, #4725): no D3D9 front buffer to read. The camera raster's
// pixels instead, which RWMBR's camera lock reads back from the frame being drawn (as D3D9's X8R8G8B8, #4579), as the
// Linux port's psGrabScreen (port/linux/platform/osw_linux.cpp) takes them
static RwImage *GrabCameraRaster(RwCamera *camera)
{
    RwRaster *raster = camera ? RwCameraGetRaster(camera) : NULL;
    RwImage *image;

    if (raster == NULL || RwRasterGetWidth(raster) <= 0 || RwRasterGetHeight(raster) <= 0)
        return NULL;
    image = RwImageCreate(RwRasterGetWidth(raster), RwRasterGetHeight(raster), 32);
    if (image == NULL)
        return NULL;
    RwImageAllocatePixels(image);
    if (!RwImageSetFromRaster(image, raster))
    {
        RwImageDestroy(image);
        return NULL;
    }
    return image;
}
#endif

RwImage *psGrabScreen(RwCamera *camera)
{
    IDirect3DDevice9 *device = (IDirect3DDevice9 *)RwD3D9GetCurrentD3DDevice();
    D3DDISPLAYMODE mode;
    IDirect3DSurface9 *surface;
    D3DLOCKED_RECT locked;
    RECT rect;
    RwImage *image;

#if defined(GTASA_RENDER_SETS)
    if (strcmp(PortRenderSetSelected(), "d3d9") != 0)
        return GrabCameraRaster(camera);
#endif

    device->GetDisplayMode(0, &mode);
    device->CreateOffscreenPlainSurface(mode.Width, mode.Height, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &surface, NULL);
    device->GetFrontBufferData(0, surface);

    if (!PSGLOBAL(fullScreen))
    {
        GetWindowRect((HWND)PSGLOBAL(m_field0), &rect);
        mode.Width = rect.right - rect.left;
        mode.Height = rect.bottom - rect.top;
        surface->LockRect(&locked, &rect, D3DLOCK_READONLY);
    }
    else
    {
        surface->LockRect(&locked, NULL, D3DLOCK_READONLY);
    }

    image = RwImageCreate(mode.Width, mode.Height, 32);

    if (image)
    {
        RwImageAllocatePixels(image);

        RwUInt8 *dst = image->cpPixels;

        for (UINT y = 0; y < mode.Height; y++)
        {
            RwUInt8 *src = (RwUInt8 *)locked.pBits;

            for (UINT x = 0; x < mode.Width; x++)
            {
                dst[0] = src[2];
                dst[1] = src[1];
                dst[2] = src[0];
                dst[3] = 255;
                dst += 4;
                src += 4;
            }

            locked.pBits = (RwUInt8 *)locked.pBits + locked.Pitch;
        }
#if defined(GTA_FIXES)
        // Fix from SilentPatch (MIT, by Silent): the copy of the front buffer is unlocked and released. PC returns
        // with the surface still locked and never releases it, so every grab (a photo with the camera, the gallery's
        // JPegCompressScreen; a screenshot, RwGrabScreen) leaked a system-memory surface of the display mode's size
        // (8 MB at 1920x1080)
        surface->UnlockRect();
        surface->Release();
#endif
        return image;
    }

#if defined(GTA_FIXES)
    // Fix from SilentPatch (MIT, by Silent): released when there's no image too
    surface->UnlockRect();
    surface->Release();
#endif
    return NULL;
}

void psMouseSetVisibility(RwBool visible)
{
    ShowCursor(visible);
}

void psMouseSetPos(RwV2d *pos)
{
    POINT point;
    POINT lastPos;

#if defined(GTA_MP)
    // mp/client: the pointer of a display script's menu is the player's to move (the game puts it back at the
    // middle of the window every frame of play, Main.cpp's Idle), and a window that is away has none to move
    if (MpClientPointing() || (MpServed() && !ForegroundApp))
        return;
#endif

    point.x = (LONG)pos->x;
    point.y = (LONG)pos->y;

    ClientToScreen((HWND)PSGLOBAL(m_field0), &point);
    SetCursorPos(point.x, point.y);

    lastPos.x = (LONG)pos->x;
    lastPos.y = (LONG)pos->y;

    PSGLOBAL(lastMousePos).x = (RwReal)lastPos.x;
    PSGLOBAL(lastMousePos).y = (RwReal)lastPos.y;
}

RwChar *psPathnameCreate(const RwChar *srcBuffer)
{
    RwChar *dstBuffer;
    RwChar *charToConvert;

    dstBuffer = (RwChar *)CMemoryMgr::Malloc(rwstrlen(srcBuffer) + 1, 0);

    if (dstBuffer)
    {
        rwstrcpy(dstBuffer, srcBuffer);

        while ((charToConvert = rwstrchr(dstBuffer, '/')))
        {
            *charToConvert = '\\';
        }
    }

    return dstBuffer;
}

void psPathnameDestroy(RwChar *buffer)
{
    if (buffer)
    {
        RwFree(buffer);
    }
}

RwChar psPathGetSeparator()
{
    return '\\';
}

RwMemoryFunctions *psGetMemoryFunctions()
{
    return &memFuncs;
}

RwBool psInstallFileSystem()
{
    return TRUE;
}

RwBool psNativeTextureSupport()
{
    return RwD3D9DeviceSupportsDXTTexture();
}

void psDebugMessageHandler(RwDebugType type, const RwChar *str)
{
    OutputDebugStringA(str);
    OutputDebugStringA("\n");
}

HWND InitInstance(HANDLE instance)
{
    RECT rect;

    rect.top = 0;
    rect.left = 0;
    rect.right = RsGlobal.screenWidth;
    rect.bottom = RsGlobal.screenHeight;

    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);

    return CreateWindowExA(0, AppClassName, RsGlobal.appName, WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                           rect.right - rect.left, rect.bottom - rect.top, NULL, NULL, (HINSTANCE)instance, NULL);
}

HRESULT ddrawGetAvailableVidMem(LPDWORD total, LPDWORD available)
{
    LPDIRECTDRAW7 ddraw;
    DDSCAPS2 caps;
    HRESULT hr;

#if defined(GTA_PORT) && defined(_WIN64)
    // the ports' (#4900): DirectDrawCreateEx from DDRAW.DLL at run time, as GetDirectXVersion gets it, so that x64
    // links no ddraw.lib (Windows SDK 7.0A/7.1, VS2010's, and the DirectX SDK have no x64 one)
    typedef HRESULT(WINAPI * DirectDrawCreateExFunc)(GUID *, void **, REFIID, IUnknown *);
    HINSTANCE ddrawDll = LoadLibraryA("DDRAW.DLL");
    DirectDrawCreateExFunc create;

    if (!ddrawDll)
    {
        return E_FAIL;
    }

    create = (DirectDrawCreateExFunc)GetProcAddress(ddrawDll, "DirectDrawCreateEx");
    hr = create ? create(NULL, (void **)&ddraw, IID_IDirectDraw7, NULL) : E_FAIL;

    if (FAILED(hr))
    {
        FreeLibrary(ddrawDll);
        return hr;
    }
#else
    hr = DirectDrawCreateEx(NULL, (void **)&ddraw, IID_IDirectDraw7, NULL);

    if (FAILED(hr))
    {
        return hr;
    }
#endif

    ZeroMemory(&caps, sizeof(caps));
    caps.dwCaps = DDSCAPS_VIDEOMEMORY;
    hr = ddraw->GetAvailableVidMem(&caps, total, available);
    ddraw->Release();
#if defined(GTA_PORT) && defined(_WIN64)
    FreeLibrary(ddrawDll);
#endif

    return hr;
}

DWORD GetDirectXVersion()
{
    HINSTANCE ddrawDll;
    HINSTANCE d3d8Dll;
    HINSTANCE dpnhpastDll;
    HINSTANCE d3d9Dll;
    typedef HRESULT(WINAPI * DirectDrawCreateExFunc)(GUID *, void **, REFIID, IUnknown *);
    DirectDrawCreateExFunc create;
    LPDIRECTDRAW7 ddraw;

    ddrawDll = LoadLibraryA("DDRAW.DLL");

    if (!ddrawDll)
    {
        OutputDebugStringA("Please check you have installed Direct X 9 correctly : Couldn't LoadLibrary DDraw\r\n");
        return 0;
    }

    create = (DirectDrawCreateExFunc)GetProcAddress(ddrawDll, "DirectDrawCreateEx");

    if (!create)
    {
        FreeLibrary(ddrawDll);
        OutputDebugStringA(
            "Please check you have installed Direct X 9 correctly : Couldn't GetProcAddress DirectDrawCreateEx\r\n");
        return 0;
    }

    if (FAILED(create(NULL, (void **)&ddraw, IID_IDirectDraw7, NULL)))
    {
        FreeLibrary(ddrawDll);
        OutputDebugStringA("Please check you have installed Direct X 9 correctly : Couldn't DirectDrawCreateEx\r\n");
        return 0;
    }

    ddraw->Release();

#if defined(GTA_PORT) && defined(_WIN64)
    // the ports' (#4835): Direct3D 8 never had a 64-bit DLL (64-bit Windows has D3D8.DLL in SysWOW64 only), so a
    // 64-bit process can't load it on any Windows: the test is left out, and D3D9.DLL's below decides
    d3d8Dll = NULL;
#else
    d3d8Dll = LoadLibraryA("D3D8.DLL");

    if (!d3d8Dll)
    {
        FreeLibrary(ddrawDll);
        OutputDebugStringA("Please check you have installed Direct X 9 correctly : Couldn't LoadLibrary D3D8.DLL\r\n");
        return DIRECTX_VERSION_7;
    }
#endif

    dpnhpastDll = LoadLibraryA("dpnhpast.dll");

    if (!dpnhpastDll)
    {
        FreeLibrary(dpnhpastDll);
        FreeLibrary(ddrawDll);
        FreeLibrary(d3d8Dll);
        OutputDebugStringA("Please check you have installed Direct X 9 correctly : Couldn't LoadLibrary dpnhpast.dll\r\n");
        return DIRECTX_VERSION_8;
    }

    d3d9Dll = LoadLibraryA("D3D9.DLL");

    FreeLibrary(dpnhpastDll);
    FreeLibrary(ddrawDll);
    FreeLibrary(d3d8Dll);

    if (!d3d9Dll)
    {
        OutputDebugStringA("Please check you have installed Direct X 9 correctly : Couldn't LoadLibrary D3D9.DLL\r\n");
        return DIRECTX_VERSION_8_1;
    }

    FreeLibrary(d3d9Dll);

    return DIRECTX_VERSION_9;
}

char *GetCPUVendor() // real name unknown: named from what it does (PC only) (was sub_745780)
{
#if !defined(GTA_PORT)
    __asm
    {
        xor eax, eax
        cpuid
        mov dword ptr cpuVendor, ebx
        mov dword ptr cpuVendor + 4, edx
        mov dword ptr cpuVendor + 8, ecx
    }
#else
    // the ports' (#4472): cpuid as an intrinsic
    {
        unsigned int regs[4];

        _rwPortCPUID(0, regs);
        memcpy(cpuVendor, &regs[1], 4);
        memcpy(cpuVendor + 4, &regs[3], 4);
        memcpy(cpuVendor + 8, &regs[2], 4);
    }
#endif

    return cpuVendor;
}

// the CPU's feature flags
DWORD GetCPUFeatures() // real name unknown: named from what it does (PC only) (was sub_7457A0)
{
    DWORD features;

#if !defined(GTA_PORT)
    __asm
    {
        mov eax, 1
        cpuid
        mov features, edx
    }
#else
    {
        unsigned int regs[4];

        _rwPortCPUID(1, regs);
        features = regs[3];
    }
#endif

    return features;
}

// the extended feature flags, 0 without them
DWORD GetCPUExtendedFeatures() // real name unknown: named from what it does (PC only) (was sub_7457C0)
{
    DWORD features;

#if !defined(GTA_PORT)
    __asm
    {
        mov eax, 0x80000000
        cpuid
        cmp eax, 0x80000000
        jbe noExtended
        mov eax, 0x80000001
        cpuid
        mov features, edx
        jmp done
    noExtended:
        xor eax, eax
        mov features, eax
    done:
    }
#else
    {
        unsigned int regs[4];

        _rwPortCPUID(0x80000001, regs);
        features = regs[3];
    }
#endif

    return features;
}

void ReadCPUInfo() // real name unknown: named from what it does (PC only) (was sub_7457F0)
{
    DWORD features;

#if !defined(GTA_PORT)
    __asm
    {
        mov eax, 1
        cpuid
        mov features, edx
        mov eax, 0x80000000
        cpuid
        cmp eax, 0x80000000
        jbe noExtended
        mov eax, 0x80000001
        cpuid
        mov features, edx
        jmp done
    noExtended:
        xor eax, eax
        mov features, eax
    done:
        xor eax, eax
        cpuid
        mov dword ptr cpuVendor, ebx
        mov dword ptr cpuVendor + 4, edx
        mov dword ptr cpuVendor + 8, ecx
    }
#else
    {
        unsigned int regs[4];

        _rwPortCPUID(1, regs);
        features = regs[3];
        _rwPortCPUID(0x80000001, regs);
        features = regs[3];
        _rwPortCPUID(0, regs);
        memcpy(cpuVendor, &regs[1], 4);
        memcpy(cpuVendor + 4, &regs[3], 4);
        memcpy(cpuVendor + 8, &regs[2], 4);
    }
#endif
}

RwBool checkDirectSound()
{
    // DirectSound 8's: the original imports DSOUND.dll's ordinal 11, DirectSoundCreate8 (DirectSoundCreate is 1)
    LPDIRECTSOUND8 sound;
    DSCAPS caps;
    RwBool result = TRUE;

    CoInitialize(NULL);

    if (FAILED(DirectSoundCreate8(NULL, &sound, NULL)))
    {
        return FALSE;
    }

    caps.dwSize = sizeof(caps);

    if (sound->GetCaps(&caps))
    {
        result = FALSE;
    }

    sound->Release();

    return result;
}

void psTerminate()
{
}

RwBool psAlwaysOnTop(RwBool alwaysOnTop)
{
    RECT winRect;
    HWND hwnd = (HWND)PSGLOBAL(m_field0);

    GetWindowRect(hwnd, &winRect);

    if (alwaysOnTop)
    {
        return (RwBool)SetWindowPos(hwnd, HWND_TOPMOST, winRect.left, winRect.top, winRect.right - winRect.left,
                                    winRect.bottom - winRect.top, 0);
    }

    return (RwBool)SetWindowPos(hwnd, HWND_NOTOPMOST, winRect.left, winRect.top, winRect.right - winRect.left,
                                winRect.bottom - winRect.top, 0);
}

// (yoda, 2026-11-17) Matches with the flag test written constant-first. With the constant on the right, cl 13 narrows
// the load and fuses the mask into the test (`mov al, byte [esp+24h]; test al, 1`), and every scratch register after
// it is one turn off; constant-first keeps the original's dword load and `and ecx, 1` with a byte test (`test cl, cl`).
// `0 < x` gives the same code with `jle` for `je`, and `-x` gives `neg ecx` for the test. Steam's VC10 copy (779990)
// is a changed source (other aspect list, capital Xs), so it can't back a form here. The earlier attempts are in this
// comment's history (git log -p) and in #2978.
// (fm-2978, 2026-11-18) Still 222 bytes with the constant on the right: C-style locals at the top (with or without
// index), other local orders, nested ifs, a `continue` guard, `> 639`, a pointer to vm, SendMessageA's result passed
// straight on (221), a while loop (220). A style hint, not a row: Android's RW-derived pipeline code tests a flag mask
// constant-first too (`0 == (flags & rxGEOMETRY_PRELIT)`, CustomBuildingPipeline.cpp, CustomBuildingDNPipeline.cpp,
// CustomCarEnvMapPipeline.cpp), as does rpworld.h's own comment (`0 == (flags&rpMESHHEADERPRIMMASK)`); PC's matched
// pipeline code writes `!(flags & rxGEOMETRY_PRELIT)` where its source differs. (fmb, 2026-11-20) Was FAKEMATCH
// #2978, now a note: PC-only code with no row anywhere, constant-first is a plain spelling the game's authors use,
// and every other plain spelling measured differs, so it's taken as PC's own source. The same file's five plain
// tests of this flag (fm9) are in other statements, so they don't decide this one.
static void Resolutions(HWND wnd)
{
    RwInt32 numModes = RwEngineGetNumVideoModes();

    for (RwInt32 i = 0; i < numModes; i++)
    {
        RwVideoMode vm;
        float aspect;
        RwChar text[100];

        RwEngineGetVideoModeInfo(&vm, i);

        // constant-first: the other order narrows the test (see above)
        if (0 != (vm.flags & rwVIDEOMODEEXCLUSIVE) && vm.width >= MIN_VIDEO_MODE_WIDTH && vm.height >= MIN_VIDEO_MODE_HEIGHT)
        {
            aspect = (float)vm.height / vm.width;
            printf("%f\n", aspect);

            if (aspect != ASPECT_RATIO_4_3 && aspect != ASPECT_RATIO_5_4)
            {
                if (aspect != ASPECT_RATIO_5_3 && aspect != ASPECT_RATIO_16_10)
                {
                    continue;
                }

                rwsprintf(text, "%lu x %lu x %lu %s", vm.width, vm.height, vm.depth, "(WIDESCREEN)");
            }
            else
            {
                rwsprintf(text, "%lu x %lu x %lu %s", vm.width, vm.height, vm.depth, "(FULLSCREEN)");
            }

            RwInt32 index = (RwInt32)SendMessageA(wnd, CB_ADDSTRING, 0, (LPARAM)text);

            SendMessageA(wnd, CB_SETITEMDATA, index, i);
        }
    }
}

RwInt32 j__RwEngineGetNumVideoModes()
{
    return RwEngineGetNumVideoModes();
}

RwBool FreeVideoModeList()
{
    RwInt32 numModes = RwEngineGetNumVideoModes();

    if (arrayOfVideomode)
    {
        for (RwInt32 i = 0; i < numModes; i++)
        {
            RwFree(arrayOfVideomode[i]);
        }

        RwFree(arrayOfVideomode);
        arrayOfVideomode = NULL;
    }

    return TRUE;
}

extern "C" char **GetVideoModeStringArray_()
{
    RwVideoMode vm;
    float aspect;

    if (arrayOfVideomode)
    {
        if (nVideoModeListSubSystem == RwEngineGetCurrentSubSystem())
        {
            return arrayOfVideomode;
        }

        FreeVideoModeList();
    }

    nVideoModeListSubSystem = RwEngineGetCurrentSubSystem();

    RwInt32 numModes = RwEngineGetNumVideoModes();

    arrayOfVideomode = (char **)CMemoryMgr::Calloc(numModes, sizeof(char *), 0);

    for (RwInt32 i = 0; i < numModes; i++)
    {
        RwEngineGetVideoModeInfo(&vm, i);

        if (vm.flags & rwVIDEOMODEEXCLUSIVE)
        {
            aspect = (float)vm.height / vm.width;

            if (vm.width >= MIN_VIDEO_MODE_WIDTH && vm.height >= MIN_VIDEO_MODE_HEIGHT &&
                (aspect == ASPECT_RATIO_5_4 || aspect == ASPECT_RATIO_4_3 || aspect == ASPECT_RATIO_5_3 ||
                 aspect == ASPECT_RATIO_16_10) &&
                ((vm.width == MIN_VIDEO_MODE_WIDTH && vm.height == MIN_VIDEO_MODE_HEIGHT) ||
                 dwTotalVideoMemory - vm.depth * vm.width * vm.height / 8 > MIN_SPARE_VIDEO_MEMORY))
            {
                char *text = (char *)CMemoryMgr::Calloc(100, 1, 0);

                arrayOfVideomode[i] = text;
                rwsprintf(text, "%lu X %lu X %lu", vm.width, vm.height, vm.depth);
            }
            else
            {
                arrayOfVideomode[i] = NULL;
            }
        }
        else
        {
            arrayOfVideomode[i] = NULL;
        }
    }

    return arrayOfVideomode;
}

extern "C" void CSettings__SetCurrentVideoMode(RwInt32 Mode)
{
    RwD3D9ChangeVideoMode(Mode);
#if defined(GTA_FIXES)
    // Fix from SilentPatch (MIT, by Silent): the heat haze is set up again for the new resolution. PC sets up the post
    // effects before the screen's new size is in RsGlobal, and HeatHazeFXInit, which sizes the haze's scan and render
    // squares by the HUD scale, does nothing while the haze's type is the one it last set up, so after a change of
    // resolution the haze kept the old one's sizes. Here the size comes first and the type is forgotten
    RsGlobal.screenWidth = RwRasterGetWidth(RwCameraGetRaster(Scene.camera));
    RsGlobal.screenHeight = RwRasterGetHeight(RwCameraGetRaster(Scene.camera));
    CPostEffects::m_HeatHazeFXTypeLast = -1;
    CPostEffects::SetupBackBufferVertex();
#else
    CPostEffects::SetupBackBufferVertex();
    RsGlobal.screenWidth = RwRasterGetWidth(RwCameraGetRaster(Scene.camera));
    RsGlobal.screenHeight = RwRasterGetHeight(RwCameraGetRaster(Scene.camera));
#endif
}

RwUInt8 isCurrentModeFullscreen()
{
    RwVideoMode vm;

    RwEngineGetVideoModeInfo(&vm, GcurSelVM);

    return (vm.flags & rwVIDEOMODEEXCLUSIVE) != 0;
}

// real name unknown: named from its use: DialogFunc's WM_INITDIALOG (was sub_745cc0)
#if defined(NONMATCHING)
// The non-matching builds' renderer choice (#4685, #4686): a third list in the device selection dialog (gta_sa.rc's
// NONMATCHING resource 104, control 1003), saved as the registry's "Renderer" beside the adapter's "Adapter". Windows
// offers D3D9, OpenGL and Vulkan. The clang-built exe links RWMBR's renderer beside RenderWare's D3D9 driver
// (tools/modernrender.py, #4688), whose PortRenderSetLinked says which it has and PortRenderSetSelect picks one
// before RwEngineInit (GTASA_RENDER_SETS); any other build has D3D9 only (the forms below)
static const struct
{
    const char *name;  // the registry's value, and the renderer's for PortRenderSetSelect
    const char *label;
} rendererOptions[] = {
    {"d3d9", "Direct3D 9"},
    {"opengl", "OpenGL"},
    {"vulkan", "Vulkan"},
};

#if defined(GTASA_RENDER_SETS)
// modern.py --link's dispatcher between the renderers (tools/modernrender.py)
extern "C" int PortRenderSetLinked(const char *name);
extern "C" int PortRenderSetSelect(const char *name);
extern "C" const char *PortRenderSetFailure();
#else
static int PortRenderSetLinked(const char *name)
{
    return strcmp(name, "d3d9") == 0;
}

static int PortRenderSetSelect(const char *name)
{
    return strcmp(name, "d3d9") == 0;
}

static const char *PortRenderSetFailure()
{
    return "";
}
#endif

#define RENDERER_AVAILABLE(i) PortRenderSetLinked(rendererOptions[i].name)

static RwInt32 selectedRenderer;
// the renderer RenderWare's driver is (SelectSavedRenderer's), which a different choice in the dialog restarts the
// game for: a driver is chosen before RwEngineInit, which registers its plugins
static RwInt32 activeRenderer;
// psSelectDevice was reached: RenderWare's driver opened
static RwBool rendererOpened;
// psSelectDevice took the dialog's choices (not EXIT, nor a restart for another renderer): what fails from here on
// (the subsystem, the mode, RwEngineStart) is the renderer's
static RwBool deviceSelected;

// What the last start's renderer said, shown under the dialog's lists (control 1007), as the Linux port's selection
// window shows settings.ini's RendererNote (#4745): why it didn't start, or that it stopped the game while starting.
// The renderer stays chosen; the player picks another (the user's ruling, 2026-12-01: no renderer is taken in the
// place of one that can't start). Kept in the registry beside "Renderer"
#define RENDERER_NOTE "RendererNote"
// the renderer a start is opening, while RenderWare opens and starts it (not while the dialog is up): still there at
// the next start, it stopped the game (a crash in its driver, say)
#define RENDERER_STARTING "RendererStarting"
static char rendererNote[256];

// the registry's string, or "" (its buffer holds size - 1 characters)
static void ReadRegistryString(const char *name, char *value, DWORD size)
{
    DWORD type;

    if (ReadRegistryValue(name, value, &type, size - 1) != ERROR_SUCCESS || type != REG_SZ)
        value[0] = '\0';
    value[size - 1] = '\0';
}

// the saved renderer, if this build has it, else the first it has
static void ReadRendererChoice()
{
    char name[32];

    selectedRenderer = 0;
    ReadRegistryString("Renderer", name, sizeof(name));
    for (RwInt32 i = 0; i < (RwInt32)(sizeof(rendererOptions) / sizeof(rendererOptions[0])); i++)
    {
        if (RENDERER_AVAILABLE(i) && strcmp(rendererOptions[i].name, name) == 0)
            selectedRenderer = i;
    }
}

// the last start's note, or that its renderer never finished starting (sprintf: RenderWare's rwsprintf isn't there
// before RwEngineInit)
static void ReadRendererNote()
{
    char starting[32];

    ReadRegistryString(RENDERER_NOTE, rendererNote, sizeof(rendererNote));
    ReadRegistryString(RENDERER_STARTING, starting, sizeof(starting));
    for (RwInt32 i = 0; i < (RwInt32)(sizeof(rendererOptions) / sizeof(rendererOptions[0])); i++)
    {
        if (strcmp(rendererOptions[i].name, starting) == 0)
            sprintf(rendererNote, "%s stopped the game while starting (a crash in its driver?)",
                    rendererOptions[i].label);
    }
}

// From WinMain, before RenderWare starts: the saved renderer's driver
static void SelectSavedRenderer()
{
    ReadRendererChoice();
    if (!PortRenderSetSelect(rendererOptions[selectedRenderer].name))
    {
        selectedRenderer = 0;
        PortRenderSetSelect(rendererOptions[0].name);
    }
    activeRenderer = selectedRenderer;

    ReadRendererNote();
    WriteRegistryString(RENDERER_STARTING, rendererOptions[activeRenderer].name);
}

// From WinMain: RenderWare started, so the next dialog has nothing to say
static void RendererStarted()
{
    WriteRegistryString(RENDERER_NOTE, "");
    WriteRegistryString(RENDERER_STARTING, "");
}

// From WinMain: RenderWare didn't start. If its renderer is why, the reason is said and kept for the next start's
// dialog, where that renderer stays chosen; the game ends either way, as PC's does
static void RendererStartFailed()
{
    WriteRegistryString(RENDERER_STARTING, "");
    if (rendererOpened && !deviceSelected)
        return;  // EXIT, or a restart for another renderer

    const char *label = rendererOptions[activeRenderer].label;
    const char *why = PortRenderSetFailure();
    char text[1024];

    if (!why || !why[0])
        why = "(no reason given)";
    sprintf(rendererNote, "%s didn't start: %.200s", label, why);
    WriteRegistryString(RENDERER_NOTE, rendererNote);
    sprintf(text,
            "The %s renderer could not start.\n\n%.700s\n\nIt stays chosen: the next start's device selection says "
            "why, and another renderer can be chosen there.",
            label, why);
    // the game's window is gone (WinMain destroyed it, so it can't cover the message), and its WM_DESTROY posted
    // WM_QUIT, which would end the message box before it showed
    MSG quit;
    PeekMessageA(&quit, NULL, WM_QUIT, WM_QUIT, PM_REMOVE);
    MessageBoxA(NULL, text, "GTA: San Andreas", MB_OK | MB_ICONEXCLAMATION | MB_SETFOREGROUND);
}

// The dialog's note (control 1007, hidden in the resource): shown when there is one, the buttons and the dialog moved
// down by its height, as the Linux port's window grows by its note
static void ShowRendererNote(HWND hDlg)
{
    static const int buttons[] = {IDOK, 1002};
    RECT shift = {0, 0, 0, 36};  // the note's four lines, and a gap
    RECT rect;
    HWND note = GetDlgItem(hDlg, IDC_RENDERER_NOTE);

    if (!rendererNote[0] || !note)
        return;

    MapDialogRect(hDlg, &shift);
    SetWindowTextA(note, rendererNote);
    ShowWindow(note, SW_SHOW);
    for (RwInt32 i = 0; i < (RwInt32)(sizeof(buttons) / sizeof(buttons[0])); i++)
    {
        HWND button = GetDlgItem(hDlg, buttons[i]);

        GetWindowRect(button, &rect);
        MapWindowPoints(NULL, hDlg, (POINT *)&rect, 2);
        SetWindowPos(button, NULL, rect.left, rect.top + shift.bottom, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    }
    GetWindowRect(hDlg, &rect);
    SetWindowPos(hDlg, NULL, rect.left, rect.top - shift.bottom / 2, rect.right - rect.left,
                 rect.bottom - rect.top + shift.bottom, SWP_NOZORDER);
}

// The environment a restart for another renderer gives the new process (RestartForRenderer): the old one's id, which
// it waits for (isAlreadyRunning's event is the old one's until it ends), and the mode chosen in the dialog, which it
// takes without showing it again
#define RESTART_PROCESS "GTASA_RENDERER_RESTART_PROCESS"
#define RESTART_MODE "GTASA_RENDERER_RESTART_MODE"

// The dialog chose another renderer than RenderWare's driver is: the game starts again with it, in the mode chosen
static RwBool RestartForRenderer(RwInt32 mode)
{
    RwVideoMode vm;
    char value[64];
    char path[MAX_PATH];
    STARTUPINFOA startup;
    PROCESS_INFORMATION process;

    RwEngineGetVideoModeInfo(&vm, mode);
    rwsprintf(value, "%dx%dx%d", vm.width, vm.height, vm.depth);
    SetEnvironmentVariableA(RESTART_MODE, value);
    rwsprintf(value, "%lu", GetCurrentProcessId());
    SetEnvironmentVariableA(RESTART_PROCESS, value);
    GetModuleFileNameA(NULL, path, sizeof(path));
    memset(&startup, 0, sizeof(startup));
    startup.cb = sizeof(startup);
    if (!CreateProcessA(path, GetCommandLineA(), NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process))
        return FALSE;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return TRUE;
}

// In the new process, before isAlreadyRunning: the old one gone
static void WaitForRestartedProcess()
{
    char value[32];
    HANDLE process;

    if (!GetEnvironmentVariableA(RESTART_PROCESS, value, sizeof(value)))
        return;
    SetEnvironmentVariableA(RESTART_PROCESS, NULL);
    process = OpenProcess(SYNCHRONIZE, FALSE, strtoul(value, NULL, 10));
    if (process)
    {
        WaitForSingleObject(process, 30000);
        CloseHandle(process);
    }
}

// In the new process, for the dialog: the mode chosen before the restart, in this driver's list, or -1
static RwInt32 RestartedMode()
{
    char value[64];
    RwInt32 width, height, depth;
    RwVideoMode vm;

    if (!GetEnvironmentVariableA(RESTART_MODE, value, sizeof(value)))
        return -1;
    SetEnvironmentVariableA(RESTART_MODE, NULL);
    if (sscanf(value, "%dx%dx%d", &width, &height, &depth) != 3)
        return -1;
    for (RwInt32 i = 0; i < RwEngineGetNumVideoModes(); i++)
    {
        RwEngineGetVideoModeInfo(&vm, i);
        if (vm.width == width && vm.height == height && vm.depth == depth && (vm.flags & rwVIDEOMODEEXCLUSIVE))
            return i;
    }
    return -1;
}

static void RendererList(HWND hWndRenderer)
{
    for (RwInt32 i = 0; i < (RwInt32)(sizeof(rendererOptions) / sizeof(rendererOptions[0])); i++)
    {
        RwChar text[64];

        rwsprintf(text, "%s%s", rendererOptions[i].label, RENDERER_AVAILABLE(i) ? "" : " (not in this build)");
        RwInt32 index = (RwInt32)SendMessageA(hWndRenderer, CB_ADDSTRING, 0, (LPARAM)text);
        SendMessageA(hWndRenderer, CB_SETITEMDATA, index, i);
    }

    SendMessageA(hWndRenderer, CB_SETCURSEL, selectedRenderer, 0);
}

// the list's choice: one this build hasn't got goes back to the one before
static void RendererChanged(HWND hWndRenderer)
{
    RwInt32 selection = (RwInt32)SendMessageA(hWndRenderer, CB_GETCURSEL, 0, 0);
    RwInt32 option = (RwInt32)SendMessageA(hWndRenderer, CB_GETITEMDATA, selection, 0);

    if (option >= 0 && option < (RwInt32)(sizeof(rendererOptions) / sizeof(rendererOptions[0])) &&
        RENDERER_AVAILABLE(option))
    {
        selectedRenderer = option;
    }
    else
    {
        MessageBeep(MB_ICONEXCLAMATION);
        SendMessageA(hWndRenderer, CB_SETCURSEL, selectedRenderer, 0);
    }
}
#endif

static void DialogInitDialog(HWND hDlg, UINT message, WPARAM wParam, LPARAM lParam)
{
    HWND hWndDevice = GetDlgItem(hDlg, IDC_DEVICE_LIST);
    HWND hWndVM = GetDlgItem(hDlg, IDC_VIDEO_MODE_LIST);

    for (RwInt32 i = 0; i < monitorCount; i++)
    {
        SendMessageA(hWndDevice, CB_ADDSTRING, 0, (LPARAM)subsystemInfo[i].name);
        SendMessageA(hWndDevice, CB_SETITEMDATA, i, i);
    }

    SendMessageA(hWndDevice, CB_SETCURSEL, uiAdapter, 0);

    Resolutions(hWndVM);

    char **modes = GetVideoModeStringArray_();

    if (GcurSelVM == -1 && FrontEndMenuManager.m_PrefsResolutionDisp < RwEngineGetNumVideoModes() &&
        modes[FrontEndMenuManager.m_PrefsResolutionDisp])
    {
        for (RwInt32 i = 0; i < RwEngineGetNumVideoModes(); i++)
        {
            if (SendMessageA(hWndVM, CB_GETITEMDATA, i, 0) == FrontEndMenuManager.m_PrefsResolutionDisp)
            {
                GcurSelVM = i;
                break;
            }
        }
    }
    else
    {
        GcurSelVM = RwEngineGetCurrentVideoMode();
    }

#if defined(NONMATCHING)
    // no saved resolution (the menu's 0, a first start): 800x600x32, psSelectDevice's own choice without the dialog
    if (FrontEndMenuManager.m_PrefsResolutionDisp == 0)
    {
        RwInt32 count = (RwInt32)SendMessageA(hWndVM, CB_GETCOUNT, 0, 0);

        for (RwInt32 i = 0; i < count; i++)
        {
            RwVideoMode vm;

            RwEngineGetVideoModeInfo(&vm, (RwInt32)SendMessageA(hWndVM, CB_GETITEMDATA, i, 0));
            if (vm.width == DEFAULT_VIDEO_MODE_WIDTH && vm.height == DEFAULT_VIDEO_MODE_HEIGHT &&
                vm.depth == DEFAULT_VIDEO_MODE_DEPTH)
            {
                GcurSelVM = i;
                break;
            }
        }
    }
#endif

    SendMessageA(hWndVM, CB_SETCURSEL, GcurSelVM, 0);
#if defined(NONMATCHING)
    RendererList(GetDlgItem(hDlg, IDC_RENDERER_LIST));
    ShowRendererNote(hDlg);
#endif
    SetFocus(hWndDevice);
}

// real name unknown: named from its use: DialogFunc's command 1000 (was sub_745dc0)
static void DialogCommandOk(HWND hDlg, UINT message, WPARAM wParam, LPARAM lParam)
{
    HWND hWndDevice = GetDlgItem(hDlg, IDC_DEVICE_LIST);
    HWND hWndVM = GetDlgItem(hDlg, IDC_VIDEO_MODE_LIST);
    RwInt32 selection = (RwInt32)SendMessageA(hWndDevice, CB_GETCURSEL, 0, 0);

    if (selection != uiAdapter)
    {
        uiAdapter = (RwInt32)SendMessageA(hWndDevice, CB_GETITEMDATA, selection, 0);
        RwEngineSetSubSystem(uiAdapter);

        hWndVM = GetDlgItem(hDlg, IDC_VIDEO_MODE_LIST);

        SendMessageA(hWndVM, CB_RESETCONTENT, 0, 0);

        Resolutions(hWndVM);

        GcurSelVM = RwEngineGetCurrentVideoMode();
        SendMessageA(hWndVM, CB_SETCURSEL, GcurSelVM, 0);
    }
}

// INT_PTR, DLGPROC's return type: int on Win32, as BOOL is, so the same code and name; x64's DLGPROC needs it (#4421)
INT_PTR CALLBACK DialogFunc(HWND hDlg, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message)
    {
    case WM_INITDIALOG:
        DialogInitDialog(hDlg, message, wParam, lParam);
        return FALSE;

    case WM_COMMAND:
        switch (LOWORD(wParam))
        {
        case IDC_DEVICE_LIST:
            DialogCommandOk(hDlg, message, wParam, lParam);
            return TRUE;

        case IDC_VIDEO_MODE_LIST:
            if (HIWORD(wParam) == CBN_SELCHANGE)
            {
                HWND hWndVM = GetDlgItem(hDlg, IDC_VIDEO_MODE_LIST);
                RwInt32 selection = (RwInt32)SendMessageA(hWndVM, CB_GETCURSEL, 0, 0);

                GcurSelVM = (RwInt32)SendMessageA(hWndVM, CB_GETITEMDATA, selection, 0);
            }

            return TRUE;

#if defined(NONMATCHING)
        case IDC_RENDERER_LIST:
            if (HIWORD(wParam) == CBN_SELCHANGE)
                RendererChanged(GetDlgItem(hDlg, IDC_RENDERER_LIST));

            return TRUE;
#endif

        case IDOK:
            if (HIWORD(wParam) == BN_CLICKED)
            {
                HWND hWndVM = GetDlgItem(hDlg, IDC_VIDEO_MODE_LIST);
                RwInt32 selection = (RwInt32)SendMessageA(hWndVM, CB_GETCURSEL, 0, 0);

                GcurSelVM = (RwInt32)SendMessageA(hWndVM, CB_GETITEMDATA, selection, 0);
#if defined(NONMATCHING)
                WriteRegistryString("Renderer", rendererOptions[selectedRenderer].name);
                WriteRegistryDword("Adapter", uiAdapter);
#endif
                EndDialog(hDlg, TRUE);
            }

            return TRUE;

        case IDC_EXIT:
            if (HIWORD(wParam) == BN_CLICKED)
            {
                EndDialog(hDlg, FALSE);
            }

            return TRUE;
        }
    }

    return FALSE;
}

// the graph's interfaces
// real name unknown: named from its use in the video player, as mediaControl (was unk_c920d4)
// real name unknown: named from its use in the video player, as mediaControl (was unk_c920dc)
// real name unknown: named from its use in the video player, as mediaControl (was unk_c920e0)
// real name unknown: named from its use in the video player, as mediaControl (was unk_c920e4)

void videoPlayerWaitState(OAFilterState state)
{
    OAFilterState current;

    do
    {
        mediaControl->GetState(10, &current);
    } while (state != current);
}

HRESULT videoPlayerEvent()
{
    long code;
    LONG_PTR param1;
    LONG_PTR param2;
    HRESULT hr = S_OK;

    while (SUCCEEDED(mediaEvent->GetEvent(&code, &param1, &param2, 0)))
    {
        hr = mediaEvent->FreeEventParams(code, param1, param2);

        if (code == EC_COMPLETE)
        {
            switch (gGameState)
            {
            case GS_LOGO_MPEG:
                gGameState = GS_INIT_INTRO_MPEG;
                break;

            case GS_INTRO_MPEG:
                gGameState = GS_INIT_ONCE;
                break;
            }

            mediaEvent->SetNotifyWindow(NULL, 0, 0);
        }
    }

    return hr;
}

bool IsForeground()
{
    return ForegroundApp;
}

bool isForegroundWindow()
{
    return bWindowActive;
}

RwBool IsForegroundAndInactive() // real name unknown: named from what it does (PC only) (was sub_746080)
{
    return ForegroundApp && !bWindowActive;
}

RwInt32 GetRefreshRate(RwUInt32 width, RwUInt32 height, RwUInt32 depth)
{
    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    RwUInt32 refreshRate = NO_REFRESH_RATE;
    D3DFORMAT format;
    D3DDISPLAYMODE mode;

    if (depth == 32)
    {
        format = D3DFMT_X8R8G8B8;
    }
    else
    {
        format = depth == 24 ? D3DFMT_R8G8B8 : D3DFMT_R5G6B5;
    }

    int numModes = d3d->GetAdapterModeCount(uiAdapter, format);

    for (int i = 0; i < numModes; i++)
    {
        d3d->EnumAdapterModes(uiAdapter, format, i, &mode);

        if (mode.Width == width && mode.Height == height && mode.Format == format)
        {
            if (mode.RefreshRate == 0)
            {
                d3d->Release();
                return 0;
            }

            if (mode.RefreshRate < refreshRate && mode.RefreshRate >= MIN_REFRESH_RATE)
            {
                refreshRate = mode.RefreshRate;
            }
        }
    }

    d3d->Release();

    if (refreshRate == NO_REFRESH_RATE)
    {
        return -1;
    }

    return refreshRate;
}

RwSubSystemInfo *GetCurrentSubSystemInfo() // real name unknown: named from what it does (PC only) (was sub_746170)
{
    return &subsystemInfo[uiAdapter];
}

// real name unknown: named from its use: cleared around RenderWare being started again (was unk_c920e8)

// the time-stamp counter's two halves, high first: nothing else reads them, and nothing says what they were called

// PC's: Android's only returns TRUE. Picks the adapter (with the dialog when there's more than one) and the video
// mode, falling back to the first 800x600x32 exclusive mode when the saved one doesn't exist
RwBool psSelectDevice()
{
    RwVideoMode vm;
    RwInt32 subSysNum;
    HWND hWnd;
    HINSTANCE hInstance;

    if (!multiMonitor)
    {
        hWnd = (HWND)PSGLOBAL(m_field0);
        hInstance = (HINSTANCE)PSGLOBAL(m_field4);

        monitorCount = RwEngineGetNumSubSystems();
        if (!monitorCount)
            return FALSE;

        if (monitorCount > MAX_SUBSYSTEMS)
            monitorCount = MAX_SUBSYSTEMS;

        for (subSysNum = 0; subSysNum < monitorCount; subSysNum++)
            RwEngineGetSubSystemInfo(&subsystemInfo[subSysNum], subSysNum);

        uiAdapter = RwEngineGetCurrentSubSystem();

#if !defined(GTA_PORT)
        __asm
        {
            mov edx, dword ptr dwTimeStampHigh
            mov eax, dword ptr dwTimeStampLow
            rdtsc
            mov dword ptr dwTimeStampHigh, edx
            mov dword ptr dwTimeStampLow, eax
        }
#else
        // the ports' (#4472): rdtsc as an intrinsic
        {
            unsigned long long timeStamp = _rwPortReadTimeStamp();

            dwTimeStampHigh = (RwUInt32)(timeStamp >> 32);
            dwTimeStampLow = (RwUInt32)timeStamp;
        }
#endif
    }

#if defined(NONMATCHING)
    // the non-matching builds show the dialog on every start, with the renderer's list (#4686), where PC shows it
    // only with more than one adapter; its adapter and renderer are the saved ones, its mode the menu's (gta_sa.set),
    // and the choices are saved again on OK
    if (!multiMonitor)
    {
        DWORD adapter;
        DWORD type;

        selectedRenderer = activeRenderer;  // the one WinMain selected (SelectSavedRenderer)
        if (ReadRegistryValue("Adapter", &adapter, &type, sizeof(adapter)) == ERROR_SUCCESS && type == REG_DWORD &&
            (RwInt32)adapter < monitorCount && (RwInt32)adapter != uiAdapter && RwEngineSetSubSystem(adapter))
        {
            uiAdapter = adapter;
        }
    }

    if (TRUE)
    {
        RwInt32 restartedMode = multiMonitor ? -1 : RestartedMode();

        rendererOpened = TRUE;
        bMultipleMonitors = monitorCount > 1;
        if (!multiMonitor)
            WriteRegistryString(RENDERER_STARTING, "");  // opened; nothing to say if the game ends in the dialog

        if (restartedMode >= 0)
            GcurSelVM = restartedMode;  // chosen in the dialog before the restart
        else if (!multiMonitor && !DialogBoxParamA(hInstance, MAKEINTRESOURCE(IDD_DEVICE_SELECTION), hWnd, DialogFunc, 0))
            return FALSE;

        if (selectedRenderer != activeRenderer)
        {
            // another renderer than RenderWare's driver: the game starts again with it (its choice is saved)
            RestartForRenderer(GcurSelVM);
            return FALSE;
        }

        deviceSelected = TRUE;
        if (!multiMonitor)
            WriteRegistryString(RENDERER_STARTING, rendererOptions[activeRenderer].name);  // RwEngineStart next

        if (!RwEngineSetSubSystem(uiAdapter))
            return FALSE;

        if (!multiMonitor && GcurSelVM >= 0 &&
            (FrontEndMenuManager.m_PrefsResolution != GcurSelVM || FrontEndMenuManager.m_PrefsResolutionDisp != GcurSelVM))
        {
            // the menu's resolution, which gta_sa.set keeps for the next start
            FrontEndMenuManager.m_PrefsResolution = FrontEndMenuManager.m_PrefsResolutionDisp = GcurSelVM;
            FrontEndMenuManager.SaveSettings();
        }

        RwEngineGetVideoModeInfo(&vm, GcurSelVM);
    }
#else
    if (monitorCount > 1)
    {
        bMultipleMonitors = TRUE;

        if (!multiMonitor && !DialogBoxParamA(hInstance, MAKEINTRESOURCE(IDD_DEVICE_SELECTION), hWnd, DialogFunc, 0))
            return FALSE;

        if (!RwEngineSetSubSystem(uiAdapter))
            return FALSE;

        RwEngineGetVideoModeInfo(&vm, GcurSelVM);
    }
#endif
    else
    {
        bMultipleMonitors = FALSE;

        if (!RwEngineSetSubSystem(uiAdapter))
            return FALSE;

        if (!multiMonitor)
        {
            char **modes = GetVideoModeStringArray_();
            if (modes[FrontEndMenuManager.m_PrefsResolutionDisp] && FrontEndMenuManager.m_PrefsResolutionDisp)
            {
                FrontEndMenuManager.m_PrefsResolution = FrontEndMenuManager.m_PrefsResolutionDisp;
                GcurSelVM = FrontEndMenuManager.m_PrefsResolutionDisp;
            }
            else
            {
                RwBool bFound = FALSE;
                while (!bFound)
                {
                    if (GcurSelVM >= RwEngineGetNumVideoModes())
                    {
                        MessageBoxA(NULL, "Cannot find 800x600x32 video mode", "GTA: San Andreas", MB_OK);
                        return FALSE;
                    }

                    RwEngineGetVideoModeInfo(&vm, GcurSelVM);

                    if (!videoModeNotSelected)
                        bFound = TRUE;
                    else if (vm.width == DEFAULT_VIDEO_MODE_WIDTH && vm.height == DEFAULT_VIDEO_MODE_HEIGHT &&
                vm.depth == DEFAULT_VIDEO_MODE_DEPTH && (vm.flags & rwVIDEOMODEEXCLUSIVE))
                        bFound = TRUE;
                    else
                        GcurSelVM++;
                }
            }
        }

        RwEngineGetVideoModeInfo(&vm, GcurSelVM);
    }

    FrontEndMenuManager.CurrentOption = 0;

    if (!RwEngineSetVideoMode(GcurSelVM))
        return FALSE;

    if (vm.flags & rwVIDEOMODEEXCLUSIVE)
    {
        RwInt32 refreshRate = GetRefreshRate(vm.width, vm.height, vm.depth);
        if (refreshRate != -1)
            RwD3D9EngineSetRefreshRate(refreshRate);
    }

    if (vm.flags & rwVIDEOMODEEXCLUSIVE)
    {
        RsGlobal.screenWidth = vm.width;
        RsGlobal.screenHeight = vm.height;
        PSGLOBAL(fullScreen) = TRUE;
    }

    RwD3D9EngineSetMultiSamplingLevels(FrontEndMenuManager.m_PrefsAntiAliasing);

    return TRUE;
}

RwBool noXRef_MultiMonitorRelated(RwInt32 subSystem, RwInt32 videoMode)
{
    RwRect rect;

    bRWInitialised = FALSE;

    RsEventHandler(rsRWTERMINATE, NULL);

    uiAdapter = subSystem;
    GcurSelVM = videoMode;
    multiMonitor = TRUE;

    if (!RsEventHandler(rsRWINITIALIZE, PSGLOBAL(m_field0)))
    {
        return FALSE;
    }

    bRWInitialised = TRUE;
    multiMonitor = FALSE;

    rect.x = 0;
    rect.y = 0;
    rect.w = RsGlobal.screenWidth;
    rect.h = RsGlobal.screenHeight;

    RsEventHandler(rsCAMERASIZE, &rect);

    return TRUE;
}

static char **CommandLineToArgv(char *cmdLine, int *argCount)
{
    int numArgs = 0;
    int len = (int)strlen(cmdLine);
    int inString = FALSE;
    int inArg = FALSE;
    int i;
    char *res;
    char *str;
    char **aptr;

    for (i = 0; i <= len; i++)
    {
        if (cmdLine[i] == '"')
        {
            inString = !inString;
        }

        if ((cmdLine[i] <= ' ' && !inString) || i == len)
        {
            if (inArg)
            {
                inArg = FALSE;
                numArgs++;
            }
        }
        else if (!inArg)
        {
            inArg = TRUE;
        }
    }

    res = (char *)malloc(sizeof(char *) * numArgs + len + 1);
    str = res + sizeof(char *) * numArgs;
    aptr = (char **)res;

    strcpy(str, cmdLine);

    inArg = FALSE;
    inString = FALSE;

    for (i = 0; i <= len; i++)
    {
        if (cmdLine[i] == '"')
        {
            inString = !inString;
        }

        if ((cmdLine[i] <= ' ' && !inString) || i == len)
        {
            if (inArg)
            {
                if (str[i - 1] == '"')
                {
                    str[i - 1] = '\0';
                }
                else
                {
                    str[i] = '\0';
                }

                inArg = FALSE;
            }
        }
        else if (!inArg && cmdLine[i] != '"')
        {
            inArg = TRUE;
            *aptr++ = &str[i];
        }
    }

    *argCount = numArgs;

    return (char **)res;
}

void InitialiseLanguage()
{
    int systemLanguage = PRIMARYLANGID(GetSystemDefaultLCID());
    int userLanguage = PRIMARYLANGID(GetUserDefaultLCID());
    int layoutLanguage = PRIMARYLANGID(GetKeyboardLayout(0));
    int systemSubLanguage = SUBLANGID(GetSystemDefaultLCID());
    int userSubLanguage = SUBLANGID(GetUserDefaultLCID());
    int layoutSubLanguage = SUBLANGID(GetKeyboardLayout(0));
    int language;

    if (userLanguage == LANG_GERMAN)
    {
        language = userLanguage;
    }
    else if (userLanguage == LANG_FRENCH)
    {
        language = userLanguage;
    }
    else if (userLanguage == LANG_SPANISH)
    {
        language = userLanguage;
    }
    else if (userLanguage == LANG_ITALIAN)
    {
        language = userLanguage;
    }
    else
    {
        language = userSubLanguage == SUBLANG_ENGLISH_AUS ? -99 : LANG_ENGLISH;
    }

    FrontEndMenuManager.OS_Language = systemLanguage;

    switch (layoutLanguage)
    {
    case LANG_FRENCH:
        FrontEndMenuManager.m_PrefsKeyboardLanguage = LANGUAGE_FRENCH;
        break;

    case LANG_GERMAN:
        FrontEndMenuManager.m_PrefsKeyboardLanguage = LANGUAGE_GERMAN;
        break;

    case LANG_ITALIAN:
        FrontEndMenuManager.m_PrefsKeyboardLanguage = LANGUAGE_ITALIAN;
        break;

    case LANG_SPANISH:
        FrontEndMenuManager.m_PrefsKeyboardLanguage = LANGUAGE_SPANISH;
        break;

    default:
        FrontEndMenuManager.m_PrefsKeyboardLanguage = LANGUAGE_ENGLISH;
        break;
    }

    FrontEndMenuManager.m_PrefsLanguage = language == LANG_SPANISH ? LANGUAGE_SPANISH : LANGUAGE_ENGLISH;

    TheText.Unload(false);
    TheText.Load(false);
}

HRESULT videoPlayerShow()
{
    RECT rect;
    HRESULT hr;

    GetClientRect((HWND)PSGLOBAL(m_field0), &rect);

    hr = videoWindow->SetWindowPosition(rect.left, rect.top, rect.right, rect.bottom);

    if (SUCCEEDED(hr))
    {
        hr = videoWindow->put_MessageDrain((OAHWND)PSGLOBAL(m_field0));
        SetFocus((HWND)PSGLOBAL(m_field0));
    }

    return hr;
}

void ReleaseVideoPlayer()
{
    if (mediaEvent)
    {
        mediaEvent->Release();
    }

    mediaEvent = NULL;

    if (videoFilter)
    {
        videoFilter->Release();
    }

    videoFilter = NULL;

    if (mediaControl)
    {
        mediaControl->Release();
    }

    mediaControl = NULL;

    if (videoWindow)
    {
        videoWindow->Release();
    }

    videoWindow = NULL;

    if (graphBuilder)
    {
        graphBuilder->Release();
    }

    graphBuilder = NULL;
}

void StopVideoPlayer() // real name unknown: named from what it does (PC only) (was sub_7467B0)
{
    if (mediaControl)
    {
        mediaControl->Stop();
    }

    ReleaseVideoPlayer();
}

// PC-only, with no name anywhere: adds up the low 24 bits of each dword in [start, end), which CheckCodeSum points at its
// own code
// real name unknown: named from what it does (PC only) (was sub_7467D0)
UInt32 SumCodeDwords(UInt32 *start, UInt32 *end)
{
    UInt32 sum = 0;

    for (; start < end; start++)
        sum += *start & 0xFFFFFF;

    return sum;
}


// PC-only, SecuROM's: takes the addresses of two points in its own code, calls SecuROM's API by way of GetCurrentThread
// (the magic numbers in eax and ecx) while nCodeCheckEnabled is set, and sums the code between the two points; nothing uses
// the sum
void CheckCodeSum() // real name unknown: named from what it does (PC only) (was sub_746800)
{
    // Accepted as the original's, one of equal forms: class T, maintainer 2026-11-20 on #3296 (was FAKEMATCH #2869).
    // The frame says the two addresses are one 8-byte object below the sum: an array, where a struct of two members
    // gives the same frame and code
    UInt32 *range[2];
    UInt32 sum;

#if !defined(GTA_PORT)
    range[0] = NULL;
    range[1] = NULL;

    __asm
    {
    startLabel:
        push eax
        push ebx
#if defined(__clang__)
        // clang leaves `offset label` an undefined __MSASMLABEL_ symbol; lea gives it the same address
        lea eax, startLabel
#else
        mov eax, offset startLabel
#endif
        lea ebx, range[0]
        mov dword ptr [ebx], eax
        pop ebx
        pop eax
    }

    if (nCodeCheckEnabled != 0)
    {
        __asm
        {
            push eax
            push ebx
            push ecx
            lea ebx, nCodeCheckEnabled
            mov eax, 0x937502A4
            mov ecx, 0xCC2F0AB3
            call dword ptr [GetCurrentThread]
            pop ecx
            pop ebx
            pop eax
        }
    }

    __asm
    {
    endLabel:
        push eax
        push ebx
#if defined(__clang__)
        lea eax, endLabel
#else
        mov eax, offset endLabel
#endif
        lea ebx, range[4]
        mov dword ptr [ebx], eax
        pop ebx
        pop eax
    }

    sum = SumCodeDwords(range[0], range[1]);
#else
    // the ports' (#4472): no code-range check, which reads the exe's own code and calls SecuROM's API
    (void)range;
    sum = 0;
    (void)sum;
#endif
}

void MessageLoop()
{
    MSG message;

    while (PeekMessageA(&message, NULL, 0, 0, PM_REMOVE | PM_NOYIELD))
    {
        if (message.message == WM_QUIT)
        {
            RsGlobal.quit = TRUE;
        }
        else
        {
            TranslateMessage(&message);
            DispatchMessageA(&message);
        }
    }
}

RwBool isAlreadyRunning()
{
#if defined(GTA_FIXES)
    // A fix of PC's own bug (#4894): the original (below) brings the other instance's window to the front, or, when
    // it finds the event but no window, PSGLOBAL(m_field0): this process's own window, which doesn't exist yet, read
    // through RsGlobal.ps, which is still NULL (RsEventHandler(rsINITIALIZE) sets it after this), so it crashes. That
    // happens when the game starts while another instance is still exiting: its window is gone, its event not yet.
    // Here, the old instance has a few seconds to go (its event ends with it, once this process lets go of its own
    // handle to it), and the game starts after it; an instance whose window can be found is running, as before
    HANDLE event = CreateEventA(NULL, FALSE, TRUE, AppClassName);

    for (int wait = 0; GetLastError() == ERROR_ALREADY_EXISTS; wait++)
    {
        HWND window = FindWindowA(AppClassName, RsGlobal.appName);

        if (window)
        {
            SetForegroundWindow(window);
            return TRUE;
        }

        // 5 seconds, then it's taken as running, without a window to show
        if (wait == 50)
        {
            return TRUE;
        }

        if (event)
        {
            CloseHandle(event);
        }

        Sleep(100);
        event = CreateEventA(NULL, FALSE, TRUE, AppClassName);
    }

    return FALSE;
#else
    CreateEventA(NULL, FALSE, TRUE, AppClassName);

    if (GetLastError() == ERROR_ALREADY_EXISTS)
    {
        HWND window = FindWindowA(AppClassName, RsGlobal.appName);

        if (window)
        {
            SetForegroundWindow(window);
        }
        else
        {
            SetForegroundWindow((HWND)PSGLOBAL(m_field0));
        }

        return TRUE;
    }

    return FALSE;
#endif
}

void isAnisotropySupported()
{
    AnisoAvailable = (((D3DCAPS9 *)RwD3D9GetCaps())->RasterCaps >> 17) & 1;
}

HRESULT unused_DiCreate8()
{
    HRESULT hr;

    if (!PSGLOBAL(m_field18))
    {
        hr = DirectInput8Create(GetModuleHandleA(NULL), DIRECTINPUT_VERSION, IID_IDirectInput8A, &PSGLOBAL(m_field18), NULL);

        if (FAILED(hr))
        {
            return hr;
        }
    }

    return S_OK;
}

HRESULT DInput_InitMouseDevice(bool exclusive)
{
    HRESULT hr;
    DWORD flags;

    if (exclusive)
    {
        flags = DISCL_FOREGROUND | DISCL_EXCLUSIVE;
    }
    else
    {
        flags = DISCL_FOREGROUND | DISCL_NONEXCLUSIVE;
    }

    hr = PSDINPUT->CreateDevice(GUID_SysMouse, (LPDIRECTINPUTDEVICE8A *)&PSGLOBAL(m_field1c), NULL);

    if (FAILED(hr))
    {
        return hr;
    }

    hr = PSMOUSE->SetDataFormat(&c_dfDIMouse2);

    if (FAILED(hr))
    {
        return hr;
    }

    hr = PSMOUSE->SetCooperativeLevel((HWND)PSGLOBAL(m_field0), flags);

    if (FAILED(hr))
    {
        return hr;
    }

    PSMOUSE->Acquire();

    return S_OK;
}

int CapturePad(unsigned int padID)
{
    DIJOYSTATE2 state;
    LPDIRECTINPUTDEVICE8A *pad = NULL;
    HRESULT hr;

    if (padID == 0)
    {
        pad = (LPDIRECTINPUTDEVICE8A *)&PSGLOBAL(m_field20);
    }
    else if (padID == 1)
    {
        pad = (LPDIRECTINPUTDEVICE8A *)&PSGLOBAL(m_field24);
    }

    if (!*pad)
    {
        return 0;
    }

    hr = (*pad)->Poll();

    if (FAILED(hr))
    {
        hr = (*pad)->Acquire();

        while (hr == DIERR_INPUTLOST)
        {
            hr = (*pad)->Acquire();
        }

        if (FAILED(hr))
        {
            return hr;
        }

        hr = (*pad)->Poll();

        if (FAILED(hr))
        {
            return hr;
        }
    }

    hr = (*pad)->GetDeviceState(sizeof(DIJOYSTATE2), &state);

    if (FAILED(hr))
    {
        return hr;
    }

    if (ControlsManager.m_bJoyJustInitialised == true)
    {
        ControlsManager.m_OldJoyState = state;
        ControlsManager.m_NewJoyState = state;
        ControlsManager.m_bJoyJustInitialised = false;
    }
    else
    {
        ControlsManager.m_OldJoyState = ControlsManager.m_NewJoyState;
        ControlsManager.m_NewJoyState = state;
    }

    RsPadEventHandler(rsPADBUTTONUP, &padID);

    if (*pad)
    {
        padX1 = state.lX * 0.0005f;
        padY1 = state.lY * 0.0005f;

        DWORD pov = state.rgdwPOV[0];

        if (LOWORD(pov) != 0xffff)
        {
            float degrees = pov * 0.01f;
            float angle = degrees * 0.017453292f;

            padX1 = sinf(angle);
            padY1 = cosf(angle) * -1.0f;
        }

        if (AllValidWinJoys.JoyStickNum[padID].bZRotPresent && AllValidWinJoys.JoyStickNum[padID].bZAxisPresent)
        {
            padX2 = state.lZ * 0.0005f;
            padY2 = state.lRz * 0.0005f;
        }
    }

    padID = CPad::GetMapPadOneToPadTwo() != 0;

    RsPadEventHandler(rsPADBUTTONUP, &padID);
    RsPadEventHandler(rsPADBUTTONDOWN, &padID);

    padID = CPad::GetMapPadOneToPadTwo() != 0;

    CPad *pPad = CPad::GetPad(padID);

    if (fabs(padX1) > 0.3f)
    {
        if (FrontEndMenuManager.m_PrefsJoyLeftXInvert)
        {
            padX1 = -padX1;
        }

        if (!FrontEndMenuManager.m_PrefsJoyLeftAxisInvert)
        {
            pPad->PCTempJoyState.LeftStickX = padX1 * PAD_STICK_RANGE;
        }
        else
        {
            pPad->PCTempJoyState.LeftStickY = padX1 * PAD_STICK_RANGE;
        }
    }

    if (fabs(padY1) > 0.3f)
    {
        if (FrontEndMenuManager.m_PrefsJoyLeftYInvert)
        {
            padY1 = -padY1;
        }

        if (!FrontEndMenuManager.m_PrefsJoyLeftAxisInvert)
        {
            pPad->PCTempJoyState.LeftStickY = padY1 * PAD_STICK_RANGE;
        }
        else
        {
            pPad->PCTempJoyState.LeftStickX = padY1 * PAD_STICK_RANGE;
        }
    }

    if (fabs(padX2) > 0.3f)
    {
        if (FrontEndMenuManager.m_PrefsJoyRightXInvert)
        {
            padX2 = -padX2;
        }

        if (!FrontEndMenuManager.m_PrefsJoyRightAxisInvert)
        {
            pPad->PCTempJoyState.RightStickX = padX2 * PAD_STICK_RANGE;
        }
        else
        {
            pPad->PCTempJoyState.RightStickY = padX2 * PAD_STICK_RANGE;
        }
    }

    if (fabs(padY2) > 0.3f)
    {
        if (FrontEndMenuManager.m_PrefsJoyRightYInvert)
        {
            padY2 = -padY2;
        }

        if (!FrontEndMenuManager.m_PrefsJoyRightAxisInvert)
        {
            pPad->PCTempJoyState.RightStickY = padY2 * PAD_STICK_RANGE;
        }
        else
        {
            pPad->PCTempJoyState.RightStickX = padY2 * PAD_STICK_RANGE;
        }
    }

    return 0;
}

HRESULT diPadSetRanges(LPDIRECTINPUTDEVICE8A pad, DWORD padNum)
{
    DIPROPRANGE range;
    DIDEVICEOBJECTINSTANCEA instance;

    instance.dwSize = sizeof(instance);
    range.diph.dwSize = sizeof(DIPROPRANGE);
    range.diph.dwHeaderSize = sizeof(DIPROPHEADER);
    range.diph.dwHow = DIPH_BYOFFSET;
    range.diph.dwObj = DIJOFS_X;
    range.lMin = -JOYSTICK_AXIS_RANGE;
    range.lMax = JOYSTICK_AXIS_RANGE;

    if (pad && SUCCEEDED(pad->GetObjectInfo(&instance, DIJOFS_X, DIPH_BYOFFSET)))
    {
        if (FAILED(pad->SetProperty(DIPROP_RANGE, &range.diph)))
        {
            return 1;
        }
    }

    range.diph.dwObj = DIJOFS_Y;

    if (pad && SUCCEEDED(pad->GetObjectInfo(&instance, DIJOFS_Y, DIPH_BYOFFSET)))
    {
        if (FAILED(pad->SetProperty(DIPROP_RANGE, &range.diph)))
        {
            return 1;
        }
    }

    range.diph.dwObj = DIJOFS_Z;

    if (pad && SUCCEEDED(pad->GetObjectInfo(&instance, DIJOFS_Z, DIPH_BYOFFSET)))
    {
        if (FAILED(pad->SetProperty(DIPROP_RANGE, &range.diph)))
        {
            return 1;
        }

        AllValidWinJoys.JoyStickNum[padNum].bZAxisPresent = true;
    }

    range.diph.dwObj = DIJOFS_RZ;

    if (pad && SUCCEEDED(pad->GetObjectInfo(&instance, DIJOFS_RZ, DIPH_BYOFFSET)))
    {
        if (FAILED(pad->SetProperty(DIPROP_RANGE, &range.diph)))
        {
            return 1;
        }

        AllValidWinJoys.JoyStickNum[padNum].bZRotPresent = true;
    }

    return 0;
}

HRESULT DInput8_GetMouseState(DIMOUSESTATE2 *state)
{
    HRESULT hr;

    if (!PSMOUSE)
    {
        return 1;
    }

    ZeroMemory(state, MOUSE_STATE_SIZE);

#if defined(GTA_MP)
    // mp/client: the mouse isn't the game's while a line is typed, a display script's menu is open (the pointer is
    // then the system's: the device is let go) or the window is away
    {
        bool pointer = MpClientPointing() != 0;
        if (pointer != mpPointerShown) {
            mpPointerShown = pointer;
            if (pointer) {
                PSMOUSE->Unacquire();
                while (ShowCursor(TRUE) < 0) {
                }
            } else {
                while (ShowCursor(FALSE) >= 0) {
                }
            }
        }
        if (pointer || MpClientTyping() || !ForegroundApp)
            return 0;
    }
#endif

    hr = PSMOUSE->GetDeviceState(MOUSE_STATE_SIZE, state);

    if (FAILED(hr))
    {
        hr = PSMOUSE->Acquire();

        while (hr == DIERR_INPUTLOST)
        {
            hr = PSMOUSE->Acquire();
        }

        ZeroMemory(state, MOUSE_STATE_SIZE);

        return PSMOUSE->GetDeviceState(MOUSE_STATE_SIZE, state);
    }

    return S_OK;
}

void DIReleaseMouse()
{
    if (PSMOUSE)
    {
        PSMOUSE->Unacquire();
        PSMOUSE->Release();
        PSGLOBAL(m_field1c) = NULL;
    }
}

void ReleaseInputDevices() // real name unknown: named from what it does (PC only) (was sub_746FA0)
{
    if (PSGLOBAL(m_field20))
    {
        ((LPDIRECTINPUTDEVICE8A)PSGLOBAL(m_field20))->Unacquire();
        ((LPDIRECTINPUTDEVICE8A)PSGLOBAL(m_field20))->Release();
        PSGLOBAL(m_field20) = NULL;
    }

    if (PSGLOBAL(m_field24))
    {
        ((LPDIRECTINPUTDEVICE8A)PSGLOBAL(m_field24))->Unacquire();
        ((LPDIRECTINPUTDEVICE8A)PSGLOBAL(m_field24))->Release();
        PSGLOBAL(m_field24) = NULL;
    }
}

void diRelease()
{
    if (PSDINPUT)
    {
        PSDINPUT->Release();
        PSGLOBAL(m_field18) = NULL;
    }
}

BOOL CALLBACK diPadEnum(LPCDIDEVICEINSTANCEA instance, LPVOID context)
{
    // a static of the function's, as the original has it after the file's .bss (c92468)
    static RwInt32 nPadsEnumerated; // real name unknown: named from its use here (was unk_c92468)
    LPDIRECTINPUTDEVICE8A *pad = NULL;

    if (nPadsEnumerated == 0)
    {
        pad = (LPDIRECTINPUTDEVICE8A *)&PSGLOBAL(m_field20);
    }
    else if (nPadsEnumerated == 1)
    {
        pad = (LPDIRECTINPUTDEVICE8A *)&PSGLOBAL(m_field24);
    }

    if (!PSDINPUT->CreateDevice(instance->guidInstance, pad, NULL))
    {
        if ((*pad)->SetDataFormat(&c_dfDIJoystick2))
        {
            (*pad)->Release();
            return DIENUM_CONTINUE;
        }

        nPadsEnumerated++;

        if ((*pad)->SetCooperativeLevel((HWND)PSGLOBAL(m_field0), DISCL_FOREGROUND | DISCL_NONEXCLUSIVE))
        {
            (*pad)->Release();
            return DIENUM_CONTINUE;
        }

        return nPadsEnumerated != 2;
    }

    return DIENUM_CONTINUE;
}


// real name unknown: named from what it does (PC only) (was sub_7470C0)
bool TranslateShiftKey(RsKeyCodes *ck, WPARAM vk, bool down)
{
    *ck = rsNULL;

    switch (vk)
    {
    case VK_LSHIFT:
        if ((((RwUInt32)GetKeyState(VK_LSHIFT) >> 15) & 1) == down)
        {
            *ck = rsLSHIFT;
            return true;
        }

        break;

    case VK_RSHIFT:
        if ((((RwUInt32)GetKeyState(VK_RSHIFT) >> 15) & 1) == down)
        {
            *ck = rsRSHIFT;
            return true;
        }

        break;
    }

    if (*ck != rsNULL)
    {
        return true;
    }

    return false;
}

// PC-only function with no name or use in any source (was FAKEMATCH #2929; closed as unimprovable, maintainer
// 2026-11-19)
// IsExtendedKey is written as a free function with an invented name, as ClearKeyContextBit is: nothing in
// the exe refers to it. It tests bit 24 of a dword, a WM_KEY lParam's extended-key flag. Only the ternary gives the
// original's `and al, 1`: `(n >> 24) & 1` and `(n & 0x1000000) != 0` give `and eax, 1`.
bool IsExtendedKey(UInt32 n) // real name unknown: named from what it does (PC only); nothing calls it (was sub_747130)
{
    return n & KEY_LPARAM_EXTENDED ? true : false;
}

// PC-only function with no name or use in any source (was FAKEMATCH #2929; closed as unimprovable, maintainer
// 2026-11-19)
// GetKeyScanCode is written as a free function with an invented name, as ClearKeyContextBit is: nothing in
// the exe refers to it. It reads byte 2 of what its argument points to, a WM_KEY lParam's scan code, as
// a signed char (char is unsigned here, /J), and the AND unsigned, as only that keeps the original's `movsx` before
// `and eax, 0FFh`: an `int` AND, `p[2] & 0xFF`, folds both into a `movzx`.
// real name unknown: named from what it does (PC only); nothing calls it (was sub_747140)
UInt32 GetKeyScanCode(const Int8 *p)
{
    return (UInt32)p[2] & 0xFF;
}

// PC-only function with no name or use in any source (was FAKEMATCH #2929; closed as unimprovable, maintainer
// 2026-11-19)
// ClearKeyContextBit is written as a free function with an invented name: nothing in the exe
// refers to it, so its class, name and parameter are unknown, and only its address puts it here. It clears bit 29 of a
// dword, a WM_KEY lParam's context code, read through a pointer whose type nobody names.
// real name unknown: named from what it does (PC only); nothing calls it (was sub_747150)
UInt32 ClearKeyContextBit(const UInt32 *p)
{
    return *p & ~KEY_LPARAM_CONTEXT;
}

// Defined here, ahead of init: the original has them at 747160 and 747170, among osw.cpp's own functions right ahead of
// init, where an inline's copy in the header would come out at the head of the object instead
CGamma::CGamma()
{
}

CGamma::~CGamma()
{
}

void CGamma::init()
{
    D3DCAPS9 caps;

    m_field0 = 1;
    m_field4 = 0.5f;
    m_field8 = -1000.0f;
    m_fieldc = 1000.0f;

    IDirect3DDevice9 *device = (IDirect3DDevice9 *)RwD3D9GetCurrentD3DDevice();
    int count = 0;

    device->GetDeviceCaps(&caps);

    D3DCAPS9 *deviceCaps = (D3DCAPS9 *)RwD3D9GetCaps();

    if (deviceCaps->DeclTypes & D3DDTCAPS_DEC3N)
    {
        deviceCaps->DeclTypes &= ~D3DDTCAPS_DEC3N;
    }

    if (caps.Caps2 & D3DCAPS2_FULLSCREENGAMMA)
    {
        count = 1;
    }

    if (caps.Caps2 & D3DCAPS2_CANCALIBRATEGAMMA)
    {
        count++;
    }

    if (!count)
    {
        m_field0 = count;
    }
}

void CGamma::setGamma(float fGamma, bool bApply)
{
    fGamma *= 0.7f;

    if (m_field0)
    {
        m_fieldc = fGamma;

        if (fGamma != m_field8)
        {
            m_field8 = fGamma;
        }
        else if (!bApply)
        {
            return;
        }

        IDirect3DDevice9 *device = (IDirect3DDevice9 *)RwD3D9GetCurrentD3DDevice();

        if (device)
        {
            float exponent = 1.0f - fGamma + 0.2f;

            if (!bGammaSaved)
            {
                bGammaSaved = true;
                ((IDirect3DDevice9 *)RwD3D9GetCurrentD3DDevice())->GetGammaRamp(0, &savedGamma);
            }

            for (int i = 0; i < 256; i++)
            {
                WORD value = (WORD)(pow((i + 1) * (1.0f / 256.0f), exponent) * 65535.0);

                gammaTable.blue[i] = value;
                gammaTable.green[i] = value;
                gammaTable.red[i] = value;
            }

            device->SetGammaRamp(0, D3DSGR_CALIBRATE, &gammaTable);
        }
    }
}

char *getDvdGamePath()
{
    char root[5];
    char *result = NULL;
    DWORD size;
    char volume[256];
    int length = 0;

    SetErrorMode(SEM_FAILCRITICALERRORS);

    DWORD needed = GetLogicalDriveStringsA(0, NULL);
    char *drives = new char[needed];

    size = GetLogicalDriveStringsA(needed, drives);

    for (DWORD i = 0; i < size; i++)
    {
        root[length] = drives[i];
        length++;

        if (drives[i] == '\0')
        {
            if (GetDriveTypeA(root) == DRIVE_CDROM &&
                GetVolumeInformationA(root, volume, 255, NULL, NULL, NULL, NULL, 0) &&
                strcmp(volume, "GTA_SAN_ANDREAS") == 0)
            {
                result = new char[lstrlenA(root) + 33];
                lstrcpyA(result, root);
                break;
            }

            length = 0;
        }
    }

    delete[] drives;

    return result;
}

CJoySticks::CJoySticks()
{
    for (int JoyNumber = 0; JoyNumber < 2; JoyNumber++)
    {
        ClearJoyInfo(JoyNumber);
    }
}

RwBool psInitialize()
{
    DWORD features;
    OSVERSIONINFOA version;
    MEMORYSTATUS memory;

    PsGlobal.lastMousePos.y = 0.0f;
    PsGlobal.lastMousePos.x = 0.0f;
    PsGlobal.fullScreen = FALSE;
    PsGlobal.m_field18 = NULL;
    PsGlobal.m_field1c = NULL;
    PsGlobal.m_field20 = NULL;
    PsGlobal.m_field24 = NULL;
    RsGlobal.ps = &PsGlobal;

    CFileMgr::Initialise();
    C_PcSave::SetSaveDirectory(InitUserDirectories());
    InitialiseLanguage();

    gGameState = GS_START_UP;

#if !defined(GTA_PORT)
    __asm
    {
        mov eax, 1
        cpuid
        mov features, edx
        mov eax, 0x80000000
        cpuid
        cmp eax, 0x80000000
        jbe noExtended
        mov eax, 0x80000001
        cpuid
        mov features, edx
        jmp done
    noExtended:
        xor eax, eax
        mov features, eax
    done:
        xor eax, eax
        cpuid
        mov dword ptr cpuVendor, ebx
        mov dword ptr cpuVendor + 4, edx
        mov dword ptr cpuVendor + 8, ecx
    }
#else
    // the ports' (#4472): cpuid as an intrinsic, as ReadCPUInfo
    {
        unsigned int regs[4];

        _rwPortCPUID(1, regs);
        features = regs[3];
        _rwPortCPUID(0x80000001, regs);
        features = regs[3];
        _rwPortCPUID(0, regs);
        memcpy(cpuVendor, &regs[1], 4);
        memcpy(cpuVendor + 4, &regs[3], 4);
        memcpy(cpuVendor + 8, &regs[2], 4);
    }
#endif

    version.dwOSVersionInfoSize = sizeof(version);
    GetVersionExA(&version);

    windowsVersion = WINDOWS_VERSION_95;

    if (version.dwPlatformId == VER_PLATFORM_WIN32_NT)
    {
        if (version.dwMajorVersion == 4)
        {
            windowsVersion = WINDOWS_VERSION_NT4;
        }
        else if (version.dwMajorVersion == 5)
        {
            windowsVersion = WINDOWS_VERSION_2000;
        }
        else if (version.dwMajorVersion > 5)
        {
            windowsVersion = WINDOWS_VERSION_LATER;
        }
    }
    else if (version.dwPlatformId == VER_PLATFORM_WIN32_WINDOWS)
    {
        if (version.dwMajorVersion > 4 || (version.dwMajorVersion == 4 && version.dwMinorVersion > 0))
        {
            windowsVersion = WINDOWS_VERSION_98;
        }
        else
        {
            windowsVersion = WINDOWS_VERSION_95;
        }
    }

    FrontEndMenuManager.LoadSettings();

    DXVersion = GetDirectXVersion();

    if (windowsVersion == WINDOWS_VERSION_95)
    {
        MessageBoxA(NULL, TheText.Get("WIN_95"), TheText.Get("WIN_TTL"), MB_OK);
        return FALSE;
    }

    if (DXVersion < DIRECTX_VERSION_9)
    {
        MessageBoxA(NULL, TheText.Get("WIN_DX"), TheText.Get("WIN_TTL"), MB_OK);
        return FALSE;
    }

    GlobalMemoryStatus(&memory);

    dwTotalPhysMemory = memory.dwTotalPhys;
    dwAvailPhysMemory = memory.dwAvailPhys;
    dwTotalVirtualMemory = memory.dwTotalVirtual;
    dwAvailVirtualMemory = memory.dwAvailVirtual;

    ddrawGetAvailableVidMem((LPDWORD)&dwTotalVideoMemory, &dwAvailVideoMemory);

    if (!checkDirectSound())
    {
        MessageBoxA(NULL, TheText.Get("WIN_NSC"), TheText.Get("WIN_TTL"), MB_ICONWARNING);
        return FALSE;
    }

    TheText.Unload(false);

    return TRUE;
}

void CreateVideoPlayer(int cmdShow, const char *file)
{
    WCHAR wideFile[256];
    HRESULT hr;

    UpdateWindow((HWND)PSGLOBAL(m_field0));

    MultiByteToWideChar(CP_ACP, 0, file, -1, wideFile, 255);

    hr = CoInitialize(NULL);

    if (FAILED(hr))
    {
        return;
    }

    hr = CoCreateInstance(CLSID_FilterGraph, NULL, CLSCTX_INPROC, IID_IGraphBuilder, (void **)&graphBuilder);

    if (FAILED(hr))
    {
        return;
    }

    hr = ((IGraphBuilderSlots *)graphBuilder)->RenderFile(wideFile, NULL);

    if (FAILED(hr))
    {
        return;
    }

    hr = graphBuilder->QueryInterface(IID_IMediaControl, (void **)&mediaControl);

    if (FAILED(hr))
    {
        return;
    }

    hr = graphBuilder->QueryInterface(IID_IMediaEventEx, (void **)&mediaEvent);

    if (FAILED(hr))
    {
        return;
    }

    hr = graphBuilder->QueryInterface(IID_IMediaSeeking, (void **)&videoFilter);

    if (FAILED(hr))
    {
        return;
    }

    hr = graphBuilder->QueryInterface(IID_IVideoWindow, (void **)&videoWindow);

    if (FAILED(hr))
    {
        return;
    }

    hr = videoWindow->put_Owner((OAHWND)PSGLOBAL(m_field0));

    if (FAILED(hr))
    {
        return;
    }

    hr = videoWindow->put_WindowStyle(WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN);

    if (FAILED(hr))
    {
        return;
    }

    hr = mediaEvent->SetNotifyWindow((OAHWND)PSGLOBAL(m_field0), WM_USER + 13, 0);

    if (FAILED(hr))
    {
        return;
    }

    videoPlayerShow();

    hr = mediaControl->Run();

    if (FAILED(hr))
    {
        return;
    }

    SetFocus((HWND)PSGLOBAL(m_field0));
}

HRESULT initPads()
{
    HRESULT hr;

    hr = PSDINPUT->EnumDevices(DI8DEVCLASS_GAMECTRL, diPadEnum, NULL, DIEDFL_ATTACHEDONLY);

    if (hr)
    {
        return hr;
    }

    if (PSGLOBAL(m_field20))
    {
        hr = diPadSetRanges((LPDIRECTINPUTDEVICE8A)PSGLOBAL(m_field20), 0);

        if (PSGLOBAL(m_field24))
        {
            hr = diPadSetRanges((LPDIRECTINPUTDEVICE8A)PSGLOBAL(m_field24), 1);
        }

        return 0;
    }

    return 1;
}

// The last test is for rsNULL, returning false: as `if (*ck != rsNULL) return true;` its return merges with VK_TAB's
// where the original's merges with VK_RETURN's
bool gtaTranslateKey(RsKeyCodes *ck, LPARAM lParam, UINT vk)
{
    *ck = rsNULL;

    switch (vk)
    {
    case VK_SHIFT:
        if (windowsVersion == 1)
        {
            *ck = rsSHIFT;
        }

        break;

    case VK_RETURN:
        *ck = lParam & KEY_LPARAM_EXTENDED ? rsNUMPAD_ENTER : rsENTER;
        return true;

    case VK_CONTROL:
        *ck = lParam & KEY_LPARAM_EXTENDED ? rsRCTRL : rsLCTRL;
        return true;

    case VK_MENU:
        *ck = lParam & KEY_LPARAM_EXTENDED ? rsRALT : rsLALT;
        return true;

    case VK_APPS:
        *ck = rsRIGHT_CLICK_MENU;
        return true;

    case VK_PAUSE:
        *ck = rsPAUSE_BREAK;
        return true;

    case VK_CAPITAL:
        *ck = rsCAPSLK;
        return true;

    case VK_ESCAPE:
        *ck = rsESC;
        return true;

    case VK_PRIOR:
        *ck = lParam & KEY_LPARAM_EXTENDED ? rsPGUP : rsNUMPAD_NINE;
        return true;

    case VK_NEXT:
        *ck = lParam & KEY_LPARAM_EXTENDED ? rsPGDN : rsNUMPAD_THREE;
        return true;

    case VK_END:
        *ck = lParam & KEY_LPARAM_EXTENDED ? rsEND : rsNUMPAD_ONE;
        return true;

    case VK_HOME:
        *ck = lParam & KEY_LPARAM_EXTENDED ? rsHOME : rsNUMPAD_SEVEN;
        return true;

    case VK_LEFT:
        *ck = lParam & KEY_LPARAM_EXTENDED ? rsLEFT : rsNUMPAD_FOUR;
        return true;

    case VK_UP:
        *ck = lParam & KEY_LPARAM_EXTENDED ? rsUP : rsNUMPAD_EIGHT;
        return true;

    case VK_RIGHT:
        *ck = lParam & KEY_LPARAM_EXTENDED ? rsRIGHT : rsNUMPAD_SIX;
        return true;

    case VK_DOWN:
        *ck = lParam & KEY_LPARAM_EXTENDED ? rsDOWN : rsNUMPAD_TWO;
        return true;

    case VK_INSERT:
        *ck = lParam & KEY_LPARAM_EXTENDED ? rsINS : rsNUMPAD_ZERO;
        return true;

    case VK_DELETE:
        *ck = lParam & KEY_LPARAM_EXTENDED ? rsDEL : rsNUMPAD_DOT;
        return true;

    case VK_LWIN:
        *ck = rsLEFT_WINDOW_KEY;
        return true;

    case VK_RWIN:
        *ck = rsRIGHT_WINDOW_KEY;
        return true;

    case VK_NUMPAD0:
        *ck = rsNUMPAD_ZERO;
        return true;

    case VK_NUMPAD1:
        *ck = rsNUMPAD_ONE;
        return true;

    case VK_NUMPAD2:
        *ck = rsNUMPAD_TWO;
        return true;

    case VK_NUMPAD3:
        *ck = rsNUMPAD_THREE;
        return true;

    case VK_NUMPAD4:
        *ck = rsNUMPAD_FOUR;
        return true;

    case VK_NUMPAD5:
        *ck = rsNUMPAD_FIVE;
        return true;

    case VK_NUMPAD6:
        *ck = rsNUMPAD_SIX;
        return true;

    case VK_NUMPAD7:
        *ck = rsNUMPAD_SEVEN;
        return true;

    case VK_NUMPAD8:
        *ck = rsNUMPAD_EIGHT;
        return true;

    case VK_NUMPAD9:
        *ck = rsNUMPAD_NINE;
        return true;

    case VK_MULTIPLY:
        *ck = rsNUMPAD_STAR;
        return true;

    case VK_DIVIDE:
        *ck = rsNUMPAD_FRW_SLASH;
        return true;

    case VK_ADD:
        *ck = rsNUMPAD_PLUS_SIGN;
        return true;

    case VK_SUBTRACT:
        *ck = rsNUMPAD_MINUS;
        return true;

    case VK_DECIMAL:
        *ck = rsNUMPAD_DOT;
        return true;

    case VK_F1:
        *ck = rsF1;
        return true;

    case VK_F2:
        *ck = rsF2;
        return true;

    case VK_F3:
        *ck = rsF3;
        return true;

    case VK_F4:
        *ck = rsF4;
        return true;

    case VK_F5:
        *ck = rsF5;
        return true;

    case VK_F6:
        *ck = rsF6;
        return true;

    case VK_F7:
        *ck = rsF7;
        return true;

    case VK_F8:
        *ck = rsF8;
        return true;

    case VK_F9:
        *ck = rsF9;
        return true;

    case VK_F10:
        *ck = rsF10;
        return true;

    case VK_F11:
        *ck = rsF11;
        return true;

    case VK_F12:
        *ck = rsF12;
        return true;

    case VK_NUMLOCK:
        *ck = rsNUMLOCK;
        return true;

    case VK_SCROLL:
        *ck = rsSCROLL_LOCK;
        return true;

    case VK_BACK:
        *ck = rsBACKSP;
        return true;

    case VK_TAB:
        *ck = rsTAB;
        return true;

    default:
    {
        int character = (WORD)MapVirtualKeyA(vk, 2);

        if (character < 255)
        {
            *ck = (RsKeyCodes)character;
        }
    }
    }

    if (*ck == rsNULL)
    {
        return false;
    }

    return true;
}

extern "C" void gtaTranslateShiftKey(RsKeyCodes *ck, int down)
{
    if (windowsVersion == 1)
    {
        return;
    }

    *ck = rsNULL;

    if (GetKeyState(VK_LSHIFT) & KEY_STATE_DOWN)
    {
        *ck = rsLSHIFT;
    }

    if (*ck != rsNULL)
    {
        RsKeyboardEventHandler(rsKEYDOWN, ck);
    }

    *ck = rsNULL;

    if (GetKeyState(VK_RSHIFT) & KEY_STATE_DOWN)
    {
        *ck = rsRSHIFT;
    }

    if (*ck != rsNULL)
    {
        RsKeyboardEventHandler(rsKEYDOWN, ck);
    }

    *ck = rsNULL;

    if (!(GetKeyState(VK_LSHIFT) & KEY_STATE_DOWN))
    {
        *ck = rsLSHIFT;
    }

    if (*ck != rsNULL)
    {
        RsKeyboardEventHandler(rsKEYUP, ck);
    }

    *ck = rsNULL;

    if (!(GetKeyState(VK_RSHIFT) & KEY_STATE_DOWN))
    {
        *ck = rsRSHIFT;
    }

    if (*ck != rsNULL)
    {
        RsKeyboardEventHandler(rsKEYUP, ck);
    }
}

void SetGamma(float fGamma) // real name unknown: named from what it does (PC only) (was sub_747DB0)
{
    gamma.setGamma(fGamma, false);
}


// (tagacc, 2026-11-15) MATCHES with WM_CLOSE's `return 0` as a goto to a `return 0;` after the last DefWindowProcA:
// the empty case merges into the latest `return 0` before it in the epilogue's jump list (reverse source order), so
// WM_CLOSE's has to be written after every other one. PC only, no Steam copy found. That goto was #2660's FAKEMATCH,
// replaced by the case order below (fm-2660).
// (small, 2026-11-15) Cases leaving by `break` to one shared `return 0;` at the end, with `default:` and the old
// `break` cases each returning DefWindowProcA: 1212-1258 bytes off from +5 (all ten `return 0`s, all but WM_CLOSE's,
// only those after WM_CLOSE with or without WM_TIMER's), as the DefWindowProcA cases then get calls of their own.
// (idajmp, 2026-11-14) The empty case's copy follows a jmp, so it merges into the first identical `xor eax, eax; jmp`
// in the epilogue's jump list (docs/symptoms/2026-11-14-2316-*), and that list holds the returns in reverse source
// order: WM_CLOSE's would have to be written after every other `return 0`, or be threaded there late. WM_CLOSE falling
// into the empty case keeps one shared copy only while it stays after WM_CLOSE's body, but cl lays the 0x200 table's
// dispatch right in front of it (0x20a's target), so it starts after a table jump and merges anyway (2 bytes, as do
// both label orders and the case placed before WM_CLOSE; WM_CLOSE last is 43).
// (solo77, 2026-11-14) 150 -> 2 bytes. Every register difference was one step of the eax/ecx/edx rotation, starting
// in WM_SIZING: with plain int width and height locals (either order, or the call written inline) `window` is loaded
// into eax, one pick behind the original, and every later case follows (LBUTTONDOWN, MOUSEMOVE, the unit mask's
// shl/test, the last DefWindowProcA). Any aggregate local for the size, assigned height first, gives the original's
// registers in WM_SIZING and so in the rest of the function: RwRect, RECT, SIZE and int[2] all do, width first is 15
// bytes off, so which type it was isn't decided (RwRect, as WM_SIZE has one). A scratch switch shows the rotation: a
// case moved ahead shifts the next case's `movsx ecx/edx` to `movsx edx/eax`, the pattern this draft had.
// What's left is one jump table entry: 0x20a goes to LBUTTONUP's epilogue copy (74833e) where the original's goes to
// WM_CLOSE's (748048), as WM_TIMER's `je` does here too. The log has `merge tail n=1` of the empty `return 0` into the
// latest `return 0` before it in the epilogue's jump list, LBUTTONUP's, wherever the case is (first, last, before or
// after WM_CLOSE, before LBUTTONUP), split or swapped, as a fallthrough from WM_CLOSE, with LBUTTONUP split into its
// three cases in four orders, with `default: break;` or a result local for the last call.
// (solo19, 2026-11-14) WM_MOUSEMOVE through 16-bit locals (`short x = LOWORD(lParam); short y = HIWORD(lParam);` in
// either order, the shifts written out, y alone): the same 150 bytes, so the x and y registers follow the function's
// eax pattern, not a 16-bit variable.
// (lines, 2026-11-14) No line table to read: MainWndProc is PC-only, with no function in libGTASA.so.
// Not in NONMATCHING as InitApplication and WinMain, and through them the register arguments of the static functions,
// need it. Registers differ in WM_SIZING and WM_MOUSEMOVE, and WM_DEVICECHANGE's returns are laid out differently.
// The drive letter is unsigned (the original's `jb`). The DVD-inserted path's DefWindowProcA is the function's last one
// in the original: here cl passes the known message and wParam as constants, so the two calls don't merge; a goto to
// the last return makes them share it (300 -> 150 bytes) but isn't kept. The width/height locals, the call written inline,
// and the unit mask test either way round don't change WM_SIZING or the shl/test order.
// (ch2, 2026-11-13) The DVD loop is a `while (true)` that both outcomes break out of, as the original's two blocks after
// it each jump to the last DefWindowProcA (300 -> 150 bytes, the same size as the original now). What's left is one
// pattern: where the original loads `window` or `wParam` it skips eax (WM_SIZING's window in ecx after the height is
// pushed, SetCapture's in edx, the last DefWindowProcA's wParam and window in ecx and edx, WM_MOUSEMOVE's x and y in ecx
// and edx with lParam left in eax, `mov eax, ebx / shl eax, cl / test [ebp + 0Ch], eax` for the unit mask), and
// WM_SIZING keeps top and left in edi and esi where ours has esi and ebp. Not moved by: x and y as int locals or a POINTS,
// `(short)lParam` and `(short)(lParam >> 16)`, the mask as a local or second operand, top and left as locals. Y stored
// ahead of X changes the instructions (79 to 69 differing) but not the registers.
// (ch20, 2026-11-13) Not a merged copy, as far as case bodies go: a SetCapture for each of the three button-down
// cases makes `window` a register (379 bytes), and the button-up, destroy/close and timer cases split change nothing.
// The first difference in address order is WM_SIZING (7482ca: top and left in edi and esi, here esi and ebp, and
// `window` loaded into ecx after the height's push, here into eax ahead of `push 2`); none of those loads is a node
// of the allocator's log, so there's no priority to compare. One of SetWindowPos's three zeros made a variable (a
// probe) moves top to edx and puts the load of `window` after the push, in ecx, as the original has it, so the
// constants counted in that block do reach these registers; two or three made variables don't. Not followed further.
// (fm-2660, 2026-11-18) WM_DESTROY/WM_CLOSE, WM_KILLFOCUS and WM_SETFOCUS are the switch's last cases. WM_TIMER and 0x20a
// share WM_CLOSE's `return 0`, and cross-jumping merges the empty case into the `return 0` written last in the source
// (docs/symptoms/2026-11-14-2316-*), so WM_CLOSE's comes after every other one. The case bodies are laid out grouped by
// the jump table or compare that reaches them, in source order within each group: with WM_CLOSE last but the focus cases
// in place, its body went after WM_SETFOCUS's (42 bytes), and the empty case's position doesn't matter.
#if defined(GTA_MP)
// mp/client (mp/README.md): the window's keys, text and mouse for the chat and the gamemode's display scripts, as
// port/linux/platform/window_sdl2.cpp gives them
// 1 when the game is on a server: it goes on while its window is away
static bool MpServed()
{
    const char *server = getenv("GTASA_MP_SERVER");
    return server != NULL && server[0] != '\0';
}

// SDL's name for a key, in small letters
static void MpKeyName(WPARAM key, char *name, size_t size)
{
    name[0] = '\0';
    if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9'))
        snprintf(name, size, "%c", tolower((int)key));
    else if (key >= VK_F1 && key <= VK_F24)
        snprintf(name, size, "f%d", (int)(key - VK_F1 + 1));
    else if (key >= VK_NUMPAD0 && key <= VK_NUMPAD9)
        snprintf(name, size, "keypad %d", (int)(key - VK_NUMPAD0));
    else {
        const char *known = key == VK_RETURN    ? "return"
                            : key == VK_ESCAPE  ? "escape"
                            : key == VK_BACK    ? "backspace"
                            : key == VK_TAB     ? "tab"
                            : key == VK_SPACE   ? "space"
                            : key == VK_UP      ? "up"
                            : key == VK_DOWN    ? "down"
                            : key == VK_LEFT    ? "left"
                            : key == VK_RIGHT   ? "right"
                            : key == VK_SHIFT   ? "left shift"
                            : key == VK_CONTROL ? "left ctrl"
                            : key == VK_MENU    ? "left alt"
                            : key == VK_DELETE  ? "delete"
                            : key == VK_INSERT  ? "insert"
                            : key == VK_HOME    ? "home"
                            : key == VK_END     ? "end"
                            : key == VK_PRIOR   ? "pageup"
                            : key == VK_NEXT    ? "pagedown"
                                                : "";
        snprintf(name, size, "%s", known);
    }
}

// Text of the system's code page, as UTF-8, to the module
static void MpTypedAnsi(const char *text, int length)
{
    WCHAR wide[512];
    char utf8[1536];
    int count = MultiByteToWideChar(CP_ACP, 0, text, length, wide, 511);
    if (count <= 0)
        return;
    int bytes = WideCharToMultiByte(CP_UTF8, 0, wide, count, utf8, sizeof(utf8) - 1, NULL, NULL);
    if (bytes <= 0)
        return;
    utf8[bytes] = '\0';
    MpClientTyped(utf8);
}

// A key went down: 1 when the module took it
static bool MpKeyDown(WPARAM key, LPARAM lParam)
{
    char name[32];
    bool repeat = (lParam & (1 << 30)) != 0;
    bool command = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    MpKeyName(key, name, sizeof(name));
    if (name[0] != '\0' && MpClientKey(name, 1, repeat))
        return true;
    bool typing = MpClientTyping() != 0;
    int code = key == 'T' && !repeat && !command ? MP_KEY_OPEN
               : key == VK_RETURN ? MP_KEY_ENTER
               : key == VK_ESCAPE ? MP_KEY_ESCAPE
               : key == VK_BACK ? MP_KEY_BACKSPACE
               : key == VK_TAB ? MP_KEY_SCORES
               : key == 'G' && !repeat && !command ? MP_KEY_PASSENGER
               : MP_KEY_OTHER;
    bool taken = MpClientKeyDown(code) != 0;
    if (taken && code == MP_KEY_OPEN && !typing)
        mpSkipChar = true;
    if (taken && key == 'V' && command && OpenClipboard(NULL)) {
        HANDLE data = GetClipboardData(CF_TEXT);
        if (data != NULL) {
            const char *pasted = (const char *)GlobalLock(data);
            if (pasted != NULL) {
                MpTypedAnsi(pasted, (int)strlen(pasted));
                GlobalUnlock(data);
            }
        }
        CloseClipboard();
    }
    return taken;
}
#endif

LRESULT CALLBACK MainWndProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    // a static of the function's, as the original has it after the file's .bss (c9246c)
    static RwBool bWindowResized; // real name unknown: named from its use in WM_SIZE (was unk_c9246c)

    switch (message)
    {
    case WM_SIZE:
    {
        RwRect rect;

        rect.x = 0;
        rect.y = 0;
        rect.w = LOWORD(lParam);
        rect.h = HIWORD(lParam);

        if (bRWInitialised && rect.h > 0 && rect.w > 0)
        {
            RsEventHandler(rsCAMERASIZE, &rect);

            if (rect.w == LOWORD(lParam) || rect.h == HIWORD(lParam))
            {
                bWindowResized = FALSE;
            }
            else
            {
                WINDOWPLACEMENT placement;

                bWindowResized = TRUE;

                ReleaseCapture();
                GetWindowPlacement(window, &placement);

                if (placement.showCmd == SW_SHOWMAXIMIZED)
                {
                    SendMessageA(window, WM_WINDOWPOSCHANGED, 0, 0);
                }
            }
        }

        return 0;
    }

    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE)
        {
            AudioEngine.PauseAllSounds();
            ForegroundApp = FALSE;
            SetTimer(window, 1, (UINT)(1000.0f / RsGlobal.maxFPS), NULL);
            RsEventHandler(rsACTIVATE, (void *)FALSE);
        }
        else
        {
            AudioEngine.ResumeAllSounds();
            ShowCursor(FALSE);
            RsEventHandler(rsACTIVATE, (void *)TRUE);
            ForegroundApp = TRUE;
        }

        CPad::GetPad(0)->Clear(false, true);
        CPad::GetPad(1)->Clear(false, true);
        break;

    case WM_ACTIVATEAPP:
        if (bGammaSaved)
        {
            IDirect3DDevice9 *device = (IDirect3DDevice9 *)RwD3D9GetCurrentD3DDevice();

            if (!wParam)
            {
                if (device)
                {
                    device->SetGammaRamp(0, D3DSGR_CALIBRATE, &savedGamma);
                }
            }
            else
            {
                if (device)
                {
                    device->SetGammaRamp(0, D3DSGR_CALIBRATE, &gammaTable);
                }
            }
        }

        switch (gGameState)
        {
        case GS_START_UP:
            if (!LOWORD(wParam) && PSGLOBAL(fullScreen))
            {
                dontCreateVideoPlayer = TRUE;
            }

            break;

        case GS_LOGO_MPEG:
        case GS_INTRO_MPEG:
        {
            OAFilterState state;

            mediaControl->GetState(10, &state);

            if (!LOWORD(wParam))
            {
                if (state == 2 && mediaControl)
                {
                    if (mediaControl->Pause())
                    {
                        OutputDebugStringA("Failed to pause the MPEG");
                    }
                    else
                    {
                        videoPlayerWaitState(1);
                    }
                }
            }
            else
            {
                videoPlayerShow();

                if (state != 2 && mediaControl)
                {
                    if (mediaControl->Run())
                    {
                        OutputDebugStringA("Failed to run the MPEG");
                    }
                    else
                    {
                        videoPlayerWaitState(2);
                        SetFocus((HWND)PSGLOBAL(m_field0));
                    }
                }
            }

            break;
        }
        }

        CPad::GetPad(0)->Clear(false, true);
        CPad::GetPad(1)->Clear(false, true);
        return 0;

    case WM_SETCURSOR:
#if defined(GTA_MP)
        // mp/client: the pointer is shown while a display script's menu is open
        if (MpClientPointing()) {
            SetCursor(LoadCursorA(NULL, (LPCSTR)IDC_ARROW));
            return TRUE;
        }
#endif
        ShowCursor(FALSE);
        SetCursor(NULL);
        break;

#if defined(GTA_MP)
    case WM_CHAR:
        if (mpSkipChar) {
            mpSkipChar = false;
        } else if (wParam >= 32 && wParam != 127) {
            char typed = (char)wParam;
            MpTypedAnsi(&typed, 1);
        }
        return 0;
#endif

    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    {
        RsKeyCodes ck;

#if defined(GTA_MP)
        // mp/client: the chat and the display scripts' menus take their keys from the game
        if (MpKeyDown(wParam, lParam))
            return 0;
        mpSkipChar = false;
#endif

        if (gtaTranslateKey(&ck, lParam, (UINT)wParam))
        {
            RsKeyboardEventHandler(rsKEYDOWN, &ck);
        }

        if (wParam == VK_SHIFT)
        {
            gtaTranslateShiftKey(&ck, TRUE);
        }

#if defined(GTA_FIXES)
        // Fix from SilentPatch (MIT, by Silent): the system keys go on to DefWindowProcA too, so Alt+F4 closes the
        // game. PC kept every key message from Windows, so Alt+F4 never became WM_CLOSE
        if (message == WM_SYSKEYDOWN)
            break;
#endif
        return 0;
    }

    case WM_KEYUP:
    case WM_SYSKEYUP:
    {
        RsKeyCodes ck;

#if defined(GTA_MP)
        {
            char name[32];
            MpKeyName(wParam, name, sizeof(name));
            if (name[0] != '\0')
                MpClientKey(name, 0, 0);
            if (wParam == VK_TAB)
                MpClientKeyUp(MP_KEY_SCORES);
        }
#endif

        if (gtaTranslateKey(&ck, lParam, (UINT)wParam))
        {
            RsKeyboardEventHandler(rsKEYUP, &ck);
        }

        if (wParam == VK_SHIFT)
        {
            gtaTranslateShiftKey(&ck, FALSE);
        }

#if defined(GTA_FIXES)
        // Fix from SilentPatch (MIT, by Silent): to DefWindowProcA, as WM_SYSKEYDOWN above
        if (message == WM_SYSKEYUP)
            break;
#endif
        return 0;
    }

    case WM_SIZING:
    {
        if (bRWInitialised && gGameState == GS_PLAYING_GAME)
        {
            RsEventHandler(rsIDLE, (void *)TRUE);
        }

        RECT *rect = (RECT *)lParam;
        RwRect r;
        r.h = rect->bottom - rect->top;
        r.w = rect->right - rect->left;

        SetWindowPos(window, HWND_TOP, 0, 0, r.w, r.h, SWP_NOMOVE);
        CPostEffects::SetupBackBufferVertex();
        return 0;
    }

    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
#if defined(GTA_MP)
        MpClientMouse((short)LOWORD(lParam), (short)HIWORD(lParam));
        MpClientMouseButton(message == WM_RBUTTONDOWN ? 1 : message == WM_MBUTTONDOWN ? 2 : 0, 1);
#endif
        SetCapture(window);
        return 0;

    case WM_MOUSEMOVE:
        FrontEndMenuManager.WinMousePosX = (short)LOWORD(lParam);
        FrontEndMenuManager.WinMousePosY = (short)HIWORD(lParam);
#if defined(GTA_MP)
        MpClientMouse((short)LOWORD(lParam), (short)HIWORD(lParam));
#endif
        return 0;

    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
    case WM_MBUTTONUP:
#if defined(GTA_MP)
        MpClientMouse((short)LOWORD(lParam), (short)HIWORD(lParam));
        MpClientMouseButton(message == WM_RBUTTONUP ? 1 : message == WM_MBUTTONUP ? 2 : 0, 0);
#endif
        ReleaseCapture();
        return 0;

    case WM_TIMER:
        return 0;

    case 0x20a:  // WM_MOUSEWHEEL, which WinUser.h defines only for a later Windows than this file builds for
#if defined(GTA_MP)
        MpClientWheel((short)HIWORD(wParam) / 120);
#endif
        return 0;

    case WM_DEVICECHANGE:
        // dbt.h's DBT_DEVICEREMOVECOMPLETE (0x8004) for a DBT_DEVTYP_VOLUME (2) with DBTF_MEDIA (1) in its flags at 0x10,
        // and the drives' bits in its unit mask ([3]): numbers, as this file doesn't include dbt.h
        if (wParam == 0x8004 && ((DWORD *)lParam)[1] == 2 && AEAudioHardware.m_bInitialised &&
            AEAudioHardware.IsStreamingFromDVD() && (*(BYTE *)((char *)lParam + 0x10) & 1))
        {
            uint8 letter = AEAudioHardware.GetDVDDriveLetter();

            if (letter >= 'A' && ((1 << (letter - 'A')) & ((DWORD *)lParam)[3]))
            {
                OutputDebugStringA("About to check CD drive...");

                CTimer::m_CodePause = true;

                if (CCutsceneMgr::IsCutsceneRunning() == true)
                {
                    CCutsceneMgr::SkipCutscene();
                }

                FrontEndMenuManager.DisplayNoCDScreen();

                while (true)
                {
                    if (FrontEndMenuManager.ExitToOS)
                    {
                        OutputDebugStringA("Exiting game as Audio CD was not inserted");
                        break;
                    }

                    if (AEAudioHardware.CheckDVD())
                    {
                        OutputDebugStringA("GTA Audio DVD has been inserted");
                        CTimer::m_CodePause = false;
                        break;
                    }

                    FrontEndMenuManager.DisplayNoCDScreen();
                }
            }
        }

        break;

    case WM_USER + 13:
        if (gGameState == GS_INTRO_MPEG || gGameState == GS_LOGO_MPEG)
        {
            videoPlayerEvent();
        }

        break;

    case WM_DESTROY:
    case WM_CLOSE:
        ClipCursor(NULL);
        diRelease();
        PostQuitMessage(0);
        return 0;

    case WM_KILLFOCUS:
        ForegroundApp = FALSE;
        break;

    case WM_SETFOCUS:
        CGame::InitAfterLostFocus();
        ForegroundApp = TRUE;
        break;
    }

    return DefWindowProcA(window, message, wParam, lParam);
}

// The loop is a while: as a for, initPads inlines (weighted=61 against inlT=74, and 84 after a while), where the
// original calls it
void diPadInit()
{
    DIPROPDWORD property;
    DIDEVCAPS caps;

    // Accepted as the original's: class P1, maintainer 2026-11-20 on #3296 (was FAKEMATCH #1803). PC-only code (no
    // Android text, rows or DWARF); the while is plain, and the for inlines initPads, where the original calls it
    int i = 0;
    while (i < 2)
    {
        AllValidWinJoys.ClearJoyInfo(i);
        i++;
    }

    initPads();

    if (PSGLOBAL(m_field20))
    {
        AllValidWinJoys.JoyStickNum[0].bJoyAttachedToPort = true;

        caps.dwSize = sizeof(caps);
        ((LPDIRECTINPUTDEVICE8A)PSGLOBAL(m_field20))->GetCapabilities(&caps);

        property.diph.dwSize = sizeof(DIPROPDWORD);
        property.diph.dwHeaderSize = sizeof(DIPROPHEADER);
        property.diph.dwObj = 0;
        property.diph.dwHow = 0;

        ((LPDIRECTINPUTDEVICE8A)PSGLOBAL(m_field20))->GetProperty(DIPROP_VIDPID, &property.diph);

        AllValidWinJoys.JoyStickNum[0].wVendorID = LOWORD(property.dwData);
        AllValidWinJoys.JoyStickNum[0].wProductID = HIWORD(property.dwData);

        ControlsManager.InitDefaultControlConfigJoyPad(32);
    }

    if (PSGLOBAL(m_field24))
    {
        ((LPDIRECTINPUTDEVICE8A)PSGLOBAL(m_field24))->GetProperty(DIPROP_VIDPID, &property.diph);

        AllValidWinJoys.JoyStickNum[1].wVendorID = LOWORD(property.dwData);
        AllValidWinJoys.JoyStickNum[1].wProductID = HIWORD(property.dwData);
        AllValidWinJoys.JoyStickNum[1].bJoyAttachedToPort = true;
    }
}

// The original calls LoadIconA before it stores any member, and stores hIcon in its place after hInstance: the icon is
// worked out ahead of the structure. That keeps the instance live across the call, so cl takes the argument in esi
// (callee-saved), and WinMain's registers follow from that (docs/symptoms/2026-11-13-*-a-static-functions-register-*).
// `windowClass.hIcon = LoadIconA(...)` written first stores hIcon first (2 instructions off)
static BOOL InitApplication(HANDLE instance)
{
    WNDCLASSA windowClass;
    HICON icon = LoadIconA((HINSTANCE)instance, MAKEINTRESOURCEA(100));

    windowClass.style = CS_BYTEALIGNWINDOW;
    windowClass.lpfnWndProc = MainWndProc;
    windowClass.cbClsExtra = 0;
    windowClass.cbWndExtra = 0;
    windowClass.hInstance = (HINSTANCE)instance;
    windowClass.hIcon = icon;
    windowClass.hCursor = LoadCursorA(NULL, IDC_ARROW);
    windowClass.hbrBackground = NULL;
    windowClass.lpszMenuName = NULL;
    windowClass.lpszClassName = AppClassName;

    return RegisterClassA(&windowClass);
}

// What isn't the obvious text here (ch2, 2026-11-13): InitApplication takes the instance in esi (see there), which put
// instance, argc, the loop counters, the constant 1 and SystemParametersInfoA in the original's registers; `rect` is
// scoped to its block (it shares its slot with GetMouseSetUp's result: the frame was 0x10 bigger); the two early tests
// are two ifs (the first return then pops ebx alone, ahead of the other pushes); the command line is in a local
// (GetCommandLineA is called before &argc is pushed); and GetAltJustDown/GetTabJustDown return bool (`test al, al`).
// The original calls SetWindowLongA in two places sharing one SetWindowPos call, as the if/else below gives, and shares
// the title movie's CreateVideoPlayer call between the two languages' arms, which the if/else gives once cmdShow is in
// esi (a ?: for the name is worse).
// The title movies' skip test is written once per state (ch22): in it the original has `mov ecx, eax` ahead of `add
// esp, 4` after the first GetPad(0), for NewState.CheckForInput(). The scheduler ties the two (priority 7168), so the
// block's own order decides, and it has the copy first where two copies of a call were merged
// (docs/symptoms/2026-11-13-1344-a-this-copy-*). Not moving it with one body: brackets round the call, the member or the
// whole operand, `(&...)->`, a cast to CControllerState *, an inline taking the pad, the pad or the state assigned to
// a local inside the test, `== true`, `!= false`, GetJoyButtonJustDown() in brackets or `!= 0`, the `||` chain split
// into an if/else if after its second or third test
int WINAPI WinMain(HINSTANCE instance, HINSTANCE prevInstance, LPSTR cmdLine, int cmdShow)
{
    int argc;
    char **argv;
    RwV2d pos;
    MSG message;
    WINDOWPLACEMENT placement;
    STICKYKEYS savedStickyKeys;
    STICKYKEYS stickyKeys;
    bool8 firstRun = true;
    int i;

    SystemParametersInfoA(SPI_SETFOREGROUNDLOCKTIMEOUT, 0, 0, SPIF_SENDCHANGE);

#if defined(NONMATCHING)
    // a restart for another renderer (#4688): the old process gone first
    WaitForRestartedProcess();
#endif

    if (isAlreadyRunning())
    {
        return FALSE;
    }

    if (RsEventHandler(rsINITIALIZE, NULL) == rsEVENTERROR)
    {
        return FALSE;
    }

    if (!InitApplication(instance))
    {
        return FALSE;
    }

    char *commandLine = GetCommandLineA();

    argv = CommandLineToArgv(commandLine, &argc);

    for (i = 1; i < argc; i++)
    {
        RsEventHandler(rsPREINITCOMMANDLINE, argv[i]);
    }

    PSGLOBAL(m_field0) = InitInstance(instance);

    if (!PSGLOBAL(m_field0))
    {
        return FALSE;
    }

    PSGLOBAL(m_field4) = instance;

    ControlsManager.MakeControllerActionsBlank();
    ControlsManager.InitDefaultControlConfiguration();

    if (SUCCEEDED(unused_DiCreate8()))
    {
        DInput_InitMouseDevice(false);
        diPadInit();
    }

    ControlsManager.InitDefaultControlConfigMouse(MousePointerStateHelper.GetMouseSetUp(),
                                                  FrontEndMenuManager.m_ControlMethod == CONTROL_METHOD_MOUSE_KEYBOARD);

#if defined(NONMATCHING)
    // the saved renderer's driver, before RenderWare starts (#4688)
    SelectSavedRenderer();
#endif

    if (!RsEventHandler(rsRWINITIALIZE, PSGLOBAL(m_field0)))
    {
        DestroyWindow((HWND)PSGLOBAL(m_field0));
#if defined(NONMATCHING)
        // a renderer that didn't start (no OpenGL 4.1, say): why, now and in the next start's dialog; after the
        // window's gone, which would hide the message
        RendererStartFailed();
#endif
        RsEventHandler(rsTERMINATE, NULL);
        return FALSE;
    }
#if defined(NONMATCHING)
    RendererStarted();
#endif

    if (bMultipleMonitors)
    {
        if (PSGLOBAL(fullScreen))
        {
            SetWindowLongA((HWND)PSGLOBAL(m_field0), GWL_STYLE, WS_POPUP);
            SetWindowPos((HWND)PSGLOBAL(m_field0), NULL, 0, 0, 0, 0,
                         SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
        }
    }
    else
    {
        SetWindowLongA((HWND)PSGLOBAL(m_field0), GWL_STYLE, WS_POPUP);
        SetWindowPos((HWND)PSGLOBAL(m_field0), NULL, 0, 0, 0, 0,
                     SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
    }

#if defined(GTA_MP)
    MpClientStart();
#endif

    for (i = 1; i < argc; i++)
    {
        RsEventHandler(rsCOMMANDLINE, argv[i]);
    }

    {
        RwRect rect;

        rect.x = 0;
        rect.y = 0;
        rect.w = RsGlobal.screenWidth;
        rect.h = RsGlobal.screenHeight;

        RsEventHandler(rsCAMERASIZE, &rect);
    }

    SystemParametersInfoA(SPI_SETSCREENSAVEACTIVE, 0, 0, SPIF_SENDCHANGE);
    SystemParametersInfoA(SPI_SETPOWEROFFACTIVE, 0, 0, SPIF_SENDCHANGE);
    SystemParametersInfoA(SPI_SETLOWPOWERACTIVE, 0, 0, SPIF_SENDCHANGE);

    savedStickyKeys.cbSize = sizeof(STICKYKEYS);
    stickyKeys.cbSize = sizeof(STICKYKEYS);

    SystemParametersInfoA(SPI_GETSTICKYKEYS, sizeof(STICKYKEYS), &savedStickyKeys, SPIF_SENDCHANGE);

    stickyKeys.dwFlags = SKF_TWOKEYSOFF;

    SystemParametersInfoA(SPI_SETSTICKYKEYS, sizeof(STICKYKEYS), &stickyKeys, SPIF_SENDCHANGE);

    ShowWindow((HWND)PSGLOBAL(m_field0), cmdShow);
    UpdateWindow((HWND)PSGLOBAL(m_field0));

    CFileMgr::SetDirMyDocuments();

    s_native file = CFileMgr::OpenFile("gta_sa.set", "rb");

    if (file)
    {
        if (!ControlsManager.LoadSettings(file))
        {
            ControlsManager.ReinitControls();
        }

        CFileMgr::CloseFile(file);
    }

    CFileMgr::SetDir("");

    SetErrorMode(SEM_FAILCRITICALERRORS);

    while (true)
    {
        pos.x = RsGlobal.screenWidth * 0.5f;
        pos.y = RsGlobal.screenHeight * 0.5f;

        bRWInitialised = TRUE;

        RsMouseSetPos(&pos);

        placement.length = sizeof(WINDOWPLACEMENT);

        gamma.init();

        while (!RsGlobal.quit && !FrontEndMenuManager.m_WantsToRestartGame)
        {
            if (PeekMessageA(&message, NULL, 0, 0, PM_REMOVE | PM_NOYIELD))
            {
                if (message.message == WM_QUIT)
                {
                    break;
                }

                TranslateMessage(&message);
                DispatchMessageA(&message);
            }
#if defined(GTA_MP)
            else if (ForegroundApp || MpServed())  // on a server the game goes on while its window is away
#else
            else if (ForegroundApp)
#endif
            {
                switch (gGameState)
                {
                case GS_START_UP:
                    CLoadingScreen::LoadSplashes(true, false);
                    CLoadingScreen::Init(true, true);
                    CLoadingScreen::DoPCTitleFadeIn();
                    CLoadingScreen::DoPCTitleFadeOut();
                    CLoadingScreen::Shutdown(false);
                    CLoadingScreen::LoadSplashes(true, true);
                    CLoadingScreen::Init(true, true);
                    CLoadingScreen::DoPCTitleFadeIn();
                    CLoadingScreen::DoPCTitleFadeOut();
                    CLoadingScreen::Shutdown(false);
                    gGameState = GS_INIT_LOGO_MPEG;
                    break;

                case GS_INIT_LOGO_MPEG:
                    if (!dontCreateVideoPlayer)
                    {
                        CreateVideoPlayer(cmdShow, "movies\\Logo.mpg");
                    }

                    gGameState = GS_LOGO_MPEG;
                    break;

                // One copy of the skip test per state, which cross-jumping merges into the one block both table
                // entries point at. With one body under both labels cl puts `add esp, 4` ahead of `mov ecx, eax` after
                // the first GetPad(0) (5 bytes), and splitting the || chain leaves the same 5. (fmb, 2026-11-20) Was
                // FAKEMATCH #2252, now a note: PC-only code with no row anywhere, two copies are plain C (a macro
                // shared by both states would be the same text), and every other plain form measured differs, so it's
                // taken as PC's own source
                case GS_LOGO_MPEG:
                    CPad::UpdatePads();

                    if (dontCreateVideoPlayer || ControlsManager.GetJoyButtonJustDown() ||
                        CPad::GetPad(0)->NewState.CheckForInput() || CPad::GetPad(0)->GetLeftMouseButtonJustDown() ||
                        CPad::GetPad(0)->GetReturnJustDown() || CPad::GetPad(0)->GetKeyJustDown(' ') ||
                        CPad::GetPad(0)->GetAltJustDown() || CPad::GetPad(0)->GetTabJustDown())
                    {
                        gGameState++;
                    }

                    break;

                case GS_INTRO_MPEG:
                    CPad::UpdatePads();

                    if (dontCreateVideoPlayer || ControlsManager.GetJoyButtonJustDown() ||
                        CPad::GetPad(0)->NewState.CheckForInput() || CPad::GetPad(0)->GetLeftMouseButtonJustDown() ||
                        CPad::GetPad(0)->GetReturnJustDown() || CPad::GetPad(0)->GetKeyJustDown(' ') ||
                        CPad::GetPad(0)->GetAltJustDown() || CPad::GetPad(0)->GetTabJustDown())
                    {
                        gGameState++;
                    }

                    break;

                case GS_INIT_INTRO_MPEG:
                    if (mediaControl)
                    {
                        mediaControl->Stop();
                    }

                    ReleaseVideoPlayer();

                    if (FrontEndMenuManager.OS_Language == LANG_FRENCH || FrontEndMenuManager.OS_Language == LANG_GERMAN)
                    {
                        CreateVideoPlayer(cmdShow, "movies\\GTAtitlesGER.mpg");
                    }
                    else
                    {
                        CreateVideoPlayer(cmdShow, "movies\\GTAtitles.mpg");
                    }

                    gGameState = GS_INTRO_MPEG;
                    break;

                case GS_INIT_ONCE:
                    if (mediaControl)
                    {
                        mediaControl->Stop();
                    }

                    ReleaseVideoPlayer();

                    CLoadingScreen::Init(true, false);
                    CLoadingScreen::DoPCTitleFadeIn();

                    if (!CGame::InitialiseEssentialsAfterRW())
                    {
                        RsGlobal.quit = TRUE;
                    }

                    CGame::InitialiseCoreDataAfterRW();

                    gGameState = GS_INIT_FRONTEND;

                    isAnisotropySupported();
                    break;

                case GS_INIT_FRONTEND:
                    FrontEndMenuManager.m_field33 = true;
                    FrontEndMenuManager.m_MainMenu = true;

                    if (videoModeNotSelected)
                    {
                        FrontEndMenuManager.m_PrefsResolution = GcurSelVM;
                        FrontEndMenuManager.m_PrefsResolutionDisp = GcurSelVM;
                        videoModeNotSelected = FALSE;
                    }

                    gGameState = GS_FRONTEND;

                    CLoadingScreen::DoPCTitleFadeOut();
                    break;

                case GS_FRONTEND:
                    GetWindowPlacement((HWND)PSGLOBAL(m_field0), &placement);

                    if (placement.showCmd != SW_SHOWMINIMIZED)
                    {
                        RsEventHandler(rsFRONTENDIDLE, NULL);
                    }

#if defined(GTA_MP)
                    // on a server the game leaves the menu at once, as "start game" does (the Linux port's
                    // $GTASA_PORT_PLAY): the menu's exit also ends the user pause its opening started
                    if (MpServed() && FrontEndMenuManager.m_field5c)
                    {
                        FrontEndMenuManager.m_field5c = false;
                        CTimer::EndUserPause();
                    }
#endif
                    if (FrontEndMenuManager.m_field5c && !FrontEndMenuManager.WantsToLoad)
                    {
                        break;
                    }

                    gGameState = GS_INIT_PLAYING_GAME;

                    if (!FrontEndMenuManager.WantsToLoad)
                    {
                        break;
                    }

                case GS_INIT_PLAYING_GAME:
                    AudioEngine.StartLoadingTune();
                    InitialiseGame();
                    gGameState = GS_PLAYING_GAME;
                    FrontEndMenuManager.m_MainMenu = false;
                    AudioEngine.InitialisePostLoading();
                    break;

                case GS_PLAYING_GAME:
                {
#if defined(GTA_MP)
                    MpClientFrame();
#endif
#if defined(GTA_FIXES)
                    if (bRWInitialised)  // the frame limit (#4932)
                    {
                        WaitForFrameLimit();
                        RsEventHandler(rsIDLE, (void *)TRUE);
                    }
#else
                    float cycles = (float)CTimer::GetCurrentTimeInCycles();
                    float ms = cycles / (float)CTimer::GetCyclesPerMillisecond();

                    if (bRWInitialised)
                    {
                        if ((!FrontEndMenuManager.m_PrefsFrameLimiter && CReplay::Mode != REPLAY_MODE_PLAYBACK &&
                             !AudioEngine.IsBeatInfoPresent()) ||
                            1000.0f / RsGlobal.maxFPS < ms)
                        {
                            RsEventHandler(rsIDLE, (void *)TRUE);
                        }
                    }
#endif

                    break;
                }
                }

                if (!bWindowActive)
                {
                    bWindowActive = TRUE;
                }
            }
            else
            {
                if (bWindowActive == TRUE)
                {
                    bWindowActive = FALSE;
                }

                Sleep(100);
            }
        }

        bRWInitialised = FALSE;

        FrontEndMenuManager.UnloadTextures();

        if (!FrontEndMenuManager.m_WantsToRestartGame)
        {
            break;
        }

        CCheat::ResetCheats();
        CPad::StopPadsShaking();
        CTimer::Stop();

        if (FrontEndMenuManager.WantsToLoad)
        {
            CGame::ShutDownForRestart();
            CGame::InitialiseWhenRestarting();
            FrontEndMenuManager.WantsToLoad = false;
        }
        else if (firstRun)
        {
            CTimer::Stop();
            gGameState = FrontEndMenuManager.m_field5e == 1 ? GS_INIT_FRONTEND : GS_INIT_PLAYING_GAME;
        }
        else
        {
            CCheat::ResetCheats();
            CGame::ShutDownForRestart();
            CTimer::Stop();
            CGame::InitialiseWhenRestarting();
        }

        firstRun = false;
        FrontEndMenuManager.m_field5e = false;
        FrontEndMenuManager.m_WantsToRestartGame = false;
    }

#if defined(GTA_MP)
    // before the game shuts down: the module takes its remote players out of the game while it's still whole
    MpClientStop();
#endif
    if (gGameState == GS_PLAYING_GAME)
    {
        CGame::Shutdown();
    }

    AudioEngine.Shutdown();
    FreeVideoModeList();
    RsEventHandler(rsRWTERMINATE, NULL);
    DestroyWindow((HWND)PSGLOBAL(m_field0));
    RsEventHandler(rsTERMINATE, NULL);
    free(argv);
    ShowCursor(TRUE);
    SystemParametersInfoA(SPI_SETSTICKYKEYS, sizeof(STICKYKEYS), &savedStickyKeys, SPIF_SENDCHANGE);
    SystemParametersInfoA(SPI_SETPOWEROFFACTIVE, 1, 0, SPIF_SENDCHANGE);
    SystemParametersInfoA(SPI_SETLOWPOWERACTIVE, 1, 0, SPIF_SENDCHANGE);
    SystemParametersInfoA(SPI_SETSCREENSAVEACTIVE, 1, 0, SPIF_SENDCHANGE);
    CMemoryMgr::Shutdown();
    SetErrorMode(0);

    return (int)message.wParam;
}
