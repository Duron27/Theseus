/* dlfcn.h for the Xbox 360 build (xsdk): a title loads no shared libraries.
 * Code that probes for one (bx's os.cpp, optional loaders) gets "not found". */
#ifndef THESEUS_X360_DLFCN_H
#define THESEUS_X360_DLFCN_H

#define RTLD_LAZY   0x0001
#define RTLD_NOW    0x0002
#define RTLD_LOCAL  0x0000
#define RTLD_GLOBAL 0x0100
#define RTLD_DEFAULT ((void*)0)

#ifdef __cplusplus
extern "C" {
#endif

static inline void* dlopen(const char* file, int mode) { (void)file; (void)mode; return 0; }
static inline int dlclose(void* handle) { (void)handle; return 0; }
static inline void* dlsym(void* handle, const char* name) { (void)handle; (void)name; return 0; }
static inline char* dlerror(void) { return (char*)"no shared libraries on the Xbox 360"; }

#ifdef __cplusplus
}
#endif

#endif /* THESEUS_X360_DLFCN_H */
