// host_x360_app.cpp: host.h's process plumbing for the Xbox 360 (xsdk).
//
// The 360 build links this in place of host_posix_app.cpp. A title has no
// other processes, no signals, no window system and no dlopen, so spawning,
// file dialogs and crash signals say "not here". Paths are xsdk's: "game:" is
// the folder the XEX was launched from, and '/' works as the separator.
#include "platform.h"
#if defined(THESEUS_HOST_X360)

#include "host.h"

#include <SDL.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <xsdk/log.h>

struct HostProc { int unused; };

void Host_ConsoleOrLog(const char* logPath)
{
	// stdout and stderr stay on xsdk's log: game:\default.log, and live over
	// UDP when net_log.txt sits beside the XEX (Aurora's FTP is down while a
	// title runs, so a file of our own can only be read after a reboot).
	xsdk_log_write("theseus: stdio on the xsdk log (desktop log path %s unused)", logPath ? logPath : "");
}

void Host_BoostProcess() {}
void Host_StopLogTee() { fflush(stdout); fflush(stderr); }
// A CPU exception in any thread: the code, where, the registers that say
// how we got there and a short walk of the stack, to xsdk's log (UDP too),
// then passed on, so the title ends as it would have. Layout from xsdk's
// milestone 40 probe (docs/HARDWARE.md, "The context"): r3 points to
// { record, context }; the record is X_EXCEPTION_RECORD (code, flags,
// nested, address, count, params); the context holds IAR at 0x08, LR at
// 0x0C and r0..r31 as 64-bit values from 0x18.
#include <xsdk/kernel.h>

// Xenon traps a floating-point load or store at an address the access size
// doesn't divide (x86 and the PS4 just do it). Theseus reads floats out of
// packed data (scene property values), so the handler does the access
// itself, byte by byte, and resumes past the instruction. Each site's first
// trap is logged, to find hot ones worth an aligned copy instead.
static inline uint32_t* CtxGpr(uint8_t* ctx, int r) { return (uint32_t*)(ctx + 0x18 + 8 * r + 4); } // low word
static inline double*   CtxFpr(uint8_t* ctx, int f) { return (double*)(ctx + 0x128 + 8 * f); }

// Byte by byte through volatile, so the compiler can't make a (trapping)
// FP access of it again.
static void BytesCopy(void* dst, const void* src, int n)
{
	volatile uint8_t* d = (volatile uint8_t*)dst;
	const volatile uint8_t* s = (const volatile uint8_t*)src;
	for (int i = 0; i < n; ++i) d[i] = s[i];
}

static bool X360_EmulateUnalignedFp(uint8_t* ctx)
{
	uint32_t* iar = (uint32_t*)(ctx + 0x08);
	const uint32_t insn = *(const uint32_t*)*iar;
	const uint32_t op = insn >> 26, rt = (insn >> 21) & 31, ra = (insn >> 16) & 31, rb = (insn >> 11) & 31;
	uint32_t base = ra ? *CtxGpr(ctx, (int)ra) : 0;
	uint32_t ea;
	int size, store, update;
	if (op >= 48 && op <= 55) {                       // lfs lfsu lfd lfdu stfs stfsu stfd stfdu
		ea = base + (uint32_t)(int32_t)(int16_t)(insn & 0xffff);
		size = (op & 2) ? 8 : 4; store = op >= 52; update = op & 1;
	} else if (op == 31) {
		const uint32_t xo = (insn >> 1) & 0x3ff;
		ea = base + *CtxGpr(ctx, (int)rb);
		switch (xo) {
		case 535: size = 4; store = 0; update = 0; break; // lfsx
		case 567: size = 4; store = 0; update = 1; break; // lfsux
		case 599: size = 8; store = 0; update = 0; break; // lfdx
		case 631: size = 8; store = 0; update = 1; break; // lfdux
		case 663: size = 4; store = 1; update = 0; break; // stfsx
		case 695: size = 4; store = 1; update = 1; break; // stfsux
		case 727: size = 8; store = 1; update = 0; break; // stfdx
		case 759: size = 8; store = 1; update = 1; break; // stfdux
		default: return false;
		}
	} else
		return false;

	uint8_t* mem = (uint8_t*)(uintptr_t)ea;
	double* fr = CtxFpr(ctx, (int)rt);
	if (store) {
		if (size == 4) { const float f = (float)*fr; BytesCopy(mem, &f, 4); }
		else           { BytesCopy(mem, fr, 8); }
	} else {
		if (size == 4) { float f; BytesCopy(&f, mem, 4); *fr = (double)f; }
		else           { BytesCopy(fr, mem, 8); }
	}
	if (update && ra) {
		*CtxGpr(ctx, (int)ra) = ea;
		*(uint32_t*)(ctx + 0x18 + 8 * ra) = 0;          // high word
	}
	*iar += 4;

	static uint32_t seen[64];
	static int nseen;
	const uint32_t site = (uint32_t)(uintptr_t)(iar ? *iar - 4 : 0);
	bool known = false;
	for (int i = 0; i < nseen; ++i) if (seen[i] == site) { known = true; break; }
	if (!known && nseen < 64) {
		seen[nseen++] = site;
		xsdk_log_write("[ALIGN] unaligned FP %s of %d bytes at %08X fixed up (site %08X, LR %08X)",
			store ? "store" : "load", size, (unsigned)ea, (unsigned)site, (unsigned)*(const uint32_t*)(ctx + 0x0C));
	}
	return true;
}

// A CPU exception in any thread: the code, where, the registers that say
// how we got there and a short walk of the stack, to xsdk's log (UDP too),
// then passed on, so the title ends as it would have. Layout from xsdk's
// milestone 40 probe (docs/HARDWARE.md, "The context"): r3 points to
// { record, context }; the record is X_EXCEPTION_RECORD (code, flags,
// nested, address, count, params); the context holds IAR at 0x08, LR at
// 0x0C, r0..r31 as 64-bit values from 0x18 and f0..f31 from 0x128.
static int32_t X360_OnException(uint32_t pointers)
{
	const uint32_t* p = (const uint32_t*)pointers;
	const uint32_t* rec = (const uint32_t*)p[0];
	uint8_t* ctx = (uint8_t*)p[1];
	if (rec[0] == 0x80000002u && X360_EmulateUnalignedFp(ctx))
		return -1; // continue execution

	static volatile int reported;
	if (reported++ >= 4) return 0;
	const uint32_t iar = *(const uint32_t*)(ctx + 0x08);
	const uint32_t lr  = *(const uint32_t*)(ctx + 0x0C);
	const uint32_t r1  = *CtxGpr(ctx, 1);
	xsdk_log_write("[CRASH] exception %08X at %08X, params %u: %08X %08X; IAR %08X (insn %08X) LR %08X r1 %08X",
		(unsigned)rec[0], (unsigned)rec[3], (unsigned)rec[4], (unsigned)rec[5], (unsigned)rec[6],
		(unsigned)iar, (unsigned)*(const uint32_t*)iar, (unsigned)lr, (unsigned)r1);
	for (int r = 0; r < 32; r += 4)
		xsdk_log_write("[CRASH] r%-2d %08X %08X %08X %08X", r, (unsigned)*CtxGpr(ctx, r), (unsigned)*CtxGpr(ctx, r + 1),
			(unsigned)*CtxGpr(ctx, r + 2), (unsigned)*CtxGpr(ctx, r + 3));
	// Back chain: each frame's first word is the caller's frame; the caller's
	// return address is 4 into it (xsdk's probe).
	uint32_t frame = r1;
	for (int i = 0; i < 16 && frame && !(frame & 3); ++i) {
		const uint32_t next = *(const uint32_t*)frame;
		if (next <= frame || next - frame > 0x100000u) break;
		xsdk_log_write("[CRASH] frame %08X: ret %08X", (unsigned)next, (unsigned)*(const uint32_t*)(next + 4));
		frame = next;
	}
	return 0; // pass it on
}

void Host_InstallCrashHandler(const char*, const char*)
{
	typedef uint32_t (*SetHandler)(uint32_t first, uint32_t handler);
	HANDLE kernel = 0;
	void* set = NULL;
	if (XexGetModuleHandle("xboxkrnl.exe", &kernel) != 0 || XexGetProcedureAddress(kernel, 0x36D, &set) < 0 || !set) {
		xsdk_log_write("theseus: no RtlSetVectoredExceptionHandler, no crash report");
		return;
	}
	const uint32_t h = (uint32_t)(uintptr_t)&X360_OnException;
	((SetHandler)set)(h, h);
}

bool Host_NativeWindow(SDL_Window*, void** nwh, void** ndt, bool* wayland)
{
	// vulkan4xenon presents to the display directly (VK_KHR_display), as the
	// PS4 build does; a non-null handle keeps bgfx out of headless mode.
	*nwh = (void*)(uintptr_t)1;
	*ndt = NULL;
	*wayland = false;
	return true;
}

bool Host_WindowOccluded(SDL_Window*) { return false; }

bool Host_Spawn(const char*, bool, bool, const char*, char* err, size_t errSize, HostProc** proc)
{
	if (proc) *proc = NULL;
	if (err && errSize) snprintf(err, errSize, "the Xbox 360 can't start other programs");
	return false;
}
bool Host_ProcDone(HostProc*) { return true; }
bool Host_RunWait(const char* const*) { return false; }
void Host_ProcFree(HostProc* proc) { delete proc; }
void Host_ProcKill(HostProc*) {}
bool Host_PickFile(const char*, char*, size_t) { return false; }

bool Host_ExePath(char* out, size_t outSize)
{
	snprintf(out, outSize, "game:/default.xex");
	return true;
}

void Host_OpenFolder(const char*) {}

void Host_SetEnv(const char* name, const char* value)
{
	if (value) setenv(name, value, 1);
	else unsetenv(name);
}

bool Host_RegistryString(const char*, const char*, char*, size_t) { return false; }
bool Host_RegistryValue(int, const char*, const char*, char*, size_t) { return false; }
int  Host_RegistrySubkeys(int, const char*, char (*)[256], int) { return 0; }
bool Host_RegistrySetString(const char*, const char*, const char*) { return false; }
bool Host_RegistryDelete(const char*, const char*) { return false; }

bool Host_StartAtLogin() { return false; }
bool Host_SetStartAtLogin(bool) { return false; }
bool Host_Power(int) { return false; }   // TODO: back to Aurora / the dashboard via XamLoaderLaunchTitle

int Host_RunSelf(const char* const*, int* code, char* how, size_t howSize)
{
	if (code) *code = 0;
	if (how && howSize) snprintf(how, howSize, "no child processes on the Xbox 360");
	return HOST_CHILD_FAILED;
}

bool Host_ExecKeepsProcess() { return false; }
bool Host_HasSystemSettings() { return false; }
bool Host_OpenSystemSettings() { return false; }
int  Host_CdReadToc(int*, int, bool*) { return -1; }
const char* Host_Name() { return "Xbox 360"; }
const char* Host_DefaultShaderDir() { return "spirv360"; }

void Host_UserDataDir(char* out, size_t outSize)
{
	// Beside the XEX, so settings and the library can be managed over FTP.
	mkdir("game:/UserData", 0777);
	snprintf(out, outSize, "game:/UserData");
}

void Host_ShippedDir(const char* exeDir, char* out, size_t outSize)
{
	snprintf(out, outSize, "%s", exeDir);
}

#endif // THESEUS_HOST_X360

// The heartbeat's flip counts (sdl_main.cpp): whether xsdk's presenter, under
// vulkan4xenon's swapchain, puts frames on the screen.
#include <xsdk/present.h>
void X360_LogPresentStats()
{
	XsdkPresentStats ps;
	memset(&ps, 0, sizeof ps);
	xsdk_present_stats(&ps);
	fprintf(stderr, "[X360] present: %u vblanks, %u flips, %u missed, %u late, %u system frames\n",
	        (unsigned)ps.vblanks, (unsigned)ps.flips, (unsigned)ps.missed, (unsigned)ps.late, (unsigned)ps.system_frames);
	// What the front buffers hold: every 3rd word (tiled, so only counts
	// and colours mean anything): how many aren't the first word's colour.
	// Once, 25 s in: the shown frame's buffer, tiled as it is, to game:\fb0.raw
	// for the PC to untile (porting aid).
	static int s_calls = 0;
	if (++s_calls == 5) {
		FILE* f = fopen("game:\\fb0.raw", "wb");
		if (f) {
			const volatile uint8_t* src = (const volatile uint8_t*)xsdk_present_pixels(xsdk_present_buffer_address(0));
			static uint8_t copy[1280 * 736 * 4];
			for (size_t i = 0; i < sizeof copy; i++) copy[i] = src[i];
			fwrite(copy, 1, sizeof copy, f);
			fclose(f);
			fprintf(stderr, "[X360] wrote game:\\fb0.raw\n");
		}
	}
	for (uint32_t b = 0; b < 2; b++) {
		volatile uint32_t* px = xsdk_present_pixels(xsdk_present_buffer_address(b));
		const uint32_t first = px[0];
		uint32_t other = 0, n = 0, seen[4] = { 0, 0, 0, 0 }, nseen = 0;
		for (uint32_t i = 0; i < 1280u * 720u; i += 3, n++) {
			const uint32_t v = px[i];
			if (v == first) continue;
			other++;
			bool known = false;
			for (uint32_t k = 0; k < nseen; k++) known |= seen[k] == v;
			if (!known && nseen < 4) seen[nseen++] = v;
		}
		fprintf(stderr, "[X360] front buffer %u: %u of %u sampled words differ from %08X; others %08X %08X %08X %08X\n",
		        b, other, n, first, seen[0], seen[1], seen[2], seen[3]);
	}
}
