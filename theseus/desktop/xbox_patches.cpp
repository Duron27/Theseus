// xbox_patches.cpp: community patches for the library's Xbox games.
//
// Widescreen, 60 fps, 480p and 720p patches for original Xbox games are
// shared online as IPS/BPS files and as Jay's Magic Patcher (.JMP) text files.
// This lists the ones made for the games in the library, downloads the ones
// asked for, and keeps which are turned on; xbeloader applies them to the
// XBE as it loads (xbeloader src/xbe_patch.h). The disc images are never
// written.
//
// Where they come from:
//   - xbased's mods/<TITLE ID>/ (github.com/crazyriddler/xbased): the Xbox
//     Magic Patches collection and icup321's graphical patches, already
//     sorted by title ID. The index.
//   - Xbox Magic Patches by Jay (github.com/JayYardley/Xbox-Magic-Patches-by-
//     Jay), read directly too, for patches newer than xbased's copy. Its files
//     are sorted by author, not by game: one whose name looks like a library
//     game is fetched once to read the title ID in its version= line.
// The list is cached in <user data>/System/xbox-patches.tsv for a week.
//
// On disk, under the Xbox root (what xbeloader gets as RECOMP_XBOX_ROOT):
//   <root>/Patches/<TITLE ID>/<patch file>   as downloaded
//   <root>/Patches/<TITLE ID>/enabled.txt     what xbeloader applies, in order:
//       "file.ips" for an IPS/BPS file, "file.JMP|option" for a JMP option

#include "xbox_patches.h"
#include "xbox_vgames.h"
#include "virtual_games.h"
#include "app_paths.h"
#include "http_util.h"
#include "json_util.h"
#include "host.h"
#include "imgui.h"

#include <SDL.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include <algorithm>
#include <atomic>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

bool g_xboxPatchesOpen = false;

namespace {

const char* kXbasedRepo = "crazyriddler/xbased";
const char* kJayRepo    = "JayYardley/Xbox-Magic-Patches-by-Jay";
const long long kCatalogMaxAge = 7LL * 24 * 3600;

struct CatEntry {
	unsigned tid = 0;
	std::string file;    // the name it is saved under
	std::string url;     // raw download
	std::string source;  // "xbased" / "Jay"
};

// One JMP option, as the window shows it.
struct JmpOption {
	std::string name;
	int records = 0;
	bool append = false;     // grows the XBE: xbeloader doesn't
	bool offByDefault = false; // "[-]" in its name
};

struct JmpInfo {
	bool parsed = false;
	std::string author, region, notes, version;
	std::vector<JmpOption> options;
};

// ---- shared with the worker threads (s_lock) --------------------------------

std::mutex s_lock;
std::vector<CatEntry> s_catalog;
long long s_catalogTime = 0;
std::string s_status;          // the last thing the catalog or a download said
bool s_catalogBusy = false;
std::deque<CatEntry> s_queue;  // downloads waiting
std::set<std::string> s_queued; // tid/file of the queued and running ones
bool s_downloaderRunning = false;
std::atomic<unsigned> s_diskGen{0}; // bumps when a download lands

// ---- main thread only --------------------------------------------------------

bool s_loaded = false;
char s_filter[128] = "";
bool s_onlyFpsWide = true;
std::map<std::string, JmpInfo> s_jmpCache;   // path -> parsed
std::map<unsigned, std::vector<std::string>> s_enabled; // tid -> lines
// The enabled.txt each list was read from, as (mtime ns, size; -1 when there
// is none), and when that was last checked: the file is edited by hand too.
struct EnabledStamp { long long sig[2]; Uint32 checked; };
std::map<unsigned, EnabledStamp> s_enabledLoaded;
unsigned s_seenDiskGen = ~0u;

// ---- helpers -----------------------------------------------------------------

std::string Lower(std::string s)
{
	for (char& c : s) c = (char)tolower((unsigned char)c);
	return s;
}

// Letters and digits only, lower case: "Star Wars - Jedi Outcast" -> "starwarsjedioutcast".
std::string Norm(const std::string& s)
{
	std::string o;
	for (unsigned char c : s)
		if (isalnum(c)) o += (char)tolower(c);
	return o;
}

bool EndsWithCI(const std::string& s, const char* ext)
{
	size_t n = strlen(ext);
	return s.size() >= n && Lower(s.substr(s.size() - n)) == ext;
}

bool IsPatchFile(const std::string& f)
{
	return EndsWithCI(f, ".ips") || EndsWithCI(f, ".bps") || EndsWithCI(f, ".jmp");
}

// A name fit to save as: no folders, nothing hidden, no control characters.
bool SafeFileName(const std::string& f)
{
	if (f.empty() || f.size() > 200 || f[0] == '.' || f.find("..") != std::string::npos) return false;
	for (unsigned char c : f)
		if (c < 0x20 || c == '/' || c == '\\' || c == ':' || c == '|' || c == '"' || c == '*' || c == '?'
		    || c == '<' || c == '>')
			return false;
	return true;
}

std::string TidStr(unsigned tid)
{
	char b[16];
	snprintf(b, sizeof b, "%08X", tid);
	return b;
}

bool ParseTid(const std::string& s, unsigned* tid)
{
	if (s.size() < 8) return false;
	for (int i = 0; i < 8; i++)
		if (!isxdigit((unsigned char)s[i])) return false;
	*tid = (unsigned)strtoul(s.substr(0, 8).c_str(), NULL, 16);
	return *tid != 0;
}

std::string RawUrl(const char* repo, const std::string& path)
{
	std::string u = std::string("https://raw.githubusercontent.com/") + repo + "/HEAD/";
	size_t a = 0;
	for (;;) {
		size_t b = path.find('/', a);
		u += Http_UrlEncode(path.substr(a, b == std::string::npos ? std::string::npos : b - a));
		if (b == std::string::npos) break;
		u += '/';
		a = b + 1;
	}
	return u;
}

std::string PatchDir(unsigned tid)
{
	return std::string(XboxVGames_Root()) + "/Patches/" + TidStr(tid);
}

bool FileExists(const std::string& p)
{
	struct stat st;
	return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

std::string CachePath()
{
	return std::string(Plat_UserDataDir()) + "/System/xbox-patches.tsv";
}

// What kind of patch a file is, from its name ("{Widescreen}", "60 FPS.ips")
// and, for "{Misc}", its notes.
std::string KindOf(const std::string& file, const std::string& notes)
{
	std::string k;
	size_t a = file.find('{'), b = file.find('}');
	if (a != std::string::npos && b != std::string::npos && b > a) k = file.substr(a + 1, b - a - 1);
	else {
		k = file.substr(0, file.rfind('.'));
		size_t p = k.find(" (");
		if (p != std::string::npos) k = k.substr(0, p);
	}
	if (Lower(k) == "misc" && !notes.empty()) {
		std::string n = Lower(notes);
		if (n.find("60 fps") != std::string::npos || n.find("60fps") != std::string::npos) return "60 FPS";
		if (n.find("widescreen") != std::string::npos) return "Widescreen";
	}
	if (Lower(k) == "60fps") return "60 FPS";
	return k;
}

bool IsFpsOrWide(const std::string& kind)
{
	std::string k = Lower(kind);
	return k.find("60") != std::string::npos || k.find("fps") != std::string::npos
	    || k.find("wide") != std::string::npos || k.find("16") != std::string::npos
	    || k.find("21x9") != std::string::npos;
}

// "Game {kind} (region) [author]": the region and author from a file name.
std::string Bracketed(const std::string& file, char open, char close, size_t from = 0)
{
	size_t a = file.find(open, from);
	if (a == std::string::npos) return "";
	size_t b = file.find(close, a + 1);
	return b == std::string::npos ? "" : file.substr(a + 1, b - a - 1);
}

// ---- JMP files on disk -------------------------------------------------------

JmpInfo ParseJmp(const std::string& path)
{
	JmpInfo j;
	FILE* f = fopen(path.c_str(), "rb");
	if (!f) return j;
	std::string text;
	char buf[4096];
	size_t n;
	while ((n = fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, n);
	fclose(f);
	j.parsed = true;
	JmpOption* cur = NULL;
	bool firstComment = true;
	size_t a = 0;
	while (a < text.size()) {
		size_t b = text.find_first_of("\r\n", a);
		if (b == std::string::npos) b = text.size();
		std::string l = text.substr(a, b - a);
		a = b + 1;
		while (!l.empty() && isspace((unsigned char)l.back())) l.pop_back();
		size_t s = 0;
		while (s < l.size() && isspace((unsigned char)l[s])) s++;
		l = l.substr(s);
		if (l.empty()) continue;
		if (l[0] == '#') {
			if (firstComment && l.find("Magic Patch") != std::string::npos) { firstComment = false; continue; }
			firstComment = false;
			std::string name = l.substr(1);
			while (!name.empty() && isspace((unsigned char)name[0])) name.erase(0, 1);
			// A name used twice is one option in two parts (Halo 2's
			// "60 FPS"): xbeloader applies every part of the name together.
			cur = NULL;
			for (JmpOption& o : j.options)
				if (o.name == name) cur = &o;
			if (!cur) {
				JmpOption o;
				o.name = name;
				o.offByDefault = name.find("[-]") != std::string::npos;
				j.options.push_back(o);
				cur = &j.options.back();
			}
			continue;
		}
		if (!cur) {
			size_t eq = l.find('=');
			if (eq != std::string::npos) {
				std::string k = Lower(l.substr(0, eq)), v = l.substr(eq + 1);
				if (k == "author") j.author = v;
				else if (k == "region") j.region = v;
				else if (k == "notes") j.notes = v;
				else if (k == "version") j.version = v;
			}
			continue;
		}
		if (!strncmp(l.c_str(), "APPEND:", 7)) cur->append = true;
		cur->records++;
	}
	// Notes use <br> for line breaks.
	for (size_t p; (p = j.notes.find("<br>")) != std::string::npos;) j.notes.replace(p, 4, "\n");
	for (size_t p; (p = j.notes.find("<b>")) != std::string::npos;) j.notes.replace(p, 3, "\n");
	return j;
}

const JmpInfo& JmpFor(unsigned tid, const std::string& file)
{
	std::string p = PatchDir(tid) + "/" + file;
	auto it = s_jmpCache.find(p);
	if (it != s_jmpCache.end()) return it->second;
	return s_jmpCache[p] = ParseJmp(p);
}

// ---- enabled.txt ---------------------------------------------------------------

// enabled.txt's modification time (ns) and size, or -1s when it is missing.
void EnabledSig(unsigned tid, long long sig[2])
{
	struct stat st;
	sig[0] = sig[1] = -1;
	if (stat((PatchDir(tid) + "/enabled.txt").c_str(), &st) != 0) return;
#if defined(_WIN32)
	sig[0] = (long long)st.st_mtime * 1000000000LL;
#elif defined(__APPLE__)
	sig[0] = (long long)st.st_mtimespec.tv_sec * 1000000000LL + st.st_mtimespec.tv_nsec;
#else
	sig[0] = (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;
#endif
	sig[1] = (long long)st.st_size;
}

// The game's enabled lines, read again when enabled.txt changes on disk
// (checked at most once a second: the Xbox root can be a network share).
// Read only once, a list went stale when the file was edited by hand while
// Theseus ran: its switch showed a patch off that the file had on, and
// turning it "off" changed nothing, so the game started with it applied.
std::vector<std::string>& Enabled(unsigned tid)
{
	std::vector<std::string>& v = s_enabled[tid];
	Uint32 now = SDL_GetTicks();
	auto it = s_enabledLoaded.find(tid);
	if (it != s_enabledLoaded.end() && now - it->second.checked < 1000) return v;
	long long sig[2];
	EnabledSig(tid, sig);
	bool same = it != s_enabledLoaded.end() && it->second.sig[0] == sig[0] && it->second.sig[1] == sig[1];
	EnabledStamp& st = s_enabledLoaded[tid];
	st.checked = now;
	if (!same) {
		st.sig[0] = sig[0];
		st.sig[1] = sig[1];
		v.clear();
		FILE* f = fopen((PatchDir(tid) + "/enabled.txt").c_str(), "r");
		if (f) {
			char line[1024];
			while (fgets(line, sizeof line, f)) {
				std::string l = line;
				while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
				if (!l.empty() && l[0] != '#') v.push_back(l);
			}
			fclose(f);
		}
	}
	return v;
}

void SaveEnabled(unsigned tid)
{
	std::string dir = PatchDir(tid);
	Plat_MkdirP(dir.c_str());
	std::string path = dir + "/enabled.txt", tmp = path + ".tmp";
	FILE* f = fopen(tmp.c_str(), "w");
	if (!f) {
		std::lock_guard<std::mutex> g(s_lock);
		s_status = "Can't write " + path;
		return;
	}
	fprintf(f, "# Theseus > Tools > Xbox Patches: what xbeloader applies to this game, in order.\n");
	for (const std::string& l : s_enabled[tid]) fprintf(f, "%s\n", l.c_str());
	fclose(f);
	if (!Host_RenameReplace(tmp.c_str(), path.c_str())) remove(tmp.c_str());
}

bool IsOn(unsigned tid, const std::string& line)
{
	const std::vector<std::string>& v = Enabled(tid);
	return std::find(v.begin(), v.end(), line) != v.end();
}

// Enabled(), checked against the disk now: before a change, so it never
// writes back a list older than the file.
std::vector<std::string>& EnabledFresh(unsigned tid)
{
	s_enabledLoaded.erase(tid);
	return Enabled(tid);
}

void SetOn(unsigned tid, const std::string& line, bool on)
{
	std::vector<std::string>& v = EnabledFresh(tid);
	auto it = std::find(v.begin(), v.end(), line);
	if (on == (it != v.end())) return;
	if (on) v.push_back(line);
	else v.erase(it);
	SaveEnabled(tid);
}

// ---- the catalog ---------------------------------------------------------------

// Every "path" of a git tree listing that is a file.
std::vector<std::string> TreePaths(const std::string& json)
{
	std::vector<std::string> out;
	size_t pos = 0;
	for (;;) {
		size_t k = json.find("\"path\"", pos);
		if (k == std::string::npos) break;
		std::string path = Json_GetString(json, "path", k);
		std::string type = Json_GetString(json, "type", k);
		pos = k + 6;
		if (type == "blob" && !path.empty()) out.push_back(path);
	}
	return out;
}

std::string FetchTree(const char* repo, std::string* err)
{
	HttpResponse r = Http_Get(std::string("https://api.github.com/repos/") + repo + "/git/trees/HEAD?recursive=1",
	                          { { "Accept", "application/vnd.github+json" } });
	if (!r.ok()) {
		*err = r.status ? "GitHub answered " + std::to_string(r.status) + " for " + repo
		                : "Couldn't reach GitHub (" + r.error + ")";
		return "";
	}
	return r.body;
}

void SaveCatalog(const std::vector<CatEntry>& cat, long long when)
{
	std::string dir = std::string(Plat_UserDataDir()) + "/System";
	Plat_MkdirP(dir.c_str());
	std::string path = CachePath(), tmp = path + ".tmp";
	FILE* f = fopen(tmp.c_str(), "w");
	if (!f) return;
	fprintf(f, "# fetched\t%lld\n", when);
	for (const CatEntry& e : cat)
		fprintf(f, "%08X\t%s\t%s\t%s\n", e.tid, e.source.c_str(), e.file.c_str(), e.url.c_str());
	fclose(f);
	if (!Host_RenameReplace(tmp.c_str(), path.c_str())) remove(tmp.c_str());
}

bool LoadCatalog(std::vector<CatEntry>& cat, long long* when)
{
	FILE* f = fopen(CachePath().c_str(), "r");
	if (!f) return false;
	char line[2048];
	*when = 0;
	while (fgets(line, sizeof line, f)) {
		std::string l = line;
		while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
		if (!strncmp(l.c_str(), "# fetched\t", 10)) { *when = atoll(l.c_str() + 10); continue; }
		if (l.empty() || l[0] == '#') continue;
		size_t t1 = l.find('\t'), t2 = t1 == std::string::npos ? t1 : l.find('\t', t1 + 1),
		       t3 = t2 == std::string::npos ? t2 : l.find('\t', t2 + 1);
		if (t3 == std::string::npos) continue;
		CatEntry e;
		if (!ParseTid(l.substr(0, t1), &e.tid)) continue;
		e.source = l.substr(t1 + 1, t2 - t1 - 1);
		e.file = l.substr(t2 + 1, t3 - t2 - 1);
		e.url = l.substr(t3 + 1);
		if (SafeFileName(e.file) && !strncmp(e.url.c_str(), "https://", 8)) cat.push_back(e);
	}
	fclose(f);
	return true;
}

struct LibTitle { unsigned tid; std::string name, norm; };

void CatalogThread(std::vector<LibTitle> lib, std::vector<CatEntry> old)
{
	std::string err;
	std::vector<CatEntry> cat;
	std::set<std::string> have; // lower-case file names, for Jay's duplicates

	{
		std::lock_guard<std::mutex> g(s_lock);
		s_status = "Reading xbased's patch list...";
	}
	std::string tree = FetchTree(kXbasedRepo, &err);
	if (!tree.empty()) {
		for (const std::string& p : TreePaths(tree)) {
			// mods/<TITLE ID>[.<version>]/<file>
			if (p.compare(0, 5, "mods/")) continue;
			size_t s1 = p.find('/', 5);
			if (s1 == std::string::npos || p.find('/', s1 + 1) != std::string::npos) continue;
			CatEntry e;
			std::string dir = p.substr(5, s1 - 5);
			e.file = p.substr(s1 + 1);
			if (!ParseTid(dir, &e.tid) || (dir.size() != 8 && dir[8] != '.')) continue;
			if (!IsPatchFile(e.file) || !SafeFileName(e.file)) continue;
			e.url = RawUrl(kXbasedRepo, p);
			e.source = "xbased";
			cat.push_back(e);
			have.insert(Lower(e.file));
		}
	}
	std::string xbasedErr = err;

	{
		std::lock_guard<std::mutex> g(s_lock);
		s_status = "Reading Jay's Xbox Magic Patches...";
	}
	err.clear();
	tree = FetchTree(kJayRepo, &err);
	if (!tree.empty()) {
		// Title IDs found last time, so a file is fetched only once.
		std::map<std::string, unsigned> known;
		for (const CatEntry& e : old)
			if (e.source == "Jay") known[e.url] = e.tid;
		for (const std::string& p : TreePaths(tree)) {
			std::string file = p.substr(p.rfind('/') + 1);
			if (!EndsWithCI(file, ".jmp") || !SafeFileName(file) || have.count(Lower(file))) continue;
			CatEntry e;
			e.file = file;
			e.url = RawUrl(kJayRepo, p);
			e.source = "Jay";
			auto k = known.find(e.url);
			if (k != known.end()) {
				e.tid = k->second;
			} else {
				// Worth a fetch only if it's named like one of the library's games.
				std::string game = Norm(file.substr(0, file.find(" {")));
				bool likely = false;
				for (const LibTitle& t : lib)
					if (!game.empty() && !t.norm.empty()
					    && (game == t.norm || (t.norm.size() >= 6 && game.find(t.norm) != std::string::npos)
					        || (game.size() >= 6 && t.norm.find(game) != std::string::npos))) {
						likely = true;
						break;
					}
				if (!likely) continue;
				std::string body = Http_GetToString(e.url);
				size_t v = body.find("version=");
				if (v == std::string::npos || !ParseTid(body.substr(v + 8, 8), &e.tid)) continue;
			}
			cat.push_back(e);
			have.insert(Lower(file));
		}
	}

	long long now = (long long)time(NULL);
	std::lock_guard<std::mutex> g(s_lock);
	s_catalogBusy = false;
	if (cat.empty()) {
		s_status = !xbasedErr.empty() ? xbasedErr : !err.empty() ? err : "No patches found online";
		return;
	}
	s_catalog = cat;
	s_catalogTime = now;
	SaveCatalog(cat, now);
	char msg[200];
	snprintf(msg, sizeof msg, "Patch list updated: %d patches%s%s", (int)cat.size(),
	         xbasedErr.empty() && err.empty() ? "" : "; ", (xbasedErr.empty() ? err : xbasedErr).c_str());
	s_status = msg;
}

void StartCatalog(const std::vector<LibTitle>& lib)
{
	std::vector<CatEntry> old;
	{
		std::lock_guard<std::mutex> g(s_lock);
		if (s_catalogBusy) return;
		s_catalogBusy = true;
		old = s_catalog;
	}
	std::thread(CatalogThread, lib, old).detach();
}

// ---- downloads ---------------------------------------------------------------

void DownloadThread()
{
	for (;;) {
		CatEntry e;
		{
			std::lock_guard<std::mutex> g(s_lock);
			if (s_queue.empty()) { s_downloaderRunning = false; return; }
			e = s_queue.front();
		}
		std::string dir = PatchDir(e.tid);
		Plat_MkdirP(dir.c_str());
		bool ok = SafeFileName(e.file) && Http_GetToFile(e.url, dir + "/" + e.file);
		{
			std::lock_guard<std::mutex> g(s_lock);
			s_queue.pop_front();
			s_queued.erase(TidStr(e.tid) + "/" + e.file);
			s_status = (ok ? "Downloaded " : "Couldn't download ") + e.file;
		}
		s_diskGen++;
	}
}

void Queue(const CatEntry& e)
{
	std::lock_guard<std::mutex> g(s_lock);
	if (!s_queued.insert(TidStr(e.tid) + "/" + e.file).second) return;
	s_queue.push_back(e);
	if (!s_downloaderRunning) {
		s_downloaderRunning = true;
		std::thread(DownloadThread).detach();
	}
}

bool IsQueued(const CatEntry& e)
{
	std::lock_guard<std::mutex> g(s_lock);
	return s_queued.count(TidStr(e.tid) + "/" + e.file) != 0;
}

// Takes the file and anything of it in enabled.txt away.
void Remove(const CatEntry& e)
{
	std::string p = PatchDir(e.tid) + "/" + e.file;
	remove(p.c_str());
	s_jmpCache.erase(p);
	std::vector<std::string>& v = EnabledFresh(e.tid);
	size_t before = v.size();
	v.erase(std::remove_if(v.begin(), v.end(), [&](const std::string& l) {
		        return l == e.file || l.compare(0, e.file.size() + 1, e.file + "|") == 0;
	        }), v.end());
	if (v.size() != before) SaveEnabled(e.tid);
}

// ---- the window ----------------------------------------------------------------

std::vector<LibTitle> LibraryTitles()
{
	VGames_Load();
	static std::vector<LibTitle> s_out;
	static unsigned s_gen = ~0u;
	if (s_gen == g_vgames.generation) return s_out;
	s_gen = g_vgames.generation;
	std::vector<LibTitle> out;
	std::set<unsigned> seen;
	for (int i = 0; i < g_vgames.count; i++) {
		const VirtualGame& g = g_vgames.games[i];
		unsigned tid;
		if (!g.valid || !XboxVGames_IsXboxLaunch(g.launch) || !ParseTid(g.titleID, &tid)) continue;
		if (!seen.insert(tid).second) continue;
		out.push_back({ tid, g.name, Norm(g.name) });
	}
	std::sort(out.begin(), out.end(), [](const LibTitle& a, const LibTitle& b) {
		return Lower(a.name) < Lower(b.name);
	});
	s_out = out;
	return s_out;
}

void HelpMarker(const char* text)
{
	ImGui::SameLine();
	ImGui::TextDisabled("(?)");
	if (ImGui::IsItemHovered()) {
		ImGui::BeginTooltip();
		ImGui::PushTextWrapPos(ImGui::GetFontSize() * 32.0f);
		ImGui::TextUnformatted(text);
		ImGui::PopTextWrapPos();
		ImGui::EndTooltip();
	}
}

// One patch file's row: what it is, Download/Remove, and its switches.
void PatchRow(const CatEntry& e)
{
	ImGui::PushID((e.source + e.file).c_str());
	std::string path = PatchDir(e.tid) + "/" + e.file;
	bool have = FileExists(path), jmp = EndsWithCI(e.file, ".jmp");
	const JmpInfo* ji = have && jmp ? &JmpFor(e.tid, e.file) : NULL;
	std::string kind = KindOf(e.file, ji ? ji->notes : "");
	std::string author = ji && !ji->author.empty() ? ji->author : Bracketed(e.file, '[', ']');
	size_t brace = e.file.find('}');
	std::string region = ji && !ji->region.empty() ? ji->region
	                   : Bracketed(e.file, '(', ')', brace == std::string::npos ? 0 : brace);

	ImGui::TableNextRow();
	ImGui::TableNextColumn();
	ImGui::TextColored(IsFpsOrWide(kind) ? ImVec4(0.55f, 0.9f, 0.45f, 1) : ImVec4(0.8f, 0.8f, 0.8f, 1), "%s",
	                   kind.c_str());
	ImGui::TableNextColumn();
	ImGui::TextUnformatted(e.file.c_str());
	if (!author.empty() || !region.empty()) {
		ImGui::TextDisabled("%s%s%s  (%s)", author.c_str(), !author.empty() && !region.empty() ? ", " : "",
		                    region.c_str(), e.source.c_str());
	} else {
		ImGui::TextDisabled("(%s)", e.source.c_str());
	}
	if (ji && !ji->notes.empty()) {
		ImGui::PushTextWrapPos(0.0f);
		ImGui::TextDisabled("%s", ji->notes.c_str());
		ImGui::PopTextWrapPos();
	}

	// The switches: one for an IPS/BPS file, one per option for a JMP.
	if (have && !jmp) {
		bool on = IsOn(e.tid, e.file);
		if (ImGui::Checkbox("Apply", &on)) SetOn(e.tid, e.file, on);
		HelpMarker("IPS and BPS patches are applied as they are. An IPS file can't say which build of the "
		           "game it was made for (most were made on the North American release): if the game "
		           "misbehaves with it on, turn it off. xbeloader's log says what it applied.");
	} else if (ji) {
		for (const JmpOption& o : ji->options) {
			if (!o.records) continue;
			std::string line = e.file + "|" + o.name;
			bool on = IsOn(e.tid, line);
			ImGui::BeginDisabled(o.append && !on);
			if (ImGui::Checkbox(o.name.c_str(), &on)) SetOn(e.tid, line, on);
			ImGui::EndDisabled();
			if (o.append)
				HelpMarker("This option adds code to the end of the XBE, which xbeloader doesn't do.");
			else if (o.offByDefault)
				HelpMarker("Its author left this option off by default.");
		}
	}

	ImGui::TableNextColumn();
	if (IsQueued(e)) {
		ImGui::TextDisabled("Downloading...");
	} else if (!have) {
		if (ImGui::SmallButton("Download")) Queue(e);
	} else {
		if (ImGui::SmallButton("Remove")) Remove(e);
	}
	ImGui::PopID();
}

} // namespace

void RenderXboxPatches()
{
	if (!g_xboxPatchesOpen) return;

	std::vector<LibTitle> lib = LibraryTitles();
	if (!s_loaded) {
		s_loaded = true;
		std::vector<CatEntry> cat;
		long long when = 0;
		if (LoadCatalog(cat, &when)) {
			std::lock_guard<std::mutex> g(s_lock);
			s_catalog = cat;
			s_catalogTime = when;
		}
		if (cat.empty() || (long long)time(NULL) - when > kCatalogMaxAge) StartCatalog(lib);
	}
	// A download landed: notes and options are read from the new file.
	if (s_seenDiskGen != s_diskGen.load()) {
		s_seenDiskGen = s_diskGen.load();
		s_jmpCache.clear();
	}

	std::vector<CatEntry> cat;
	std::string status;
	bool busy;
	long long when;
	{
		std::lock_guard<std::mutex> g(s_lock);
		cat = s_catalog;
		status = s_status;
		busy = s_catalogBusy;
		when = s_catalogTime;
	}

	ImVec2 vp = ImGui::GetMainViewport()->Size;
	float maxW = vp.x - 40.0f, maxH = vp.y - 80.0f;
	if (maxW < 640) maxW = 640;
	if (maxH < 420) maxH = 420;
	ImGui::SetNextWindowPos(ImVec2(60, 70), ImGuiCond_FirstUseEver);
	ImGui::SetNextWindowSize(ImVec2(960, maxH < 720 ? maxH : 720), ImGuiCond_FirstUseEver);
	ImGui::SetNextWindowSizeConstraints(ImVec2(640, 420), ImVec2(maxW, maxH));
	if (!ImGui::Begin("Xbox Patches", &g_xboxPatchesOpen)) {
		ImGui::End();
		return;
	}

	ImGui::TextWrapped("Community widescreen, 60 FPS and other patches for your Xbox games. Download one, "
	                   "then tick what to apply: xbeloader patches the game as it starts, and the disc "
	                   "image stays as it is. Patches are made by the Xbox community and many were only "
	                   "tested on a console; turn one off if a game misbehaves.");
	if (g_xboxEmu.runner == 1)
		ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1), "Run Games With is set to xemu, which doesn't apply "
		                   "these. They apply when games run with xbeloader.");

	ImGui::BeginDisabled(busy);
	if (ImGui::Button(busy ? "Updating..." : "Update Patch List")) StartCatalog(lib);
	ImGui::EndDisabled();
	ImGui::SameLine();
	if (when) {
		char t[64];
		time_t tt = (time_t)when;
		strftime(t, sizeof t, "%Y-%m-%d %H:%M", localtime(&tt));
		ImGui::TextDisabled("List from %s", t);
	} else {
		ImGui::TextDisabled("No list yet");
	}
	if (!status.empty()) {
		ImGui::SameLine();
		ImGui::TextDisabled("  %s", status.c_str());
	}

	ImGui::SetNextItemWidth(260);
	ImGui::InputTextWithHint("##filter", "Search games", s_filter, sizeof s_filter);
	ImGui::SameLine();
	ImGui::Checkbox("Only 60 FPS and widescreen", &s_onlyFpsWide);

	// The library's games that have patches, and what each has.
	std::map<unsigned, std::vector<const CatEntry*>> byTid;
	for (const CatEntry& e : cat) byTid[e.tid].push_back(&e);
	std::string filt = Lower(s_filter);
	int withPatches = 0;
	std::vector<std::pair<const LibTitle*, std::vector<const CatEntry*>>> rows;
	for (const LibTitle& t : lib) {
		auto it = byTid.find(t.tid);
		if (it == byTid.end()) continue;
		withPatches++;
		if (!filt.empty() && Lower(t.name).find(filt) == std::string::npos) continue;
		std::vector<const CatEntry*> shown;
		for (const CatEntry* e : it->second) {
			bool have = FileExists(PatchDir(e->tid) + "/" + e->file);
			std::string kind = KindOf(e->file, have && EndsWithCI(e->file, ".jmp") ? JmpFor(e->tid, e->file).notes : "");
			if (!s_onlyFpsWide || IsFpsOrWide(kind) || have) shown.push_back(e);
		}
		if (!shown.empty()) rows.push_back({ &t, shown });
	}

	ImGui::TextDisabled("%d of your %d Xbox games have patches", withPatches, (int)lib.size());
	if (!rows.empty()) {
		ImGui::SameLine();
		if (ImGui::SmallButton("Download All Shown"))
			for (auto& r : rows)
				for (const CatEntry* e : r.second)
					if (!FileExists(PatchDir(e->tid) + "/" + e->file)) Queue(*e);
	}
	ImGui::Separator();

	ImGui::BeginChild("##games");
	for (auto& r : rows) {
		const LibTitle& t = *r.first;
		int on = (int)Enabled(t.tid).size();
		char head[256];
		snprintf(head, sizeof head, "%s  (%08X)  %d patch%s%s###%08X", t.name.c_str(), t.tid, (int)r.second.size(),
		         r.second.size() == 1 ? "" : "es", on ? "  - on" : "", t.tid);
		if (!ImGui::CollapsingHeader(head)) continue;
		ImGui::PushID((int)t.tid);
		if (ImGui::BeginTable("##p", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp)) {
			ImGui::TableSetupColumn("Kind", ImGuiTableColumnFlags_WidthFixed, 110.0f);
			ImGui::TableSetupColumn("Patch", ImGuiTableColumnFlags_WidthStretch);
			ImGui::TableSetupColumn("##dl", ImGuiTableColumnFlags_WidthFixed, 100.0f);
			for (const CatEntry* e : r.second) PatchRow(*e);
			ImGui::EndTable();
		}
		ImGui::PopID();
	}
	if (rows.empty())
		ImGui::TextDisabled(cat.empty() ? (busy ? "Fetching the patch list..." : "No patch list: Update Patch List.")
		                                : "Nothing to show.");
	ImGui::EndChild();
	ImGui::End();
}
