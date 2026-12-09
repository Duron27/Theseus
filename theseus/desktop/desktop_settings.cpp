// desktop_settings.cpp: the desktop.ini table. Every setting the desktop
// keeps is one row here; Load/SaveDesktopSettings and the settings screens
// all read it.

#include "std.h"
#include "dashapp.h"
#include "app_paths.h"
#include "panel_shared.h"
#include "settings_schema.h"
#include "audio_sdl.h"
#include "media_player.h"
#include "virtual_games.h"
#include "pads.h"
#include "console_mode.h"
#include "host.h"
#include "xbox_vgames.h"

extern char s_xemuPath[512];
extern char s_pcsx2Path[512];
extern char g_qcowPath[512];
extern char s_steamPath[512];
extern char s_retroarchPath[512];
extern char s_esdePath[512];
extern char s_xboxGamesDir[512];
extern char s_xboxRootDir[512];
extern char s_xbeLoaderPath[512];
extern bool g_showRetroArchTab, g_showSteamTab, g_showEsdeTab;
extern bool g_retroarchFullscreen, g_returnAfterGame;
extern int  g_audioBufferFrames;
extern int  g_startupMode;
extern bool g_bUseOnScreenKeyboard, g_bShowBootAnimation;
extern bool g_menuBarAutoHide, g_padModeEnabled;
extern bool g_welcomeDone;
extern bool g_bEmulateXboxRes;
extern float g_masterVolume;
extern bool g_useMilkdropViz, g_showAlbumCover;
extern char g_musicRoot[512], g_moviesRoot[512], g_tvRoot[512];
extern char g_tmdbKey[128], g_romsDir[512];
extern bool g_fetchGameArt;
extern char g_steamGridDbKey[128];
extern char g_plexToken[256], g_plexClientId[64];
extern char g_xcloudRefreshToken[2048];
extern char g_jellyfinUrl[512], g_jellyfinToken[256], g_jellyfinUserId[64];
extern char g_jellyfinClientId[64], g_jellyfinUserName[128];

// The dashboard writes these itself through Q:\System\config.ini, which is
// this same file. The skin editor sets the skin too.
static char s_use720p[8]        = "Yes";
static char s_useProgressive[8] = "Yes";
char g_currentSkin[64]          = "Stock";

// What desktop.ini says. g_startupMode is this run's mode, which
// --dashboard / --development can override without it being saved.
static int s_startupModeSaved = 0;
static void ApplyStartupMode() { g_startupMode = s_startupModeSaved; }

// The same game from two sources shows once, from the best one.
bool g_hideDuplicateGames = true;
static void ApplyDuplicates() { g_vgames.generation++; }

// What the OS says, not desktop.ini: the login entry is the setting.
static bool s_startAtLogin = false;
static void ApplyStartAtLogin()
{
    if (!Host_SetStartAtLogin(s_startAtLogin))
        fprintf(stderr, "[Console] couldn't %s the login entry\n", s_startAtLogin ? "add" : "remove");
    s_startAtLogin = Host_StartAtLogin();
}

static void ApplyMsaa()       { g_msaaChangeRequested = true; }
static void ApplyVsync()      { g_vsyncChangeRequested = true; }
static void ApplyDisplay()    { g_displayChangeRequested = true; }
static void ApplyProjection() { TheseusSetProjectionDirty(); }
// A new library folder is read right away, like the Refresh buttons.
extern "C" void MediaDB_ScanAndCache();
static void ApplyMusic()   { DashMusic_Scan(DashMusic_GetConfiguredRoot()); }
static void ApplyLibrary() { MediaDB_ScanAndCache(); }
static void ApplyVolume()
{
    DashAudio_SetMasterVolume(g_masterVolume);
    MediaPlayer_SetMasterVolume(g_masterVolume);
}

static const int   kStartupVals[] = { 0, 1, 2 };
static const char* kStartupLbl[]  = { "Ask Each Time", "Dashboard", "Development" };
static const char* kStartupTok[]  = { "", "dashboard", "development" };

// Turning it on buzzes once, so you know it works.
static void ApplyRumble() { if (g_padRumble) Pads_Rumble(0.5f, 150); }

static const int   kPadStyleVals[] = { 0, 1, 2, 3 };
static const char* kPadStyleLbl[]  = { "Match the Pad", "Xbox", "PlayStation", "Nintendo" };
static const char* kPadStyleTok[]  = { "auto", "xbox", "playstation", "nintendo" };

static const int   kMsaaVals[] = { 0, 2, 4, 8 };
static const char* kMsaaLbl[]  = { "Off", "2x", "4x", "8x" };

// bgfx has no adaptive vsync; 1 is an old "on" and still loads.
static const int   kVsyncVals[] = { 0, 2 };
static const char* kVsyncLbl[]  = { "On", "Off" };

static const int   kFpsVals[] = { 0, 30, 60, 90, 120, 144, 240 };
static const char* kFpsLbl[]  = { "Unlimited", "30", "60", "90", "120", "144", "240" };

static const int   kRendVals[] = { 0, 1, 2, 3, 4, 5 };
static const char* kRendLbl[]  = { "Auto", "Direct3D 11", "Vulkan", "OpenGL", "Metal", "OpenGL ES" };
static const char* kRendTok[]  = { "auto", "d3d11", "vulkan", "opengl", "metal", "opengles|gles" };

static const int   kResVals[] = { 0, 720, 1080, 1440, 2160 };
static const char* kResLbl[]  = { "Native", "720p", "1080p", "1440p (2K)", "2160p (4K)" };

// The guide's palette (ui_overlay_style.cpp's themes, in their order).
int g_guideTheme = 0;
static const int   kThemeVals[] = { 0, 1, 2 };
static const char* kThemeLbl[]  = { "Dashboard Green", "Blue", "Red" };
static const char* kThemeTok[]  = { "green", "blue", "red" };

static const int   kModeVals[] = { 0, 1, 2 };
static const char* kModeLbl[]  = { "Windowed", "Borderless", "Fullscreen" };

// The Xbox page: xbeloader's options, written to its env file at launch.
static const int   kXScaleVals[] = { 1, 2, 4 };
static const char* kXScaleLbl[]  = { "Native (640x480)", "2x (1280x960)", "4x (2560x1920)" };
#if !defined(__ORBIS__) && !defined(__XSDK__) && !defined(THESEUS_HOST_X360)
static const int   kXRunVals[]   = { 0, 1 };
static const char* kXRunLbl[]    = { "xbeloader", "xemu" };
static const char* kXRunTok[]    = { "xbeloader", "xemu" };
#endif
static const int   kXRendVals[]  = { 0, 1 };
static const char* kXRendLbl[]   = { "Vulkan", "Software" };
static const char* kXRendTok[]   = { "vulkan", "software" };
static const int   kXAnisoVals[] = { 0, 2, 4, 8, 16 };
static const char* kXAnisoLbl[]  = { "Off", "2x", "4x", "8x", "16x" };
static const int   kXLangVals[]  = { 1, 2, 3, 4, 5, 6, 7, 8, 9 };
static const char* kXLangLbl[]   = { "English", "Japanese", "German", "French", "Spanish", "Italian",
                                     "Korean", "Chinese", "Portuguese" };
static const int   kXCpuVals[]   = { 0, 1 };
static const char* kXCpuLbl[]    = { "One Core (Like the Xbox)", "All Cores" };
static const char* kXCpuTok[]    = { "one", "all" };
static const int   kXClockVals[] = { 0, 1 };
static const char* kXClockLbl[]  = { "Xbox (733 MHz)", "Host" };
static const char* kXClockTok[]  = { "xbox", "host" };
static const int   kXMangoVals[] = { 0, 1, 2, 4 };
static const char* kXMangoLbl[]  = { "Off", "FPS Only", "Compact Bar", "Detailed" };
static const char* kXMangoTok[]  = { "off", "fps", "bar", "detailed" };
static const int   kXWinVals[]   = { 1, 2, 3, 4 };
static const char* kXWinLbl[]    = { "1x", "2x", "3x", "4x" };

#define ENUM(v, l, t) (int)(sizeof(v) / sizeof(v[0])), v, l, t
#define NOENUM 0, NULL, NULL, NULL

#define S_BOOL(key, sec, page, label, var, def, fl) \
    { key, sec, page, label, SK_BOOL, &var, 0, def, fl, NOENUM, 0, 0, 0, NULL, NULL }
#define S_PATH(key, sec, page, label, var, fl) \
    { key, sec, page, label, SK_PATH, var, (int)sizeof(var), "", fl, NOENUM, 0, 0, 0, NULL, NULL }
#define S_FOLDER(key, sec, page, label, var, fn) \
    { key, sec, page, label, SK_PATH, var, (int)sizeof(var), "", 0, NOENUM, 0, 0, 0, NULL, fn }
#define S_STR(key, sec, page, label, var, def, fl) \
    { key, sec, page, label, SK_STRING, var, (int)sizeof(var), def, fl, NOENUM, 0, 0, 0, NULL, NULL }
#define S_CRT(key, label, field, def, lo, hi) \
    { key, "CRT", "Display", label, SK_FLOAT, &g_crt.field, 0, def, 0, NOENUM, lo, hi, 0.05f, NULL, NULL }

static const SettingDef kDefs[] = {
    S_PATH("XemuPath",      "Desktop", "Games",   "xemu Path",        s_xemuPath, 0),
    S_PATH("Pcsx2Path",     "Desktop", "Games",   "PCSX2 Path",       s_pcsx2Path, 0),
    S_PATH("QcowPath",      "Desktop", "General", "xemu Hard Disk",  g_qcowPath, 0),
    S_PATH("SteamPath",     "Desktop", "Games",   "Steam Folder",     s_steamPath, 0),
    S_PATH("RetroArchPath", "Desktop", "Games",   "RetroArch Folder", s_retroarchPath, 0),
    S_PATH("EsdePath",      "Desktop", "Games",   "ES-DE Folder",     s_esdePath, 0),
    S_PATH("XboxRootDir",   "Desktop", "Xbox",   "Xbox Root Folder (Games, C/E/F/G)", s_xboxRootDir, 0),
    S_PATH("XboxGamesDir",  "Desktop", "Xbox",   "Xbox Games Folder", s_xboxGamesDir, 0),
    S_PATH("XbeLoaderPath", "Desktop", "Xbox",   "Xbox Emulator (xbeloader)", s_xbeLoaderPath, 0),
    S_BOOL("ShowEsdeTab",   "Desktop", "Games",   "ES-DE Tab", g_showEsdeTab, "1", 0),
    S_BOOL("RetroArchFullscreen", "Desktop", "Games", "RetroArch Fullscreen", g_retroarchFullscreen, "1", 0),
    S_BOOL("ReturnAfterGame", "Desktop", "Games", "Return After a Game", g_returnAfterGame, "1", 0),
    { "AudioBufferFrames", "Desktop", "Audio", "Audio Buffer", SK_INT, &g_audioBufferFrames, 0, "1024",
      SF_RESTART | SF_HIDDEN, NOENUM, 0, 0, 256, NULL, NULL },
    S_BOOL("ShowRetroArchTab", "Desktop", "Games", "RetroArch Tab", g_showRetroArchTab, "1", 0),
    S_BOOL("ShowSteamTab",     "Desktop", "Games", "Steam Tab",     g_showSteamTab,     "1", 0),
    { "StartupMode", "Desktop", "General", "When UIX Desktop Starts", SK_ENUM, &s_startupModeSaved, 0, "", 0,
      ENUM(kStartupVals, kStartupLbl, kStartupTok), 0, 0, 0, NULL, ApplyStartupMode },
    { "ConsoleMode", "Desktop", "General", "Console Mode", SK_BOOL, &g_consoleMode, 0, "0", 0,
      NOENUM, 0, 0, 0, NULL, ApplyDisplay },
    { "StartAtLogin", "Desktop", "General", "Start at Login", SK_BOOL, &s_startAtLogin, 0, "0", SF_LIVE,
      NOENUM, 0, 0, 0, NULL, ApplyStartAtLogin },
    S_BOOL("UseOnScreenKeyboard", "Desktop", "General", "On-Screen Keyboard Only", g_bUseOnScreenKeyboard, "0", 0),
    S_BOOL("ShowBootAnimation",   "Desktop", "General", "Boot Animation",          g_bShowBootAnimation,   "1", 0),
#if defined(THESEUS_HOST_X360)
#  define THESEUS_MSAA_DEFAULT "0"   // vulkan4xenon: no multisampled D32S8 depth
#else
#  define THESEUS_MSAA_DEFAULT "4"
#endif
    { "MSAA", "Desktop", "Display", "Anti-Aliasing", SK_ENUM, &g_msaaSamples, 0, THESEUS_MSAA_DEFAULT, SF_STRICT,
      ENUM(kMsaaVals, kMsaaLbl, NULL), 0, 0, 0, NULL, ApplyMsaa },
    { "Vsync", "Desktop", "Display", "VSync", SK_ENUM, &g_vsyncMode, 0, "0", 0,
      ENUM(kVsyncVals, kVsyncLbl, NULL), 0, 2, 0, NULL, ApplyVsync },
    S_BOOL("MenuBarAutoHide", "Desktop", "General", "Auto-Hide Menu Bar", g_menuBarAutoHide, "1", 0),
    S_BOOL("PadMode",         "Desktop", "General", "Controller Tools",   g_padModeEnabled,  "1", SF_HIDDEN),
    S_BOOL("WelcomeDone",     "Desktop", "General", "Welcome Shown",      g_welcomeDone,     "0", SF_HIDDEN),
    { "EmulateXboxRes", "Desktop", "Display", "Emulate Xbox Resolution", SK_BOOL, &g_bEmulateXboxRes, 0, "1", 0,
      NOENUM, 0, 0, 0, NULL, ApplyProjection },
    { "FpsCap", "Desktop", "Display", "Frame Rate Limit", SK_ENUM, &g_fpsCap, 0, "0", 0,
      ENUM(kFpsVals, kFpsLbl, NULL), 0, 100000, 0, NULL, NULL },
    S_BOOL("Hwdec", "Desktop", "Display", "Hardware Video Decode", g_hwdec, "0", 0),
    { "MasterVolume", "Desktop", "Audio", "Master Volume", SK_FLOAT, &g_masterVolume, 0, "1.000",
      SF_PERCENT | SF_CLAMP, NOENUM, 0.0f, 1.0f, 0.05f, NULL, ApplyVolume },
    S_BOOL("UseMilkdropViz", "Desktop", "Audio", "projectM Visualizer", g_useMilkdropViz, "0", 0),
    S_BOOL("ShowAlbumCover", "Desktop", "Audio", "Album Cover in Orb",  g_showAlbumCover, "0", 0),
    { "Renderer", "Desktop", "Display", "Renderer", SK_ENUM, &g_rendererPref, 0, "auto", SF_RESTART,
      ENUM(kRendVals, kRendLbl, kRendTok), 0, 0, 0, NULL, NULL },
    { "Resolution", "Desktop", "Display", "Resolution", SK_ENUM, &g_windowResolution, 0, "720", SF_STRICT,
      ENUM(kResVals, kResLbl, NULL), 0, 0, 0, NULL, ApplyDisplay },
    { "DisplayMode", "Desktop", "Display", "Display Mode", SK_ENUM, &g_windowMode, 0, "0", SF_STRICT,
      ENUM(kModeVals, kModeLbl, NULL), 0, 0, 0, NULL, ApplyDisplay },

    { "GuideTheme", "Desktop", "Display", "Guide Color", SK_ENUM, &g_guideTheme, 0, "green", SF_STRICT,
      ENUM(kThemeVals, kThemeLbl, kThemeTok), 0, 0, 0, NULL, NULL },

#if !defined(__ORBIS__) && !defined(__XSDK__) && !defined(THESEUS_HOST_X360)
    { "XboxRunWith", "Xbox", "Xbox", "Run Games With", SK_ENUM, &g_xboxEmu.runner, 0, "xbeloader", SF_STRICT,
      ENUM(kXRunVals, kXRunLbl, kXRunTok), 0, 0, 0, NULL, NULL },
#endif
    { "XboxRenderScale", "Xbox", "Xbox", "Render Resolution", SK_ENUM, &g_xboxEmu.renderScale, 0, "4", SF_STRICT,
      ENUM(kXScaleVals, kXScaleLbl, NULL), 0, 0, 0, NULL, NULL },
    { "XboxRenderer", "Xbox", "Xbox", "Graphics", SK_ENUM, &g_xboxEmu.renderer, 0, "vulkan", SF_STRICT,
      ENUM(kXRendVals, kXRendLbl, kXRendTok), 0, 0, 0, NULL, NULL },
    S_BOOL("XboxFXAA",        "Xbox", "Xbox", "FXAA",                  g_xboxEmu.fxaa,        "0", 0),
    { "XboxAnisotropic", "Xbox", "Xbox", "Anisotropic Filtering", SK_ENUM, &g_xboxEmu.aniso, 0, "0", SF_STRICT,
      ENUM(kXAnisoVals, kXAnisoLbl, NULL), 0, 0, 0, NULL, NULL },
    S_BOOL("XboxWidescreen",  "Xbox", "Xbox", "Widescreen (16:9)",     g_xboxEmu.widescreen,  "1", 0),
    S_BOOL("XboxProgressive", "Xbox", "Xbox", "480p",                  g_xboxEmu.progressive, "0", 0),
    S_BOOL("XboxInWindow",    "Xbox", "Xbox", "Play in the Dashboard Window", g_xboxEmu.inWindow, "1", 0),
    S_BOOL("XboxFullscreen",  "Xbox", "Xbox", "Own Window Fullscreen", g_xboxEmu.fullscreen,  "0", 0),
    { "XboxWindowScale", "Xbox", "Xbox", "Own Window Size", SK_ENUM, &g_xboxEmu.windowScale, 0, "2", SF_STRICT,
      ENUM(kXWinVals, kXWinLbl, NULL), 0, 0, 0, NULL, NULL },
    S_BOOL("XboxVSync",       "Xbox", "Xbox", "VSync",                 g_xboxEmu.vsync,       "1", 0),
    { "XboxMangoHud", "Xbox", "Xbox", "MangoHud Overlay", SK_ENUM, &g_xboxEmu.mangohud, 0, "off", SF_STRICT,
      ENUM(kXMangoVals, kXMangoLbl, kXMangoTok), 0, 0, 0, NULL, NULL },
    S_BOOL("XboxAudio",       "Xbox", "Xbox", "Sound",                 g_xboxEmu.audio,       "1", 0),
    S_BOOL("XboxKeyboardPad", "Xbox", "Xbox", "Keyboard as Controller", g_xboxEmu.keyboardPad, "1", 0),
    S_BOOL("XboxMouseLook",   "Xbox", "Xbox", "Mouse as Right Stick",  g_xboxEmu.mouseLook,   "1", 0),
    { "XboxMouseSens", "Xbox", "Xbox", "Mouse Sensitivity", SK_FLOAT, &g_xboxEmu.mouseSens, 0, "1.00",
      SF_CLAMP, NOENUM, 0.25f, 4.0f, 0.25f, "%.2f", NULL },
    S_BOOL("XboxInvertY",     "Xbox", "Xbox", "Invert Mouse Y",        g_xboxEmu.invertY,     "0", 0),
    S_BOOL("XboxRumble",      "Xbox", "Xbox", "Controller Rumble",     g_xboxEmu.rumble,      "1", 0),
    { "XboxLanguage", "Xbox", "Xbox", "Console Language", SK_ENUM, &g_xboxEmu.language, 0, "1", SF_STRICT,
      ENUM(kXLangVals, kXLangLbl, NULL), 0, 0, 0, NULL, NULL },
    S_BOOL("XboxNetwork",     "Xbox", "Xbox", "Network",               g_xboxEmu.network,     "1", 0),
    { "XboxCpuMode", "Xbox", "Xbox", "Game Threads", SK_ENUM, &g_xboxEmu.cpuMode, 0, "one", SF_STRICT,
      ENUM(kXCpuVals, kXCpuLbl, kXCpuTok), 0, 0, 0, NULL, NULL },
    S_BOOL("XboxThreadPriorities", "Xbox", "Xbox", "Game Thread Priorities", g_xboxEmu.threadPrio, "1", 0),
    { "XboxClock", "Xbox", "Xbox", "CPU Clock", SK_ENUM, &g_xboxEmu.clock, 0, "xbox", SF_STRICT,
      ENUM(kXClockVals, kXClockLbl, kXClockTok), 0, 0, 0, NULL, NULL },
    S_STR("XboxExtraOptions", "Xbox", "Xbox", "Extra Emulator Options", g_xboxEmu.extra, "", 0),

    { "Rumble", "Controller", "Controller", "Rumble", SK_BOOL, &g_padRumble, 0, "1", 0,
      NOENUM, 0, 0, 0, NULL, ApplyRumble },
    { "ButtonStyle", "Controller", "Controller", "Button Prompts", SK_ENUM, &g_padStyle, 0, "auto", SF_STRICT,
      ENUM(kPadStyleVals, kPadStyleLbl, kPadStyleTok), 0, 0, 0, NULL, NULL },
    S_BOOL("SwapConfirm", "Controller", "Controller", "Confirm With the Right Button", g_padSwapConfirm, "0", 0),

    S_BOOL("CRT_Enabled", "CRT", "Display", "CRT Effect", g_crt.enabled, "0", 0),
    S_CRT("CRT_Scanlines",  "Scanlines",     scanlineIntensity, "0.500", 0.0f, 1.0f),
    S_CRT("CRT_Curvature",  "Curvature",     curvature,         "0.400", 0.0f, 2.0f),
    S_CRT("CRT_Phosphor",   "Phosphor Mask", phosphorMask,      "0.300", 0.0f, 1.0f),
    S_CRT("CRT_Vignette",   "Vignette",      vignette,          "0.300", 0.0f, 2.0f),
    S_CRT("CRT_Bloom",      "Bloom",         bloom,             "0.150", 0.0f, 1.0f),
    S_CRT("CRT_Flicker",    "Flicker",       flickerAmount,     "0.200", 0.0f, 1.0f),
    S_CRT("CRT_ColorBleed", "Color Bleed",   colorBleed,        "1.000", 0.0f, 4.0f),
    S_CRT("CRT_Brightness", "Brightness",    brightness,        "1.050", 0.8f, 1.3f),

    S_FOLDER("MusicRoot",  "Library", "Media", "Music Folder",    g_musicRoot,  ApplyMusic),
    S_FOLDER("MoviesRoot", "Library", "Media", "Movies Folder",   g_moviesRoot, ApplyLibrary),
    S_FOLDER("TvRoot",     "Library", "Media", "TV Shows Folder", g_tvRoot,     ApplyLibrary),
    S_STR("TMDBKey",     "Library", "Media", "TMDB API Key",    g_tmdbKey, "", SF_SECRET),
    S_PATH("RomsDir",    "Library", "Games", "ROMs Folder",     g_romsDir, 0),
    S_BOOL("FetchGameArt", "Library", "Games", "Download Game Art", g_fetchGameArt, "1", 0),
    { "HideDuplicateGames", "Library", "Games", "Show Each Game Once", SK_BOOL, &g_hideDuplicateGames, 0, "1", 0,
      NOENUM, 0, 0, 0, NULL, ApplyDuplicates },
    S_STR("SteamGridDBKey", "Library", "Games", "SteamGridDB API Key", g_steamGridDbKey, "", SF_SECRET),
    S_STR("PlexToken",          "Library", "Media", "Plex Token",     g_plexToken,          "", SF_SECRET | SF_HIDDEN),
    S_STR("PlexClientId",       "Library", "Media", "Plex Client",    g_plexClientId,       "", SF_SECRET | SF_HIDDEN),
    S_STR("XcloudRefreshToken", "Library", "Media", "Xbox Sign-in",   g_xcloudRefreshToken, "", SF_SECRET | SF_HIDDEN),
    S_STR("JellyfinUrl",        "Library", "Media", "Jellyfin Server", g_jellyfinUrl,       "", SF_HIDDEN),
    S_STR("JellyfinToken",      "Library", "Media", "Jellyfin Token",  g_jellyfinToken,     "", SF_SECRET | SF_HIDDEN),
    S_STR("JellyfinUserId",     "Library", "Media", "Jellyfin User",   g_jellyfinUserId,    "", SF_SECRET | SF_HIDDEN),
    S_STR("JellyfinClientId",   "Library", "Media", "Jellyfin Client", g_jellyfinClientId,  "", SF_SECRET | SF_HIDDEN),
    S_STR("JellyfinUserName",   "Library", "Media", "Jellyfin Name",   g_jellyfinUserName,  "", SF_HIDDEN),

    S_STR("Use 720p",        "Progressive",        "Display", "720p",        s_use720p,        "Yes", SF_SHARED | SF_HIDDEN),
    S_STR("Use Progressive", "Progressive",        "Display", "Progressive", s_useProgressive, "Yes", SF_SHARED | SF_HIDDEN),
    S_STR("Current Skin",    "Dashboard Settings", "General", "Skin",        g_currentSkin,    "Stock", SF_SHARED | SF_HIDDEN),
};

const SettingsTable& DesktopSettings_Table()
{
    static const SettingsTable t = { kDefs, (int)(sizeof(kDefs) / sizeof(kDefs[0])) };
    return t;
}

const SettingDef* DesktopSettings_Find(const char* key)
{
    const SettingsTable& t = DesktopSettings_Table();
    for (int i = 0; i < t.count; i++)
        if (strcmp(t.defs[i].key, key) == 0) return &t.defs[i];
    return NULL;
}

void DesktopSettings_ReadLive()
{
    s_startAtLogin = Host_StartAtLogin();
}

void LoadDesktopSettings()
{
    Settings_Load(DesktopSettings_Table(), AppPath("Configs/desktop.ini"));
    DesktopSettings_ReadLive();
    ApplyStartupMode();
    TheseusSetProjectionDirty();
}

void SaveDesktopSettings()
{
    Plat_MkdirP(AppPath_Tree("Configs"));
    Settings_Save(DesktopSettings_Table(), AppPath("Configs/desktop.ini"));
}
