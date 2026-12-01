// xbox_vgames.cpp: an extracted Xbox games folder, live in the launcher.
//
// Every folder under the Xbox games folder that holds a default.xbe (directly,
// or one level down as in Name/game/default.xbe) shows up under Games, named
// from its XBE certificate with its $$XTIMAGE as the icon. It launches through
// xbeloader, which runs the XBE natively: "<xbeloader>" "<path>/default.xbe".
//
// Injected like ES-DE: live rows, never written to games.ini, rebuilt on every
// scan. XboxVGames_Poll rescans when the folder changes, so a game copied in
// shows up without a restart and a deleted one goes away.
//
// xbeloader's virtual HDD is scanned too (ScanHdd), so a title installed
// onto it from inside the emulator -- a homebrew store download -- appears
// under its category within a poll.

#include "xbox_vgames.h"
#include "virtual_games.h"
#include "app_paths.h"
#include "xiso.h"
#include "host.h"

#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include <string>
#include <vector>

#define XBOX_CATEGORY "Games"
#define XBOX_POLL_MS  3000

char s_xboxRootDir[512]   = "";   // desktop.ini XboxRootDir; empty = beside the app
char s_xboxGamesDir[512]  = "";   // desktop.ini XboxGamesDir; empty = <root>/Games
char s_xbeLoaderPath[512] = "";   // desktop.ini XbeLoaderPath; empty = beside the app

// Defaults match xbeloader's own, so an untouched page changes nothing.
XboxEmuSettings g_xboxEmu = {
	4, 0, false, 0, true, false, true, false, 2, true, true,
	true, true, 1.0f, false, true, 1, true, 0, true, 0, 0, "",
};

struct FoundXbe {
	std::string xbe;      // absolute path to the default.xbe
	std::string dir;      // the folder it sits in (xbeloader's D:)
	std::string folder;   // top-level folder name, the fallback display name
	long long mtime;
	std::string category; // launcher category; empty = Games
};

// Launch lines we injected, so a rescan removes exactly ours.
static std::vector<std::string> s_ourLaunches;
static std::string s_lastSignature;

// The Xbox root: one folder holding the whole console, so the same tree
// works on a PC and on the 360, where Theseus runs from Hdd1:\Games\OG XboX.
//   <root>/Games        titles
//   <root>/C, E, F, G   xbeloader's virtual hard disk (saves in E/UDATA, E/TDATA)
//   <root>/System       xbeloader's own state
// The setting, else the folder Theseus runs from. Exported to launched
// xbeloaders as RECOMP_XBOX_ROOT, which lays its disk out the same way.
const char* XboxVGames_Root()
{
	static char buf[600];
	if (s_xboxRootDir[0]) return s_xboxRootDir;
	snprintf(buf, sizeof(buf), "%s", Plat_ExeDir());
	return buf;
}

static void ExportRoot()
{
	const char* root = XboxVGames_Root();
#ifdef _WIN32
	_putenv_s("RECOMP_XBOX_ROOT", root);
#else
	setenv("RECOMP_XBOX_ROOT", root, 1);
#endif
}

const char* XboxVGames_Folder()
{
	static char buf[600];
	if (s_xboxGamesDir[0]) return s_xboxGamesDir;
	snprintf(buf, sizeof(buf), "%s/Games", XboxVGames_Root());
	return buf;
}

static bool IsFile(const char* p)
{
	struct stat st;
	return stat(p, &st) == 0 && S_ISREG(st.st_mode);
}

static long long MTime(const char* p)
{
	struct stat st;
	return stat(p, &st) == 0 ? (long long)st.st_mtime : 0;
}

// The setting, else xbeloader beside the theseus binary. Empty when neither
// exists: nothing is listed, since nothing could launch.
static std::string LoaderPath()
{
	if (s_xbeLoaderPath[0]) return IsFile(s_xbeLoaderPath) ? s_xbeLoaderPath : "";
	std::string p = std::string(Plat_ExeDir()) + "/xbeloader";
	return IsFile(p.c_str()) ? p : "";
}

// default.xbe in dir, any case. Out gets the real spelling.
static bool FindXbeIn(const std::string& dir, std::string& out)
{
	HostDir* d = Host_OpenDir(dir.c_str());
	if (!d) return false;
	char name[256];
	bool isDir, found = false;
	while (Host_ReadDirType(d, name, sizeof(name), &isDir)) {
		if (!isDir && strcasecmp(name, "default.xbe") == 0) {
			out = dir + "/" + name;
			found = true;
			break;
		}
	}
	Host_CloseDir(d);
	return found;
}

static void Scan(const char* root, std::vector<FoundXbe>& out)
{
	HostDir* d = Host_OpenDir(root);
	if (!d) return;
	char name[256];
	bool isDir;
	std::vector<std::string> folders;
	while (Host_ReadDirType(d, name, sizeof(name), &isDir))
		if (isDir && name[0] != '.') folders.push_back(name);
	Host_CloseDir(d);

	for (const std::string& f : folders) {
		std::string top = std::string(root) + "/" + f, xbe;
		bool ok = FindXbeIn(top, xbe);
		if (!ok) {
			// One level down: Name/game/default.xbe and the like.
			HostDir* s = Host_OpenDir(top.c_str());
			if (!s) continue;
			std::vector<std::string> subs;
			while (Host_ReadDirType(s, name, sizeof(name), &isDir))
				if (isDir && name[0] != '.') subs.push_back(name);
			Host_CloseDir(s);
			for (const std::string& sub : subs)
				if ((ok = FindXbeIn(top + "/" + sub, xbe))) break;
		}
		if (!ok) continue;
		FoundXbe fx;
		fx.xbe = xbe;
		fx.dir = xbe.substr(0, xbe.find_last_of('/'));
		fx.folder = f;
		fx.mtime = MTime(xbe.c_str());
		out.push_back(fx);
	}
}

// xbeloader's virtual hard disk: one host folder per partition, shared by
// every title, so whatever a title installs there -- a homebrew store's
// downloads, a dashboard's copies -- is on the "console's" disk. Theseus on a
// real Xbox lists titles from its partitions' folders; this does the same for
// the virtual one: the partition folders in the Xbox root (or RECOMP_HDD_DIR).
static std::string HddRoot()
{
	const char* ov = getenv("RECOMP_HDD_DIR");
	if (ov && *ov) return ov;
	return XboxVGames_Root();
}

// A top-level folder on a partition is a category folder (E:\Games,
// E:\Apps, F:\Emulators, a store's download folder...), each title a folder
// in it with default.xbe directly or one level down. The folder names a
// launcher category when it is one; anything else is Homebrew. The title
// data folders are not titles.
static std::string CategoryFor(const std::string& folder)
{
	static const char* known[] = { "Games", "Homebrew", "Emulators", "Dashboards", "Applications" };
	for (const char* k : known)
		if (!strcasecmp(folder.c_str(), k)) return k;
	if (!strcasecmp(folder.c_str(), "Apps")) return "Applications";
	return "Homebrew";
}

static void ScanHdd(std::vector<FoundXbe>& out)
{
	std::string root = HddRoot();
	if (root.empty()) return;
	static const char* parts[] = { "E", "F", "G" };
	char name[256];
	bool isDir;
	for (const char* part : parts) {
		std::string pdir = root + "/" + part;
		HostDir* d = Host_OpenDir(pdir.c_str());
		if (!d) continue;
		std::vector<std::string> cats;
		while (Host_ReadDirType(d, name, sizeof(name), &isDir))
			if (isDir && name[0] != '.' && name[0] != '$'
			    && strcasecmp(name, "UDATA") && strcasecmp(name, "TDATA") && strcasecmp(name, "CACHE"))
				cats.push_back(name);
		Host_CloseDir(d);
		for (const std::string& cat : cats) {
			std::vector<FoundXbe> in;
			Scan((pdir + "/" + cat).c_str(), in);
			for (FoundXbe& f : in) {
				f.category = CategoryFor(cat);
				out.push_back(f);
			}
		}
	}
}

// The name is also the virtual folder E:\Games\<name>, so no path or drive
// separators, and unique, or two games would share one folder.
static std::string FolderSafeName(const char* in)
{
	std::string s;
	for (const char* p = in; *p; p++) {
		char c = *p;
		if (c == ':') { s += " -"; continue; }
		if (strchr("/\\*?\"<>|", c) || (unsigned char)c < 0x20) continue;
		s += c;
	}
	while (!s.empty() && s.back() == ' ') s.pop_back();
	while (!s.empty() && s.front() == ' ') s.erase(0, 1);
	return s;
}

static void ClearOurs()
{
	for (int i = 0; i < g_vgames.count; i++) {
		VirtualGame& g = g_vgames.games[i];
		if (!g.valid || !g.transient) continue;
		for (const std::string& l : s_ourLaunches)
			if (l == g.launch) { g.valid = false; break; }
	}
	s_ourLaunches.clear();
	VGames_Compact();
}

static std::string Signature(const char* root, const std::string& loader, const std::vector<FoundXbe>& found)
{
	std::string sig = std::string(root) + "|" + loader;
	for (const FoundXbe& f : found)
		sig += "|" + f.xbe + "@" + std::to_string(f.mtime);
	return sig;
}

static void Inject(const std::string& loader, const std::vector<FoundXbe>& found)
{
	VGames_Load();
	ClearOurs();
	if (loader.empty()) {
		if (!found.empty())
			fprintf(stderr, "[Xbox] %d games in %s, but no xbeloader (set Xbox Emulator in Settings > Games, "
			                "or put xbeloader beside theseus); not listed\n", (int)found.size(), XboxVGames_Folder());
		g_vgames.generation++;
		return;
	}

	int added = 0;
	for (const FoundXbe& f : found) {
		XisoTitleInfo ti = XbeGetTitleInfo(f.xbe.c_str());
		std::string name = FolderSafeName(ti.valid && ti.titleName[0] ? ti.titleName : f.folder.c_str());
		if (name.empty()) name = FolderSafeName(f.folder.c_str());
		if (name.empty()) name = "Xbox Game";
		std::string unique = name;
		for (int n = 2; VGames_FindByName(unique.c_str()) >= 0; n++)
			unique = name + " (" + std::to_string(n) + ")";

		char titleID[16];
		snprintf(titleID, sizeof(titleID), "%08X", ti.valid ? ti.titleId : 0u);

		std::string launch = "\"" + loader + "\" \"" + f.xbe + "\"";
		int idx = VGames_Add(unique.c_str(), titleID, launch.c_str(), "E",
		                     f.category.empty() ? XBOX_CATEGORY : f.category.c_str());
		if (idx < 0) { XisoFreeTitleInfo(&ti); fprintf(stderr, "[Xbox] games DB full\n"); break; }
		VirtualGame& g = g_vgames.games[idx];
		g.transient = true;
		snprintf(g.workdir, sizeof(g.workdir), "%s", f.dir.c_str());
		VGames_ApplyLiveMarks(idx);
		s_ourLaunches.push_back(launch);

		// The XBE's own title image, where the icon redirect looks for it.
		if (ti.titleImageRGBA && ti.titleId) {
			std::string icon = std::string(VGAMES_ICONS) + "/" + titleID + ".jpg";
			if (!IsFile(icon.c_str())) {
				Plat_MkdirP(VGAMES_ICONS);
				XisoSaveTitleImage(&ti, icon.c_str());
			}
		}
		XisoFreeTitleInfo(&ti);
		added++;
	}
	g_vgames.generation++;
	fprintf(stderr, "[Xbox] %d titles from %s and the virtual HDD %s, launched with %s\n",
	        added, XboxVGames_Folder(), HddRoot().c_str(), loader.c_str());
}

void XboxVGames_Sync()
{
	ExportRoot();
	const char* root = XboxVGames_Folder();
	if (!s_xboxGamesDir[0]) Plat_MkdirP(root);   // the default folder, so there is somewhere to put games
	std::vector<FoundXbe> found;
	Scan(root, found);
	ScanHdd(found);
	std::string loader = LoaderPath();
	s_lastSignature = Signature(root, loader, found);
	Inject(loader, found);
}

void XboxVGames_Poll()
{
	static Uint32 last = 0;
	Uint32 now = SDL_GetTicks();
	if (last && now - last < XBOX_POLL_MS) return;
	last = now;
	ExportRoot();   // the setting may have changed
	const char* root = XboxVGames_Folder();
	std::vector<FoundXbe> found;
	Scan(root, found);
	ScanHdd(found);
	std::string loader = LoaderPath();
	std::string sig = Signature(root, loader, found);
	if (sig == s_lastSignature) return;
	s_lastSignature = sig;
	Inject(loader, found);
}

bool XboxVGames_IsOurLaunch(const char* launch)
{
	if (!launch) return false;
	for (const std::string& l : s_ourLaunches)
		if (l == launch) return true;
	return false;
}

// The env file xbeloader reads after a game's own (xbeloader main.c
// load_global_env). Every value is written out, so the file says exactly
// what the page shows; switches xbeloader only tests for presence are left
// out when off.
void XboxVGames_WriteLoaderEnv()
{
	const XboxEmuSettings& x = g_xboxEmu;
	std::string dir = std::string(XboxVGames_Root()) + "/System";
	Plat_MkdirP(dir.c_str());
	std::string path = dir + "/xbeloader.env", tmp = path + ".tmp";
	FILE* f = fopen(tmp.c_str(), "w");
	if (!f) { fprintf(stderr, "[Xbox] can't write %s\n", path.c_str()); return; }
	fprintf(f, "# Written by the dashboard's Xbox settings page; edits here are replaced.\n"
	           "# A game's own xbeloader.env wins over this file.\n");
	fprintf(f, "RECOMP_VK_SCALE=%d\n", x.renderScale);
	fprintf(f, "RECOMP_VULKAN=%d\n", x.renderer == 0 ? 1 : 0);
	fprintf(f, "RECOMP_FXAA=%d\n", x.fxaa ? 1 : 0);
	fprintf(f, "RECOMP_TEX_ANISO=%d\n", x.aniso);
	fprintf(f, "RECOMP_VIDEO_WIDESCREEN=%d\n", x.widescreen ? 1 : 0);
	fprintf(f, "RECOMP_VIDEO_480P=%d\n", x.progressive ? 1 : 0);
	fprintf(f, "RECOMP_FULLSCREEN=%d\n", x.fullscreen ? 1 : 0);
	fprintf(f, "RECOMP_WINDOW_SCALE=%d\n", x.windowScale);
	fprintf(f, "RECOMP_PRESENT_VSYNC=%d\n", x.vsync ? 1 : 0);
	if (!x.audio) fprintf(f, "SDL_AUDIODRIVER=dummy\n");
	// MangoHud is a Vulkan layer: it draws on a swapchain, so the game's
	// window presents through SDL's Vulkan renderer while it is on (and the
	// game gets its own window; see SpawnLaunchSpec).
	if (x.mangohud) {
		fprintf(f, "MANGOHUD=1\n");
		fprintf(f, "MANGOHUD_CONFIG=preset=%d\n", x.mangohud);
		fprintf(f, "SDL_RENDER_DRIVER=vulkan\n");
	}
	fprintf(f, "RECOMP_KEYBOARD=%d\n", x.keyboardPad ? 1 : 0);
	if (!x.mouseLook) fprintf(f, "RECOMP_NO_MOUSE_LOOK=1\n");
	fprintf(f, "RECOMP_MOUSE_SENS=%.2f\n", x.mouseSens);
	if (x.invertY) fprintf(f, "RECOMP_MOUSE_INVERT_Y=1\n");
	fprintf(f, "RECOMP_RUMBLE=%d\n", x.rumble ? 1 : 0);
	fprintf(f, "RECOMP_LANGUAGE=%d\n", x.language);
	fprintf(f, "RECOMP_NET=%d\n", x.network ? 1 : 0);
	fprintf(f, "RECOMP_GUEST_CPUS=%s\n", x.cpuMode == 0 ? "one" : "all");
	fprintf(f, "RECOMP_GUEST_PRIO=%d\n", x.threadPrio ? 1 : 0);
	fprintf(f, "RECOMP_TSC=%s\n", x.clock == 0 ? "xbox" : "host");
	// Extra options: NAME=VALUE separated by spaces or semicolons.
	{
		std::string tok;
		for (const char* p = x.extra;; p++) {
			if (!*p || *p == ' ' || *p == ';' || *p == '\n') {
				if (tok.find('=') != std::string::npos && tok[0] != '=') fprintf(f, "%s\n", tok.c_str());
				tok.clear();
				if (!*p) break;
			} else tok += *p;
		}
	}
	fclose(f);
	if (rename(tmp.c_str(), path.c_str()) != 0) remove(tmp.c_str());
}
