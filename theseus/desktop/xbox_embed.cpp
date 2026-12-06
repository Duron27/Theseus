// xbox_embed.cpp: Xbox games run inside this app, for hosts that can't start
// another program (the PS4). xbeloader is linked in (THESEUS_XBELOADER_EMBED)
// and gets the whole process to itself: launching a game saves its path and
// relaunches this app, which then runs the game instead of the dashboard.
// When the game ends, or quick-reboots into another image of the disc, the
// app relaunches again, back to the dashboard or into the next image.
//
// The handover is one file, <user data>/System/launch_xbe.txt: the XBE (or
// disc image) on the first line, and a launch data page file on the second
// when a quick reboot left one (xboxrecomp kernel_bridge.c).

#include "std.h"
#include "xbox_embed.h"
#include "app_paths.h"
#include <string>

#if defined(__ORBIS__) && defined(THESEUS_XBELOADER_EMBED)

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <errno.h>
#include <stdint.h>
#include <sys/mman.h>
#include <unistd.h>
#include <orbis/SystemService.h>
#include "xbox_vgames.h"

extern "C" {
int xbeloader_main(int argc, char** argv);
extern void (*recomp_host_return)(int code);
extern void (*recomp_host_relaunch)(const char* xbe, const char* page_file);
}

static std::string LaunchFile()
{
	std::string dir = std::string(Plat_UserDataDir()) + "/System";
	mkdir(dir.c_str(), 0777);
	return dir + "/launch_xbe.txt";
}

static void Relaunch()
{
	fflush(NULL);
	sceSystemServiceLoadExec("/app0/eboot.bin", NULL);
	// LoadExec doesn't return when it works.
	fprintf(stderr, "[XboxEmbed] relaunch failed; exiting\n");
	_exit(1);
}

static bool WriteLaunch(const char* xbe, const char* pageFile)
{
	std::string path = LaunchFile(), tmp = path + ".tmp";
	FILE* f = fopen(tmp.c_str(), "w");
	if (!f) {
		fprintf(stderr, "[XboxEmbed] can't write %s\n", tmp.c_str());
		return false;
	}
	fprintf(f, "%s\n%s\n", xbe, pageFile ? pageFile : "");
	fclose(f);
	if (rename(tmp.c_str(), path.c_str()) != 0) {
		remove(tmp.c_str());
		return false;
	}
	return true;
}

// The game ended (HalReturnToFirmware, ExitProcess): back to the dashboard.
static void HostReturn(int code)
{
	fprintf(stderr, "[XboxEmbed] game ended (%d); back to the dashboard\n", code);
	remove(LaunchFile().c_str());
	Relaunch();
}

// A quick reboot into another image of the disc (XLaunchNewImage).
static void HostRelaunch(const char* xbe, const char* pageFile)
{
	fprintf(stderr, "[XboxEmbed] quick reboot into %s\n", xbe);
	if (WriteLaunch(xbe, pageFile)) Relaunch();
}

static void Chomp(char* s)
{
	size_t n = strlen(s);
	while (n && (s[n - 1] == '\n' || s[n - 1] == '\r')) s[--n] = '\0';
}

bool XboxEmbed_RunPending()
{
	std::string path = LaunchFile();
	FILE* f = fopen(path.c_str(), "r");
	if (!f) return false;
	char xbe[1024] = "", page[1024] = "";
	if (!fgets(xbe, sizeof(xbe), f)) xbe[0] = '\0';
	if (!fgets(page, sizeof(page), f)) page[0] = '\0';
	fclose(f);
	// Taken now: if the game crashes, the next start is the dashboard.
	remove(path.c_str());
	Chomp(xbe);
	Chomp(page);
	if (!xbe[0]) return false;

	setenv("RECOMP_XBOX_ROOT", XboxVGames_Root(), 1);
	if (page[0]) setenv("RECOMP_LAUNCH_PAGE", page, 1);
	recomp_host_return = HostReturn;
	recomp_host_relaunch = HostRelaunch;

	// The game's own log: klog capture isn't dependable, and the app's log
	// is rewritten by the relaunch that follows the game.
	{
		std::string log = std::string(Plat_UserDataDir()) + "/System/xbeloader.log";
		int fd = open(log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
		if (fd >= 0) {
			fflush(stdout);
			fflush(stderr);
			int r1 = dup2(fd, 1), r2 = dup2(fd, 2);
			char note[160];
			int n = snprintf(note, sizeof(note), "[XboxEmbed] log fd %d, dup2 -> %d %d (errno %d)\n",
			                 fd, r1, r2, errno);
			(void)!write(fd, note, n);
			if (r1 == 1 && r2 == 2) {
				close(fd);
			} else {
				// The console won't let fds 1 and 2 be replaced: point the
				// stdio streams at the file instead.
				// The pointers sit in RELRO (read-only after load), so the
				// page is opened for writing just for the swap.
				FILE* lf = fdopen(fd, "w");
				uintptr_t pg = (uintptr_t)&stdout & ~(uintptr_t)0x3FFF;
				size_t span = ((uintptr_t)&stderr > (uintptr_t)&stdout ? (uintptr_t)&stderr : (uintptr_t)&stdout)
				              + sizeof(FILE*) - pg;
				if (lf && mprotect((void*)pg, span, PROT_READ | PROT_WRITE) == 0) {
					*(FILE**)&stdout = lf;
					*(FILE**)&stderr = lf;
					mprotect((void*)pg, span, PROT_READ);
				} else {
					n = snprintf(note, sizeof(note), "[XboxEmbed] can't swap stdio (errno %d)\n", errno);
					(void)!write(fd, note, n);
				}
			}
			setvbuf(stdout, NULL, _IOLBF, 0);
			setvbuf(stderr, NULL, _IONBF, 0);
		}
	}
	fprintf(stderr, "[XboxEmbed] running %s (root %s)\n", xbe, XboxVGames_Root());
	char arg0[] = "xbeloader";
	char* argv[] = { arg0, xbe, NULL };
	int rc = xbeloader_main(2, argv);
	HostReturn(rc);
	return true;
}

bool XboxEmbed_Launch(const char* spec)
{
	// Our launches are "<loader>" "<xbe>": the path is the second quoted part.
	const char* q = spec ? strchr(spec, '"') : NULL;
	q = q ? strchr(q + 1, '"') : NULL;          // end of the loader
	q = q ? strchr(q + 1, '"') : NULL;          // start of the path
	const char* e = q ? strchr(q + 1, '"') : NULL;
	if (!q || !e || e == q + 1) {
		fprintf(stderr, "[XboxEmbed] can't read a game path from %s\n", spec ? spec : "(null)");
		return false;
	}
	std::string xbe(q + 1, e);
	fprintf(stderr, "[XboxEmbed] launching %s\n", xbe.c_str());
	if (!WriteLaunch(xbe.c_str(), NULL)) return false;
	Relaunch();
	return true;
}

bool XboxEmbed_Available() { return true; }

#elif defined(__ORBIS__)

// The native loader (xbeloader/ps4native) can't share a process with this
// app: the PS4 maps every eboot at 0x400000, inside the Xbox RAM the game must
// see at its own addresses, and this one is far too big to leave out of it.
// So the package carries the loader's small stub as /app0/xbeloader.bin (with
// sce_module/libxbeloader.prx) and a launch switches the app over to it. The
// game and settings go in xbeloader's hand-off, <loader dir>/launch.cfg
// (xbeloader main.c ps4_take_handoff), and the loader switches back to
// /app0/eboot.bin when the game ends.

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <orbis/SystemService.h>
#include "xbox_vgames.h"

static const char kLoader[] = "/app0/xbeloader.bin";
static const char kLoaderDir[] = "/data/xbeloader";

bool XboxEmbed_RunPending() { return false; }

bool XboxEmbed_Launch(const char* spec)
{
	// Our launches are "<loader>" "<xbe>": the path is the second quoted part.
	const char* q = spec ? strchr(spec, '"') : NULL;
	q = q ? strchr(q + 1, '"') : NULL;          // end of the loader
	q = q ? strchr(q + 1, '"') : NULL;          // start of the path
	const char* e = q ? strchr(q + 1, '"') : NULL;
	if (!q || !e || e == q + 1) {
		fprintf(stderr, "[XboxEmbed] can't read a game path from %s\n", spec ? spec : "(null)");
		return false;
	}
	std::string xbe(q + 1, e);
	std::string path = std::string(kLoaderDir) + "/launch.cfg", tmp = path + ".tmp";
	mkdir(kLoaderDir, 0777);
	FILE* f = fopen(tmp.c_str(), "w");
	if (!f) {
		fprintf(stderr, "[XboxEmbed] can't write %s\n", tmp.c_str());
		return false;
	}
	fprintf(f, "%s\nRECOMP_XBOX_ROOT=%s\nXBELOADER_SELF=%s\nXBELOADER_RETURN=/app0/eboot.bin\n",
	        xbe.c_str(), XboxVGames_Root(), kLoader);
	fclose(f);
	if (rename(tmp.c_str(), path.c_str()) != 0) {
		remove(tmp.c_str());
		return false;
	}
	fprintf(stderr, "[XboxEmbed] launching %s in %s\n", xbe.c_str(), kLoader);
	fflush(NULL);
	sceSystemServiceLoadExec(kLoader, NULL);
	// LoadExec doesn't return when it works.
	fprintf(stderr, "[XboxEmbed] can't start %s\n", kLoader);
	remove(path.c_str());
	return false;
}

bool XboxEmbed_Available()
{
	struct stat st;
	return stat(kLoader, &st) == 0;
}

#else

bool XboxEmbed_RunPending() { return false; }
bool XboxEmbed_Launch(const char*) { return false; }
bool XboxEmbed_Available() { return false; }

#endif
