/* dlfcn for sdl2-compat on the console (xenon/sdl2compat/dlfcn.c): the one "library" is SDL3, linked in statically
   with its symbols renamed. */
#ifndef XENON_SDL2COMPAT_DLFCN_H
#define XENON_SDL2COMPAT_DLFCN_H
#define RTLD_LAZY 1
#define RTLD_NOW 2
#define RTLD_LOCAL 0
#define RTLD_GLOBAL 0x100
#ifdef __cplusplus
extern "C" {
#endif
void *dlopen(const char *name, int flags);
void *dlsym(void *handle, const char *name);
int dlclose(void *handle);
char *dlerror(void);
#ifdef __cplusplus
}
#endif
#endif
