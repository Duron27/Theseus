// An Xbox game (xbeloader) drawn inside the dashboard's own window. See xbox_host.cpp.

#pragma once

#include <SDL.h>

extern bool g_xboxHostActive;   // a hosted game owns the screen

// Before spawning: make the frame buffer and put its path in the environment
// the child inherits. False when hosting isn't available (the game then gets
// a window of its own, as before).
bool XboxHost_Prepare();
// After the spawn: ok says whether the child started.
void XboxHost_Started(bool ok);
// Ask the game to exit (it closes itself; the launcher then sees it end).
void XboxHost_AskQuit();
// The game exited, or is being dropped: back to the dashboard.
void XboxHost_End();

// Main loop, while g_xboxHostActive. HandleEvent returns true for events the
// game owns (keys, pads, mouse), which the dashboard must not see.
bool XboxHost_HandleEvent(const SDL_Event* ev);
void XboxHost_Frame();   // keys to the game, the exit combo
void XboxHost_Draw();    // the newest frame, letterboxed
