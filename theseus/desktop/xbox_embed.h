// xbox_embed.h: Xbox games run inside this app (xbeloader linked in), for
// hosts that can't start another program. See xbox_embed.cpp.
#pragma once

// True when xbeloader is linked into this build.
bool XboxEmbed_Available();
// At startup: when a launch is pending, runs that game in this process and
// never returns (the app relaunches into the dashboard after). False when
// there is nothing to run.
bool XboxEmbed_RunPending();
// Starts an Xbox launch spec ("<loader>" "<xbe>") by relaunching the app
// into it. Doesn't return when it works.
bool XboxEmbed_Launch(const char* spec);
