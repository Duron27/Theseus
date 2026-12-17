// xbox_vgames.cpp: an extracted Xbox games folder, live in the launcher.
//
// Every folder under the Xbox games folder that holds a default.xbe (directly,
// or one level down as in Name/game/default.xbe) shows up under Games, named
// from its XBE certificate with its $$XTIMAGE as the icon. It launches through
// xbeloader, which runs the XBE natively: "<xbeloader>" "<path>/default.xbe".
// A disc image (Name.iso, or Name/Name.iso) is a game too, launched as
// "<xbeloader>" "<path>/Name.iso": xbeloader runs it from the image.
//
// The folder settings may name an SMB share (smb://server/share/path or
// \\server\share\path): on Linux it is mounted through GNOME gvfs (gio mount)
// and read from /run/user/<uid>/gvfs. A share mounted any other way is just
// a path.
//
// Injected like ES-DE: live rows, never written to games.ini, rebuilt on every
// scan. XboxVGames_Poll rescans when the folder changes, so a game copied in
// shows up without a restart and a deleted one goes away.
//
// xbeloader's virtual HDD is scanned too (ScanHdd), so a title installed
// onto it from inside the emulator -- a homebrew store download -- appears
// under its category within a poll.

#include "xbox_embed.h"
#ifdef THESEUS_HAVE_SMB
#include "platform/host_smb.h"
#endif
#include "xbox_vgames.h"
#include "virtual_games.h"
#include "game_art.h"
#include "app_paths.h"
#include "xiso.h"
#include "host.h"
#if !defined(__ORBIS__) && !defined(__XSDK__) && !defined(THESEUS_HOST_X360)
#include "launchers/xemu.h"
extern char s_xemuPath[512];
#endif

#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <ctype.h>
#include <errno.h>
#ifndef _WIN32
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#include <dirent.h>
extern char** environ;
#endif

#include <algorithm>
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
	bool local = false;   // on this PC (<root>/Games or the virtual HDD), not the share
};

// Launch lines we injected, so a rescan removes exactly ours.
static std::vector<std::string> s_ourLaunches;
// Disc images handed to xemu instead: removed on a rescan like ours, but
// not drawn in the dashboard's window, which is xbeloader's.
static std::vector<std::string> s_xemuLaunches;
static std::string s_lastSignature;

// The Xbox root: one folder holding the whole console, so the same tree
// works on a PC and on the 360, where Theseus runs from Hdd1:\Games\OG XboX.
//   <root>/Games        titles
//   <root>/C, E, F, G   xbeloader's virtual hard disk (saves in E/UDATA, E/TDATA)
//   <root>/System       xbeloader's own state
// The setting, else the folder Theseus runs from. Exported to launched
// xbeloaders as RECOMP_XBOX_ROOT, which lays its disk out the same way.
#if defined(__linux__) && !defined(__ORBIS__) && !defined(__XSDK__)
// KDE keeps share passwords in KWallet, which gio (gvfs) never reads, so on a
// KDE desktop the share is mounted through kio-fuse, as Dolphin would see it:
// org.kde.KIOFuse's mountUrl gives back the local path (D-Bus activated).
// "" when kio-fuse isn't there or the mount fails.
static std::string KioFuseMount(const std::string& url)
{
	int fd[2];
	if (pipe(fd) != 0) return "";
	posix_spawn_file_actions_t fa;
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_adddup2(&fa, fd[1], 1);
	posix_spawn_file_actions_addclose(&fa, fd[0]);
	char* argv[] = { (char*)"busctl", (char*)"--user", (char*)"--timeout=60", (char*)"call",
	                 (char*)"org.kde.KIOFuse", (char*)"/org/kde/KIOFuse", (char*)"org.kde.KIOFuse.VFS",
	                 (char*)"mountUrl", (char*)"s", (char*)url.c_str(), NULL };
	pid_t pid;
	int ok = posix_spawnp(&pid, "busctl", &fa, NULL, argv, environ);
	posix_spawn_file_actions_destroy(&fa);
	close(fd[1]);
	std::string out;
	if (ok == 0) {
		char b[512];
		ssize_t n;
		while ((n = read(fd[0], b, sizeof b)) > 0 || (n < 0 && errno == EINTR))
			if (n > 0) out.append(b, (size_t)n);
		int status;
		while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
		if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) out.clear();
	}
	close(fd[0]);
	// Reply: s "/run/user/<uid>/kio-fuse-XXXXXX/smb/..."
	size_t q0 = out.find('"'), q1 = out.rfind('"');
	return (q0 != std::string::npos && q1 > q0) ? out.substr(q0 + 1, q1 - q0 - 1) : "";
}
#endif

// smb://server/share/rest or \\server\share\rest as a local path: the gvfs
// mount of the share (mounted with gio when absent), else "" with the
// reason on stderr. Anything else comes back as given. Windows opens UNC
// paths itself. Remembered per setting value, so a failed mount isn't
// retried every poll.
static std::string ResolveShare(const char* in)
{
#ifdef _WIN32
	return in;
#else
	bool url = !strncasecmp(in, "smb://", 6);
	if (!url && !(in[0] == '\\' && in[1] == '\\')) return in;
#ifdef THESEUS_HAVE_SMB
	// Read over the network as is (host_posix.cpp), nothing to mount. The
	// login is in <Xbox root>/System/smb.cfg ("server user password"), the
	// file xbeloader reads too.
	if (url) {
		static bool credsSet;
		if (!credsSet) {
			std::string cf = std::string(Plat_UserDataDir()) + "/System/smb.cfg";
			hsmb_set_credentials_file(cf.c_str());
			credsSet = true;
		}
		return in;
	}
#endif
	static std::string s_in, s_out;
	if (s_in == in) return s_out;

	std::string p;
	for (const char* c = in + (url ? 6 : 2); *c; c++) {
		if (url && c[0] == '%' && isxdigit((unsigned char)c[1]) && isxdigit((unsigned char)c[2])) {
			char hex[3] = { c[1], c[2], 0 };
			p += (char)strtol(hex, NULL, 16);
			c += 2;
		} else p += *c == '\\' ? '/' : *c;
	}
	std::string user;
	size_t at = p.find('@'), sl = p.find('/');
	if (url && at != std::string::npos && at < sl) { user = p.substr(0, at); p = p.substr(at + 1); }
	sl = p.find('/');
	std::string server = p.substr(0, sl), share, rest;
	if (sl != std::string::npos) {
		std::string r = p.substr(sl + 1);
		size_t s2 = r.find('/');
		share = r.substr(0, s2);
		if (s2 != std::string::npos) rest = r.substr(s2 + 1);
	}
	if (server.find(':') != std::string::npos) server.erase(server.find(':'));
	while (!rest.empty() && rest.back() == '/') rest.pop_back();
	s_in = in;
	s_out.clear();
	if (server.empty() || share.empty()) {
		fprintf(stderr, "[Xbox] %s: expected smb://server/share/path\n", in);
		return s_out;
	}

	const char* rt = getenv("XDG_RUNTIME_DIR");
	char gvfs[300];
	if (rt && *rt) snprintf(gvfs, sizeof(gvfs), "%s/gvfs", rt);
	else snprintf(gvfs, sizeof(gvfs), "/run/user/%u/gvfs", (unsigned)getuid());
	auto find = [&]() -> std::string {
		DIR* d = opendir(gvfs);
		std::string hit;
		if (!d) return hit;
		while (struct dirent* e = readdir(d)) {
			if (strncasecmp(e->d_name, "smb-share:", 10)) continue;
			bool sv = false, sh = false;
			std::string kv = e->d_name + 10;
			size_t a = 0;
			while (a <= kv.size()) {
				size_t b = kv.find(',', a);
				std::string t = kv.substr(a, b == std::string::npos ? std::string::npos : b - a);
				if (!strncasecmp(t.c_str(), "server=", 7) && !strcasecmp(t.c_str() + 7, server.c_str())) sv = true;
				if (!strncasecmp(t.c_str(), "share=", 6) && !strcasecmp(t.c_str() + 6, share.c_str())) sh = true;
				if (b == std::string::npos) break;
				a = b + 1;
			}
			if (sv && sh) { hit = std::string(gvfs) + "/" + e->d_name; break; }
		}
		closedir(d);
		return hit;
	};
	std::string mnt = find();
	if (mnt.empty()) {
		auto esc = [](const std::string& v) {
			std::string o;
			for (unsigned char c : v) {
				if (isalnum(c) || strchr("-._~;$", c)) o += (char)c;
				else { char h[4]; snprintf(h, sizeof(h), "%%%02X", c); o += h; }
			}
			return o;
		};
		std::string mount = "smb://" + (user.empty() ? "" : esc(user) + "@") + esc(server) + "/" + esc(share);
#if defined(__linux__) && !defined(__ORBIS__) && !defined(__XSDK__)
		const char* de = getenv("XDG_CURRENT_DESKTOP");
		if (de && strcasestr(de, "KDE")) {
			fprintf(stderr, "[Xbox] mounting %s with kio-fuse\n", mount.c_str());
			mnt = KioFuseMount(mount);
			if (mnt.empty())
				fprintf(stderr, "[Xbox] kio-fuse couldn't mount %s; trying gio\n", mount.c_str());
		}
		if (mnt.empty()) {
#endif
		char* argv[] = { (char*)"gio", (char*)"mount", (char*)mount.c_str(), NULL };
		pid_t pid;
		int status = -1;
		fprintf(stderr, "[Xbox] mounting %s with gio\n", mount.c_str());
		if (posix_spawnp(&pid, "gio", NULL, NULL, argv, environ) != 0) {
			fprintf(stderr, "[Xbox] %s: no 'gio' (GNOME gvfs) to mount it; mount the share and give its local path\n", in);
			return s_out;
		}
		while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
		mnt = find();
		if (mnt.empty()) {
			fprintf(stderr, "[Xbox] couldn't mount %s (gio exit %d); check the address and credentials\n",
			        mount.c_str(), WIFEXITED(status) ? WEXITSTATUS(status) : -1);
			return s_out;
		}
#if defined(__linux__) && !defined(__ORBIS__) && !defined(__XSDK__)
		}
#endif
	}
	s_out = rest.empty() ? mnt : mnt + "/" + rest;
	fprintf(stderr, "[Xbox] %s -> %s\n", in, s_out.c_str());
	return s_out;
#endif
}

const char* XboxVGames_Root()
{
	static char buf[600];
	if (s_xboxRootDir[0]) {
		snprintf(buf, sizeof(buf), "%s", ResolveShare(s_xboxRootDir).c_str());
		return buf;
	}
#ifdef __ORBIS__
	// The app's own folder (/app0) is read-only there.
	snprintf(buf, sizeof(buf), "%s", Plat_UserDataDir());
#else
	snprintf(buf, sizeof(buf), "%s", Plat_ExeDir());
#endif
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
#if defined(__linux__) && !defined(__ORBIS__) && !defined(__XSDK__)
	// Theseus's own Library (its E: layout: Games, Applications, ...) is
	// the title's H: drive, so a homebrew store can install straight into it.
	setenv("RECOMP_DRIVE_H", AppPath_Tree("Library"), 1);
#endif
}

const char* XboxVGames_Folder()
{
	static char buf[600];
	if (s_xboxGamesDir[0]) {
		snprintf(buf, sizeof(buf), "%s", ResolveShare(s_xboxGamesDir).c_str());
		return buf;
	}
	snprintf(buf, sizeof(buf), "%s/Games", XboxVGames_Root());
	return buf;
}

static bool IsFile(const char* p)
{
#ifdef THESEUS_HAVE_SMB
	if (hsmb_is_url(p)) {
		HostFileInfo fi;
		return Host_Stat(p, &fi) && !(fi.attrs & HOST_ATTR_DIR);
	}
#endif
	struct stat st;
	return stat(p, &st) == 0 && S_ISREG(st.st_mode);
}

static long long MTime(const char* p)
{
#ifdef THESEUS_HAVE_SMB
	if (hsmb_is_url(p)) {
		HostFileInfo fi;
		return Host_Stat(p, &fi) ? (long long)fi.mtime : 0;
	}
#endif
	struct stat st;
	return stat(p, &st) == 0 ? (long long)st.st_mtime : 0;
}

// The setting, else xbeloader beside the theseus binary. Empty when neither
// exists: nothing is listed, since nothing could launch.
static std::string LoaderPath()
{
	// xbeloader linked into this app (xbox_embed.cpp): launches never name a
	// program, so any non-empty name will do.
	if (XboxEmbed_Available()) return "xbeloader";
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

static bool IsIsoName(const char* name)
{
	size_t n = strlen(name);
	return n > 4 && strcasecmp(name + n - 4, ".iso") == 0 && name[0] != '.';
}

// A disc image directly in dir (the first, by name order of the listing).
static bool FindIsoIn(const std::string& dir, std::string& out)
{
	HostDir* d = Host_OpenDir(dir.c_str());
	if (!d) return false;
	char name[256];
	bool isDir, found = false;
	while (Host_ReadDirType(d, name, sizeof(name), &isDir))
		if (!isDir && IsIsoName(name)) { out = dir + "/" + name; found = true; break; }
	Host_CloseDir(d);
	return found;
}

static void Scan(const char* root, std::vector<FoundXbe>& out)
{
	HostDir* d = Host_OpenDir(root);
	if (!d) return;
	char name[256];
	bool isDir;
	std::vector<std::string> folders, isos;
	while (Host_ReadDirType(d, name, sizeof(name), &isDir)) {
		if (isDir && name[0] != '.') folders.push_back(name);
		else if (!isDir && IsIsoName(name)) isos.push_back(name);
	}
	Host_CloseDir(d);

	// Name.iso straight in the games folder.
	for (const std::string& f : isos) {
		FoundXbe fx;
		fx.xbe = std::string(root) + "/" + f;
		fx.dir = root;
		fx.folder = f.substr(0, f.size() - 4);
		fx.mtime = MTime(fx.xbe.c_str());
		out.push_back(fx);
	}

	for (const std::string& f : folders) {
		std::string top = std::string(root) + "/" + f, xbe;
		bool ok = FindXbeIn(top, xbe);
		if (!ok) ok = FindIsoIn(top, xbe);   // Name/Name.iso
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
				f.local = true;
				out.push_back(f);
			}
		}
	}
#if defined(__linux__) && !defined(__ORBIS__) && !defined(__XSDK__)
	// H:, Theseus's Library: only its category folders (the rest of it is
	// media caches and saves).
	static const char* libCats[] = { "Games", "Applications", "Apps", "Homebrew", "Emulators", "Dashboards" };
	std::string lib = AppPath_Tree("Library");
	for (const char* cat : libCats) {
		std::vector<FoundXbe> in;
		Scan((lib + "/" + cat).c_str(), in);
		for (FoundXbe& f : in) {
			f.category = CategoryFor(cat);
			f.local = true;
			out.push_back(f);
		}
	}
#endif
}

// Desktop: when XboxGamesDir points somewhere else (a share), <root>/Games
// is still scanned too, so titles kept on the local disk (the Homebrew
// Store the superbuild installs there) stay in the list.
static void ScanRootGames(const std::string& games, std::vector<FoundXbe>& out)
{
#if !defined(__ORBIS__) && !defined(__XSDK__)
	if (!s_xboxGamesDir[0]) return;   // <root>/Games is already the games folder
	std::string local = std::string(XboxVGames_Root()) + "/Games";
	if (local == games) return;
	size_t first = out.size();
	Scan(local.c_str(), out);
	for (size_t k = first; k < out.size(); k++) out[k].local = true;
#else
	(void)games; (void)out;
#endif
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
		for (const std::string& l : s_xemuLaunches)
			if (g.valid && l == g.launch) { g.valid = false; break; }
	}
	s_ourLaunches.clear();
	s_xemuLaunches.clear();
	VGames_Compact();
}

static std::string Signature(const char* root, const std::string& loader, const std::vector<FoundXbe>& found)
{
	std::string sig = std::string(root) + "|" + loader + "|" + std::to_string(g_xboxEmu.runner);
	for (const FoundXbe& f : found)
		sig += "|" + f.xbe + "@" + std::to_string(f.mtime);
	return sig;
}

// pre: title info already read for each of found (in order), taken over
// here; NULL reads it now.
static void Inject(const std::string& loader, const std::vector<FoundXbe>& found,
                   std::vector<XisoTitleInfo>* pre = NULL)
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

	// Every title's info first, so a share copy of a game that is also on
	// this PC can be left out: the local one loads faster.
	std::vector<XisoTitleInfo> infos;
	if (pre) infos.swap(*pre);
	for (size_t k = infos.size(); k < found.size(); k++)
		infos.push_back(IsIsoName(found[k].xbe.c_str()) ? XisoGetTitleInfo(found[k].xbe.c_str())
		                                                : XbeGetTitleInfo(found[k].xbe.c_str()));
	std::vector<bool> skip(found.size(), false);
#if !defined(__ORBIS__) && !defined(__XSDK__)
	{
		std::vector<uint32_t> localIds;
		for (size_t k = 0; k < found.size(); k++)
			if (found[k].local && infos[k].valid && infos[k].titleId)
				localIds.push_back(infos[k].titleId);
		int skipped = 0;
		for (size_t k = 0; k < found.size(); k++)
			if (!found[k].local && infos[k].valid && infos[k].titleId
			    && std::find(localIds.begin(), localIds.end(), infos[k].titleId) != localIds.end()) {
				skip[k] = true;
				skipped++;
			}
		if (skipped)
			fprintf(stderr, "[Xbox] %d share titles also on this PC: the local copy is listed\n", skipped);
	}
#endif

	// Disc images go to xemu when that is the choice and xemu is there.
	bool xemu = false;
#if !defined(__ORBIS__) && !defined(__XSDK__) && !defined(THESEUS_HOST_X360)
	if (g_xboxEmu.runner == 1) {
		char found[1024];
		xemu = s_xemuPath[0] || Xemu_Find(found, sizeof(found)) || Xemu_FlatpakInstalled();
		if (!xemu) fprintf(stderr, "[Xbox] Run Games With is xemu, but xemu isn't installed: using xbeloader\n");
	}
#endif

	int added = 0;
	size_t i = 0;
	for (; i < found.size(); i++) {
		const FoundXbe& f = found[i];
		XisoTitleInfo& ti = infos[i];
		if (skip[i]) { XisoFreeTitleInfo(&ti); continue; }
		std::string name = FolderSafeName(ti.valid && ti.titleName[0] ? ti.titleName : f.folder.c_str());
		if (name.empty()) name = FolderSafeName(f.folder.c_str());
		if (name.empty()) name = "Xbox Game";
		std::string unique = name;
		for (int n = 2; VGames_FindByName(unique.c_str()) >= 0; n++)
			unique = name + " (" + std::to_string(n) + ")";

		char titleID[16];
		snprintf(titleID, sizeof(titleID), "%08X", ti.valid ? ti.titleId : 0u);

		std::string launch = "\"" + loader + "\" \"" + f.xbe + "\"";
		bool byXemu = false;
#if !defined(__ORBIS__) && !defined(__XSDK__) && !defined(THESEUS_HOST_X360)
		char xl[sizeof(((VirtualGame*)0)->launch)];
		if (xemu && IsIsoName(f.xbe.c_str()) && Xemu_IsoLaunch(f.xbe.c_str(), xl, sizeof(xl))) {
			launch = xl;
			byXemu = true;
		}
#endif
		int idx = VGames_Add(unique.c_str(), titleID, launch.c_str(), "E",
		                     f.category.empty() ? XBOX_CATEGORY : f.category.c_str());
		if (idx < 0) { XisoFreeTitleInfo(&ti); fprintf(stderr, "[Xbox] games DB full\n"); break; }
		VirtualGame& g = g_vgames.games[idx];
		g.transient = true;
		snprintf(g.workdir, sizeof(g.workdir), "%s", f.dir.c_str());
		VGames_ApplyLiveMarks(idx);
		(byXemu ? s_xemuLaunches : s_ourLaunches).push_back(launch);

		// The XBE's own title image, where the icon redirect looks for it.
		if (ti.titleImageRGBA && ti.titleId) {
			std::string icon = std::string(VGAMES_ICONS) + "/" + titleID + ".jpg";
			if (!IsFile(icon.c_str())) {
				Plat_MkdirP(VGAMES_ICONS);
				XisoSaveTitleImage(&ti, icon.c_str());
			}
		}
		if (ti.valid && ti.titleId)
			GameArt_Hint(titleID, "xbox", IsIsoName(f.xbe.c_str()) ? f.xbe.c_str() : f.folder.c_str());
		XisoFreeTitleInfo(&ti);
		added++;
	}
	// What a full DB left unused.
	for (size_t k = i + 1; k < infos.size(); k++) XisoFreeTitleInfo(&infos[k]);
	g_vgames.generation++;
	fprintf(stderr, "[Xbox] %d titles from %s and the virtual HDD %s, launched with %s\n",
	        added, XboxVGames_Folder(), HddRoot().c_str(), loader.c_str());
}

#ifdef THESEUS_HAVE_SMB
// A games folder on a share (the PS4 reads smb:// itself, host_posix.cpp) is
// scanned on a thread of its own: every listing, stat and title read is a
// network round trip, and done on the main thread they held the dashboard at
// the boot video. The main loop takes the finished scan and lists it.
#define XBOX_SHARE_POLL_MS 30000
struct ShareScan {
	std::string root, loader, lastSig, sig;
	std::vector<FoundXbe> found;
	std::vector<XisoTitleInfo> info;     // read only when the list changed
	bool changed = false;
};
static SDL_atomic_t s_shareBusy;

// The last share scan, kept on the console: listed at once on the next start
// while the share is scanned again behind it, so the games are there without
// the wait (the connection and the title reads take ~10 s). One game a line:
// xbe, dir, folder, mtime, category, title id, valid, title name, by tabs.
static std::string ShareCachePath()
{
	return std::string(Plat_UserDataDir()) + "/System/xbox-share.cache";
}

static void ShareCacheSave(const std::string& root, const std::string& loader,
                           const std::vector<FoundXbe>& found, const std::vector<XisoTitleInfo>& info)
{
	std::string path = ShareCachePath(), tmp = path + ".tmp";
	FILE* f = fopen(tmp.c_str(), "w");
	if (!f) return;
	fprintf(f, "%s\t%s\n", root.c_str(), loader.c_str());
	for (size_t i = 0; i < found.size(); i++) {
		const FoundXbe& x = found[i];
		const XisoTitleInfo* t = i < info.size() ? &info[i] : NULL;
		fprintf(f, "%s\t%s\t%s\t%lld\t%s\t%08X\t%d\t%s\n", x.xbe.c_str(), x.dir.c_str(),
		        x.folder.c_str(), x.mtime, x.category.c_str(), t ? t->titleId : 0u,
		        t && t->valid ? 1 : 0, t ? t->titleName : "");
	}
	fclose(f);
	rename(tmp.c_str(), path.c_str());
}

// Whether the cache is for this folder and loader; fills found and info.
static bool ShareCacheLoad(const std::string& root, const std::string& loader,
                           std::vector<FoundXbe>& found, std::vector<XisoTitleInfo>& info)
{
	FILE* f = fopen(ShareCachePath().c_str(), "r");
	if (!f) return false;
	char line[4096];
	auto fields = [](char* l, std::vector<std::string>& out) {
		l[strcspn(l, "\r\n")] = 0;
		out.clear();
		for (char* p = l;;) {
			char* t = strchr(p, '\t');
			if (t) *t = 0;
			out.push_back(p);
			if (!t) break;
			p = t + 1;
		}
	};
	std::vector<std::string> v;
	bool ok = fgets(line, sizeof(line), f) != NULL;
	if (ok) { fields(line, v); ok = v.size() == 2 && v[0] == root && v[1] == loader; }
	while (ok && fgets(line, sizeof(line), f)) {
		fields(line, v);
		if (v.size() != 8) continue;
		FoundXbe x;
		x.xbe = v[0]; x.dir = v[1]; x.folder = v[2];
		x.mtime = strtoll(v[3].c_str(), NULL, 10);
		x.category = v[4];
		x.local = x.xbe.compare(0, root.size(), root) != 0;   // not under the share
		XisoTitleInfo t;
		memset(&t, 0, sizeof(t));
		t.titleId = (uint32_t)strtoul(v[5].c_str(), NULL, 16);
		t.valid = v[6] == "1";
		snprintf(t.titleName, sizeof(t.titleName), "%s", v[7].c_str());
		found.push_back(x);
		info.push_back(t);
	}
	fclose(f);
	return ok && !found.empty();
}
static SDL_mutex* s_shareLock;
static ShareScan* s_shareDone;

static int ShareScanThread(void* p)
{
	ShareScan* a = (ShareScan*)p;
	Uint32 t0 = SDL_GetTicks();
	Scan(a->root.c_str(), a->found);
	ScanHdd(a->found);
	ScanRootGames(a->root, a->found);
	a->sig = Signature(a->root.c_str(), a->loader, a->found);
	a->changed = a->sig != a->lastSig;
	if (a->changed && !a->loader.empty())
		for (const FoundXbe& f : a->found)
			a->info.push_back(IsIsoName(f.xbe.c_str()) ? XisoGetTitleInfo(f.xbe.c_str())
			                                           : XbeGetTitleInfo(f.xbe.c_str()));
	if (a->changed)
		fprintf(stderr, "[Xbox] scanned %s: %d games in %u ms\n", a->root.c_str(),
		        (int)a->found.size(), (unsigned)(SDL_GetTicks() - t0));
	SDL_LockMutex(s_shareLock);
	s_shareDone = a;
	SDL_UnlockMutex(s_shareLock);
	SDL_AtomicSet(&s_shareBusy, 0);
	return 0;
}

static void ShareScanStart(const char* root, const std::string& loader)
{
	if (!s_shareLock) s_shareLock = SDL_CreateMutex();
	if (!SDL_AtomicCAS(&s_shareBusy, 0, 1)) return;
	ShareScan* a = new ShareScan;
	a->root = root;
	a->loader = loader;
	a->lastSig = s_lastSignature;
	SDL_Thread* t = SDL_CreateThread(ShareScanThread, "xbox-share-scan", a);
	if (!t) {
		delete a;
		SDL_AtomicSet(&s_shareBusy, 0);
		return;
	}
	SDL_DetachThread(t);
}

static void ShareScanTake()
{
	if (!s_shareLock) return;
	SDL_LockMutex(s_shareLock);
	ShareScan* a = s_shareDone;
	s_shareDone = NULL;
	SDL_UnlockMutex(s_shareLock);
	if (!a) return;
	if (a->changed) {
		s_lastSignature = a->sig;
		if (!a->loader.empty()) ShareCacheSave(a->root, a->loader, a->found, a->info);
		Inject(a->loader, a->found, &a->info);
	}
	delete a;
}
#endif

void XboxVGames_Sync()
{
	ExportRoot();
	const char* root = XboxVGames_Folder();
	if (!s_xboxGamesDir[0]) Plat_MkdirP(root);   // the default folder, so there is somewhere to put games
#ifdef THESEUS_HAVE_SMB
	if (hsmb_is_url(root)) {
		// The last scan's list now; the scan below replaces it only if the
		// share changed.
		std::string loader = LoaderPath();
		std::vector<FoundXbe> found;
		std::vector<XisoTitleInfo> info;
		if (s_lastSignature.empty() && ShareCacheLoad(root, loader, found, info)) {
			s_lastSignature = Signature(root, loader, found);
			fprintf(stderr, "[Xbox] %d games from the last scan of %s\n", (int)found.size(), root);
			Inject(loader, found, &info);
		}
		ShareScanStart(root, loader);
		return;
	}
#endif
	std::vector<FoundXbe> found;
	Scan(root, found);
	ScanHdd(found);
	ScanRootGames(root, found);
	std::string loader = LoaderPath();
	s_lastSignature = Signature(root, loader, found);
	Inject(loader, found);
}

void XboxVGames_Poll()
{
	static Uint32 last = 0;
	Uint32 now = SDL_GetTicks();
#ifdef THESEUS_HAVE_SMB
	ShareScanTake();
	if (hsmb_is_url(XboxVGames_Folder())) {
		if (last && now - last < XBOX_SHARE_POLL_MS) return;
		last = now;
		ExportRoot();
		ShareScanStart(XboxVGames_Folder(), LoaderPath());
		return;
	}
#endif
	if (last && now - last < XBOX_POLL_MS) return;
	last = now;
	ExportRoot();   // the setting may have changed
	const char* root = XboxVGames_Folder();
	std::vector<FoundXbe> found;
	Scan(root, found);
	ScanHdd(found);
	ScanRootGames(root, found);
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

bool XboxVGames_IsXboxLaunch(const char* launch)
{
	if (!launch) return false;
	if (XboxVGames_IsOurLaunch(launch)) return true;
	for (const std::string& l : s_xemuLaunches)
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
