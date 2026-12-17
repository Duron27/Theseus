// xbox_patches.h: community patches (widescreen, 60 fps, 480p...) for the
// Xbox games in the library: listed from online collections, downloaded on
// request, and turned on per game for xbeloader to apply. See
// xbox_patches.cpp.

#pragma once

extern bool g_xboxPatchesOpen;

// The Tools > Xbox Patches window. Call once a frame.
void RenderXboxPatches();
