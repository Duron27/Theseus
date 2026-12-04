// x360_stubs.cpp: what the Xbox 360 build has no library for yet.
//
// The 360 build (THESEUS_HOST_X360) leaves out audio_sdl.cpp (SDL_mixer),
// boot_anim.cpp and media_player.cpp (mpv) and http_util.cpp (curl), and
// links this instead: the dashboard runs silent, plays no boot movie or
// media, and every network fetch fails as a fetch with no network does.
// Each part goes once its library is built for the 360 (SDL audio over
// SDL3-xenon, ffmpeg from the openmw-xenon prefix, xsdk sockets).
#include "platform.h"
#if defined(THESEUS_HOST_X360)

#include "audio_sdl.h"
#include "boot_anim.h"
#include "media_player.h"
#include "http_util.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

// ── Audio (audio_sdl.cpp) ───────────────────────────────────────────────
extern "C" {
int g_audioBufferFrames = 1024;

int  DashAudio_Init(void) { return 0; }
void DashAudio_Shutdown(void) {}
int  DashAudio_LoadSound(const char*) { return -1; }
void DashAudio_FreeSound(int) {}
int  DashAudio_PlaySound(int, int, int) { return -1; }
void DashAudio_StopChannel(int) {}
void DashAudio_PauseChannel(int) {}
void DashAudio_ResumeChannel(int) {}
int  DashAudio_IsChannelPlaying(int) { return 0; }
void DashAudio_SetChannelVolume(int, float) {}
void DashAudio_SetChannelPan(int, float) {}
void DashAudio_FadeOutChannel(int, int) {}
int  DashAudio_LoadMusic(const char*) { return 0; }
void DashAudio_FreeMusic(void) {}
void DashAudio_PlayMusic(int, int) {}
void DashAudio_StopMusic(int) {}
void DashAudio_PauseMusic(void) {}
void DashAudio_ResumeMusic(void) {}
int  DashAudio_IsMusicPlaying(void) { return 0; }
void DashAudio_SetMusicVolume(float) {}
double DashAudio_GetMusicPosition(void) { return 0.0; }
double DashAudio_GetMusicDuration(void) { return 0.0; }
int  DashAudio_DidChannelFinish(int) { return 1; }
void DashAudio_MuteAll(void) {}
void DashAudio_UnmuteAll(void) {}
void DashAudio_SetMasterVolume(float) {}
void DashAudio_GetPCMSamples(int16_t* l, int16_t* r, int count)
{
    if (l) memset(l, 0, sizeof *l * (count > 0 ? count : 0));
    if (r) memset(r, 0, sizeof *r * (count > 0 ? count : 0));
}
int  DashAudio_GetPCMSampleCount(void) { return 0; }

int  DashMusic_Scan(const char*) { return 0; }
const char* DashMusic_GetConfiguredRoot(void) { return "Data/Music"; }
int  DashMusic_GetSoundtrackCount(void) { return 0; }
int  DashMusic_GetSoundtrackID(int) { return -1; }
int  DashMusic_GetSoundtrackIndexFromID(int) { return -1; }
const char* DashMusic_GetSoundtrackName(int) { return ""; }
int  DashMusic_GetSongCount(int) { return 0; }
int  DashMusic_GetSongID(int, int) { return -1; }
const char* DashMusic_GetSongName(int, int) { return ""; }
const char* DashMusic_GetSongPath(int, int) { return ""; }
int  DashMusic_GetSongDuration(int, int) { return 0; }
const char* DashMusic_GetSongPathByID(int) { return NULL; }
const char* DashMusic_FormatTime(int totalSeconds)
{
    static char buf[16];
    if (totalSeconds < 0) totalSeconds = 0;
    snprintf(buf, sizeof buf, "%d:%02d", totalSeconds / 60, totalSeconds % 60);
    return buf;
}
int DashMusic_GetCurrentSoundtrackIdx(void) { return -1; }
const char* DashMusic_GetSoundtrackAlbumPath(int) { return NULL; }
const unsigned char* DashMusic_GetAlbumRGBA(int, int* w, int* h)
{
    if (w) *w = 0;
    if (h) *h = 0;
    return NULL;
}
}

// ── Boot movie (boot_anim.cpp) ──────────────────────────────────────────
bool BootAnim_PlayAndWait(SDL_Window*, const char*) { return false; }

// ── Media player (media_player.cpp) ─────────────────────────────────────
bool MediaPlayer_Init() { return false; }
void MediaPlayer_Shutdown() {}
bool MediaPlayer_Open(const char*) { return false; }
bool MediaPlayer_OpenAt(const char*, double) { return false; }
void MediaPlayer_Play() {}
void MediaPlayer_Pause() {}
void MediaPlayer_TogglePause() {}
void MediaPlayer_Stop() {}
void MediaPlayer_Seek(double) {}
void MediaPlayer_SeekRelative(double) {}
void MediaPlayer_NextChapter() {}
void MediaPlayer_PrevChapter() {}
int  MediaPlayer_GetChapter() { return 0; }
void MediaPlayer_NextAudioTrack() {}
void MediaPlayer_NextSubtitleTrack() {}
int  MediaPlayer_GetTracks(MediaTrack*, int) { return 0; }
void MediaPlayer_SetAudioTrack(int) {}
void MediaPlayer_SetSubtitleTrack(int) {}
void MediaPlayer_SetSpeed(double) {}
double MediaPlayer_GetSpeed() { return 1.0; }
MediaPlayerState MediaPlayer_GetState() { return MP_IDLE; }
double MediaPlayer_GetPosition() { return 0.0; }
double MediaPlayer_GetDuration() { return 0.0; }
bool   MediaPlayer_HasVideo() { return false; }
unsigned int MediaPlayer_GetVideoTexture(int* w, int* h)
{
    if (w) *w = 0;
    if (h) *h = 0;
    return 0;
}
void MediaPlayer_Update() {}
void MediaPlayer_RenderToScreen(int, int) {}
void MediaPlayer_FrameStep() {}
void MediaPlayer_FrameBackStep() {}
void MediaPlayer_SetZoom(double) {}
void MediaPlayer_SetZoomPos(double, double) {}
void MediaPlayer_SetABLoopA() {}
void MediaPlayer_SetABLoopB() {}
void MediaPlayer_ClearABLoop() {}
int  MediaPlayer_GetABRepeatState() { return 0; }
int         MediaPlayer_GetAudioChannels() { return 0; }
int         MediaPlayer_GetAudioFormat() { return 3; }
const char* MediaPlayer_GetAudioLanguage() { return ""; }
const char* MediaPlayer_GetSubtitleLanguage() { return ""; }
int         MediaPlayer_GetSubtitleTrack() { return 0; }
void MediaPlayer_SetMasterVolume(float) {}

// ── HTTP (http_util.cpp) ────────────────────────────────────────────────
static HttpResponse no_network()
{
    HttpResponse r;
    r.status = 0;
    r.error = "no HTTP client in the Xbox 360 build yet";
    return r;
}

std::string Http_UrlEncode(const std::string& s)
{
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back((char)c);
        } else {
            out.push_back('%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 0xF]);
        }
    }
    return out;
}

bool Http_IsSafeFileId(const std::string& id)
{
    if (id.empty() || id.size() > 128 || id[0] == '.') return false;
    for (char c : id) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
        if (!ok) return false;
    }
    return true;
}

std::string Http_GetToString(const std::string&) { return ""; }
bool Http_GetToFile(const std::string&, const std::string&) { return false; }
HttpResponse Http_Get(const std::string&, const HttpHeaders&) { return no_network(); }
HttpResponse Http_Post(const std::string&, const std::string&, const HttpHeaders&) { return no_network(); }
HttpResponse Http_Delete(const std::string&, const HttpHeaders&) { return no_network(); }

// ── POSIX processes (libc) ──────────────────────────────────────────────
// A title has no other processes: the desktop's restart (execv), ImGui's
// "open in shell" and the SMB mount helper fail as they would with no such
// program. newlib's clock() wants times(); xsdk has no process times, so it
// gets the monotonic clock as user time.
#include <errno.h>
#include <spawn.h>
#include <sys/times.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
extern "C" {
int execv(const char*, char* const[]) { errno = ENOSYS; return -1; }
int execvp(const char*, char* const[]) { errno = ENOSYS; return -1; }
pid_t fork(void) { errno = ENOSYS; return -1; }
pid_t waitpid(pid_t, int*, int) { errno = ECHILD; return -1; }
uid_t getuid(void) { return 0; }
int posix_spawnp(pid_t*, const char*, const posix_spawn_file_actions_t*,
                 const posix_spawnattr_t*, char* const[], char* const[]) { return ENOSYS; }
clock_t times(struct tms* t)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    clock_t c = (clock_t)(ts.tv_sec * CLOCKS_PER_SEC + ts.tv_nsec / (1000000000 / CLOCKS_PER_SEC));
    if (t) { t->tms_utime = c; t->tms_stime = 0; t->tms_cutime = 0; t->tms_cstime = 0; }
    return c;
}
}

#endif // THESEUS_HOST_X360
