// xbox_host.cpp: an Xbox game shown in the dashboard's window.
//
// xbeloader can't run in this process (it takes the low 4 GB of the address
// space, the fault handlers and SDL's main thread), so it runs as a child as
// before, but without a window: RECOMP_HOST_SHM names a file both map
// (xbhost_shm.h). The game writes each finished frame there; we draw the
// newest one full screen, the way an xCloud stream is drawn, and hand the
// keyboard back. Controllers are read by the game itself.
//
// Leaving: the game quitting, F7, the Guide button, or Back + Start held for
// a moment. All of them ask the game to exit; the launcher sees the process
// end and calls XboxHost_End.

#include "xbox_host.h"
#include "xbhost_shm.h"
#include "xbox_vgames.h"
#include "host.h"
#include "pads.h"
#include "d3d8_sdl.h"
#include "display.h"

#include <stdio.h>
#include <string.h>
#include <vector>

extern SDL_Window* g_pSDLWindow;

bool g_xboxHostActive = false;

static XbHostShm* s_shm;
static char       s_path[256];
static Uint32     s_quitAskedMs;     // when we asked the game to exit
static Uint32     s_comboSinceMs;    // Back + Start held since
static const Uint32 kComboHoldMs = 1500;
#if !defined(THESEUS_HOST_X360) && !defined(__ORBIS__)
// A key pressed and let go between two XboxHost_Frame samples never reached
// the game: the shared buffer carries the held state only. Each key-down
// event keeps its key pressed there for at least this long.
#define XBOX_HOST_KEY_TAP 1
static const Uint32 kKeyTapMs = 100;
static Uint32     s_keyTapUntil[512];
#endif

// The last frame shown; dropped at every launch and return, so a new game
// starts black instead of flashing the previous one until its first frame.
static bgfx::TextureHandle s_tex = BGFX_INVALID_HANDLE;
static uint32_t s_tw, s_th, s_seq;

static void DropFrame()
{
	if (bgfx::isValid(s_tex)) bgfx::destroy(s_tex);
	s_tex = BGFX_INVALID_HANDLE;
	s_tw = s_th = s_seq = 0;
}

static void FreeShm()
{
	if (s_shm) Host_ShmFree(s_shm, (size_t)XBHOST_FILE_BYTES, s_path);
	s_shm = NULL;
	s_path[0] = 0;
}

bool XboxHost_Prepare()
{
	FreeShm();
	DropFrame();
	s_shm = (XbHostShm*)Host_ShmCreate((size_t)XBHOST_FILE_BYTES, s_path, sizeof(s_path));
	if (!s_shm) {
		fprintf(stderr, "[xbox-host] no shared memory; the game gets its own window\n");
		return false;
	}
	s_shm->magic = XBHOST_MAGIC;
	s_shm->version = XBHOST_VERSION;
	s_shm->reading = ~0u;
	Host_SetEnv("RECOMP_HOST_SHM", s_path);
	return true;
}

void XboxHost_Started(bool ok)
{
	Host_SetEnv("RECOMP_HOST_SHM", NULL);   // only that child gets it
	if (!ok) { FreeShm(); return; }
	g_xboxHostActive = true;
	s_quitAskedMs = 0;
	s_comboSinceMs = 0;
	fprintf(stderr, "[xbox-host] game drawing into this window (%s)\n", s_path);
}

void XboxHost_End()
{
	if (!g_xboxHostActive && !s_shm) return;
	g_xboxHostActive = false;
	FreeShm();
	DropFrame();
	fprintf(stderr, "[xbox-host] back to the dashboard\n");
}

static void AskQuit(const char* why)
{
	if (!s_shm || s_quitAskedMs) return;
	s_shm->quit = 1;
	s_quitAskedMs = SDL_GetTicks();
	fprintf(stderr, "[xbox-host] leaving the game (%s)\n", why);
}

void XboxHost_AskQuit()
{
	AskQuit("dashboard closing");
}

bool XboxHost_HandleEvent(const SDL_Event* ev)
{
	switch (ev->type) {
	case SDL_KEYDOWN:
		if (ev->key.keysym.sym == SDLK_F7) AskQuit("F7");
#if defined(XBOX_HOST_KEY_TAP)
		if (!ev->key.repeat && (unsigned)ev->key.keysym.scancode < 512)
			s_keyTapUntil[ev->key.keysym.scancode] = SDL_GetTicks() + kKeyTapMs;
#endif
		return true;
	case SDL_KEYUP:
	case SDL_TEXTINPUT:
	case SDL_TEXTEDITING:
	case SDL_MOUSEMOTION:
	case SDL_MOUSEBUTTONDOWN:
	case SDL_MOUSEBUTTONUP:
	case SDL_MOUSEWHEEL:
	case SDL_CONTROLLERAXISMOTION:
	case SDL_CONTROLLERBUTTONUP:
	case SDL_JOYAXISMOTION:
	case SDL_JOYBUTTONDOWN:
	case SDL_JOYBUTTONUP:
	case SDL_JOYHATMOTION:
		return true;
	case SDL_CONTROLLERBUTTONDOWN:
		if (ev->cbutton.button == SDL_CONTROLLER_BUTTON_GUIDE) AskQuit("Guide");
		return true;
	default:
		return false;   // window, quit and pad hot plug stay the dashboard's
	}
}

void XboxHost_Frame()
{
	if (!g_xboxHostActive || !s_shm) return;

	// The keyboard, while the window has it; nothing held otherwise.
	bool focused = g_pSDLWindow && (SDL_GetWindowFlags(g_pSDLWindow) & SDL_WINDOW_INPUT_FOCUS);
	int n = 0;
	const Uint8* ks = SDL_GetKeyboardState(&n);
#if defined(XBOX_HOST_KEY_TAP)
	Uint32 tnow = SDL_GetTicks();
	for (int i = 0; i < 512; i++) {
		bool down = i < n && ks[i];
		if (!down && s_keyTapUntil[i] && (Sint32)(s_keyTapUntil[i] - tnow) > 0) down = true;
		else if (!down) s_keyTapUntil[i] = 0;
		s_shm->keys[i] = (focused && i != SDL_SCANCODE_F7 && down) ? 1 : 0;
	}
#else
	for (int i = 0; i < 512; i++)
		s_shm->keys[i] = (focused && i < n && i != SDL_SCANCODE_F7) ? ks[i] : 0;
#endif

	// Back + Start held on any pad.
	bool combo = false;
	for (int i = 0; i < Pads_Count() && !combo; i++) {
		combo = Pads_PadButton(i, SDL_CONTROLLER_BUTTON_BACK) &&
		        Pads_PadButton(i, SDL_CONTROLLER_BUTTON_START);
	}
	Uint32 now = SDL_GetTicks();
	if (!combo) s_comboSinceMs = 0;
	else if (!s_comboSinceMs) s_comboSinceMs = now;
	else if (now - s_comboSinceMs >= kComboHoldMs) AskQuit("Back + Start");
}

void XboxHost_Draw()
{
	if (s_shm && s_shm->frame_seq && s_shm->frame_seq != s_seq) {
		// Claim the newest slot, then check it is still the newest: the game
		// never writes a slot we have claimed, only one it may already have
		// picked before the claim, and that one is no longer the newest.
		uint32_t slot;
		for (int tries = 0; tries < 4; tries++) {
			slot = __atomic_load_n(&s_shm->latest, __ATOMIC_ACQUIRE);
			__atomic_store_n(&s_shm->reading, slot, __ATOMIC_SEQ_CST);
			if (__atomic_load_n(&s_shm->latest, __ATOMIC_SEQ_CST) == slot) break;
		}
		s_seq = s_shm->frame_seq;
		uint32_t w = s_shm->w[slot], h = s_shm->h[slot];
		if (slot < XBHOST_SLOTS && w && h && w <= XBHOST_MAX_W && h <= XBHOST_MAX_H) {
			if (!bgfx::isValid(s_tex) || w != s_tw || h != s_th) {
				if (bgfx::isValid(s_tex)) bgfx::destroy(s_tex);
				s_tex = bgfx::createTexture2D((uint16_t)w, (uint16_t)h, false, 1,
					bgfx::TextureFormat::BGRA8,
					BGFX_TEXTURE_BLIT_DST | BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP);
				s_tw = w; s_th = h;
			}
			if (bgfx::isValid(s_tex))
				bgfx::updateTexture2D(s_tex, 0, 0, 0, 0, (uint16_t)w, (uint16_t)h,
					bgfx::copy(xbhost_slot(s_shm, slot), w * h * 4));
		}
		__atomic_store_n(&s_shm->reading, ~0u, __ATOMIC_RELEASE);
	}
	if (!s_shm) DropFrame();

	int dw = 1280, dh = 720;
	if (g_pSDLWindow) Plat_GetDrawableSize(&dw, &dh);
	bgfx::setViewRect(0, 0, 0, (uint16_t)dw, (uint16_t)dh);
	bgfx::setViewClear(0, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x000000ff, 1.0f, 0);
	if (bgfx::isValid(s_tex) && s_tw && s_th) {
		// The console's picture is 4:3 whatever the surface size, or 16:9
		// (anamorphic) when games are told the TV is widescreen.
		float qw, qh;
		// A mode wider than 720x480 (768x480) is not anamorphic: drawn at
		// its own shape, centred, with bars at the sides.
		if ((uint64_t)s_tw * 100 > (uint64_t)s_th * 155)
			Bgfx_AspectFitNDC((int)s_tw, (int)s_th, dw, dh, qw, qh);
		else if (g_xboxEmu.widescreen) Bgfx_AspectFitNDC(16, 9, dw, dh, qw, qh);
		else                      Bgfx_AspectFitNDC(4, 3, dw, dh, qw, qh);
		Bgfx_BlitTexturedQuad(s_tex, qw, qh);
	} else {
		bgfx::touch(0);   // black until the first frame
	}
}
