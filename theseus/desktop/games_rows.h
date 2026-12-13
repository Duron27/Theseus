// games_rows.h: the rows of a GamesCollection node, for nodes that draw them
// rather than list them (cover_flow.cpp). Defined in desktop_nodes.cpp.
#pragma once

class CNode;

struct GamesRow {
	int  game;       // index into g_vgames.games, -1 for a folder
	const char* name;
};

// pCollection is the GamesCollection node; anything else counts as empty.
int  GamesRows_Count(CNode* pCollection);
bool GamesRows_Get(CNode* pCollection, int row, GamesRow* out);
