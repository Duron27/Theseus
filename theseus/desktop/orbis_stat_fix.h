// orbis_stat_fix.h: force-included into every PS4 (OpenOrbis) translation
// unit by build/Makefile.
//
// The PS4 kernel fills a FreeBSD 9 struct stat (16-bit st_mode and st_nlink),
// but the OpenOrbis headers give mode_t 32 bits, so every field after st_mode
// is misplaced: st_size reads st_blocks, mtime is wrong too. That made every
// file size check fail (default.xip "header does not describe this file").
// stat()/fstat() here read into the kernel's layout and copy the fields out.
#pragma once
#if defined(__ORBIS__) && defined(__cplusplus)
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>

struct PS4KernelStatLayout {
	uint32_t dev, ino;
	uint16_t mode, nlink;
	uint32_t uid, gid, rdev;
	struct timespec atim, mtim, ctim;
	int64_t size, blocks;
	uint32_t blksize, flags, gen;
	int32_t lspare;
	struct timespec birthtim;
	uint8_t pad[16];   // room for a struct stat bigger than the kernel's
};
static_assert(sizeof(PS4KernelStatLayout) >= 120, "FreeBSD 9 struct stat is 120 bytes");

static inline void OrbisStatFromKernel(const PS4KernelStatLayout& k, struct stat* st) {
	memset(st, 0, sizeof(*st));
	st->st_mode = k.mode;
	st->st_nlink = k.nlink;
	st->st_uid = k.uid;
	st->st_gid = k.gid;
	st->st_size = k.size;
	st->st_blocks = k.blocks;
	st->st_blksize = k.blksize;
	st->st_atim = k.atim;
	st->st_mtim = k.mtim;
	st->st_ctim = k.ctim;
}
static inline int OrbisStat(const char* path, struct stat* st) {
	PS4KernelStatLayout k;
	int r = (stat)(path, (struct stat*)&k);
	if (r == 0) OrbisStatFromKernel(k, st);
	return r;
}
static inline int OrbisFstat(int fd, struct stat* st) {
	PS4KernelStatLayout k;
	int r = (fstat)(fd, (struct stat*)&k);
	if (r == 0) OrbisStatFromKernel(k, st);
	return r;
}
static inline int OrbisLstat(const char* path, struct stat* st) {
	PS4KernelStatLayout k;
	int r = (lstat)(path, (struct stat*)&k);
	if (r == 0) OrbisStatFromKernel(k, st);
	return r;
}
// Function-like macros: `struct stat st;` is untouched, calls are redirected.
#define stat(p, s) OrbisStat(p, s)
#define fstat(f, s) OrbisFstat(f, s)
#define lstat(p, s) OrbisLstat(p, s)
#endif
