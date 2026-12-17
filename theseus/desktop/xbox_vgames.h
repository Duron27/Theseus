// Extracted Xbox games folder -> Virtual Games DB. See xbox_vgames.cpp.

#pragma once

// Rescan the Xbox games folder now and replace what we injected last time.
void XboxVGames_Sync();

// Call once a frame: rescans when the folder's contents changed (a game
// copied in or deleted, the folder or loader setting edited). Cheap; it only
// looks every few seconds.
void XboxVGames_Poll();

// True for a Launch line this module injected (an xbeloader game).
bool XboxVGames_IsOurLaunch(const char* launch);

// True for any Xbox title this module listed: xbeloader's, or a disc image
// handed to xemu.
bool XboxVGames_IsXboxLaunch(const char* launch);

// The folder being scanned (setting, else <user data>/XboxGames).
const char* XboxVGames_Root();
const char* XboxVGames_Folder();

// The Xbox settings page (desktop.ini [Xbox]). See xbox_vgames.cpp.
struct XboxEmuSettings {
	int   renderScale;   // 1, 2, 4 (RECOMP_VK_SCALE)
	int   renderer;      // 0 Vulkan, 1 software
	bool  fxaa;
	int   aniso;         // 0, 2, 4, 8, 16
	bool  widescreen;
	bool  progressive;   // 480p
	bool  inWindow;      // draw in the dashboard's window
	bool  fullscreen;    // own window only
	int   windowScale;   // own window only
	bool  vsync;
	bool  audio;
	bool  keyboardPad;
	bool  mouseLook;
	float mouseSens;
	bool  invertY;
	bool  rumble;
	int   language;      // EEPROM 1..9
	bool  network;
	int   cpuMode;       // 0 one core, 1 all cores
	bool  threadPrio;
	int   clock;         // 0 Xbox 733 MHz, 1 host
	int   mangohud;      // 0 off, else MangoHud preset (1 FPS, 2 bar, 4 detailed)
	char  extra[512];    // NAME=VALUE ... passed through
	int   runner;        // 0 xbeloader, 1 xemu (disc images only; desktop)
};
extern XboxEmuSettings g_xboxEmu;

// Writes <root>/System/xbeloader.env from g_xboxEmu. Launching calls it;
// a game's own xbeloader.env still wins over it.
void XboxVGames_WriteLoaderEnv();
