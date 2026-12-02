/* ps4_crt1.c: the PS4 program start object, in place of OpenOrbis's crt1.o.
 *
 * The same entry point and the same Sony parameter tables, with one change:
 * the kernel memory parameters ask for more flexible memory. Without that
 * the app gets the system default, about 185 MB free by the time Theseus
 * runs, which is where libc's malloc (and so every C++ allocation) comes from:
 * the dashboard ran out after a few screens and crashed in an allocation.
 *
 * Layouts follow the original object byte for byte (version words included);
 * only _sceKernelMemParam.flexibleMemorySize is new. PS4 builds only. */

#ifdef __ORBIS__

#include <stdint.h>
#include <stddef.h>

#ifndef PS4_FLEXIBLE_MEMORY_BYTES
#define PS4_FLEXIBLE_MEMORY_BYTES ((uint64_t)448 << 20)
#endif

int main(int, char **, char **);
void _init(void) __attribute__((weak));
void _fini(void) __attribute__((weak));
int __libc_start_main(int (*)(int, char **, char **), int, char **,
                      void (*)(void), void (*)(void), void (*)(void));

/* Libc heap settings, as in crt1.o's .data. */
static uint64_t sceLibcHeapExtendedAlloc = 1;
static uint64_t sceLibcHeapSize = (uint64_t)-1;
__attribute__((used)) static uint32_t sce_libc_heap_delayed_alloc = 0;
__attribute__((used)) static uint32_t sce_libc_heap_extended_alloc = 0;

static uint64_t s_flexibleMemorySize = PS4_FLEXIBLE_MEMORY_BYTES;

__attribute__((section(".data.rel.ro._sceLibcMallocReplace"), used))
static const uint64_t sceLibcMallocReplace[14] = { 0x70, 1 };
__attribute__((section(".data.rel.ro._sceLibcNewReplace"), used))
static const uint64_t sceLibcNewReplace[14] = { 0x70, 2 };
__attribute__((section(".data.rel.ro._sceLibcMallocReplaceForTls"), used))
static const uint64_t sceLibcMallocReplaceForTls[7] = { 0x38, 1 };

__attribute__((section(".data.rel.ro._sceLibcParam"), used))
static const uint64_t _sceLibcParam[18] = {
    0x90,
    0x10000000cull,
    (uint64_t)(uintptr_t)&sceLibcHeapSize,              /* 0x10 */
    0,
    (uint64_t)(uintptr_t)&sceLibcHeapExtendedAlloc,     /* 0x20 */
    0,
    (uint64_t)(uintptr_t)sceLibcMallocReplace,          /* 0x30 */
    (uint64_t)(uintptr_t)sceLibcNewReplace,             /* 0x38 */
    0, 0, 0, 0,
    (uint64_t)(uintptr_t)sceLibcMallocReplaceForTls,    /* 0x60 */
};

/* SceKernelMemParam: size, extendedPageTable, flexibleMemorySize, ... */
__attribute__((section(".data.rel.ro._sceKernelMemParam"), used))
static const uint64_t _sceKernelMemParam[6] = {
    0x30,
    0,
    (uint64_t)(uintptr_t)&s_flexibleMemorySize,         /* 0x10 */
};

__attribute__((section(".data.rel.ro._sceKernelFsParam"), used))
static const uint64_t _sceKernelFsParam[2] = { 0x10 };

__attribute__((section(".data.sce_process_param"), used))
static const uint64_t _sceProcessParam[10] = {
    0x50,
    0x000000034942524full,      /* "ORBI", version 3 */
    0x04508101ull,              /* SDK version */
    0, 0, 0, 0,
    (uint64_t)(uintptr_t)_sceLibcParam,                 /* 0x38 */
    (uint64_t)(uintptr_t)_sceKernelMemParam,            /* 0x40 */
    (uint64_t)(uintptr_t)_sceKernelFsParam,             /* 0x48 */
};

char *__ps4Argv[4] __attribute__((aligned(16)));

void _start_ps4_c(int *args)
{
    __libc_start_main(main, args[0], (char **)(args + 2), _init, _fini, 0);
}

__asm__(".text\n"
        ".globl _start\n"
        ".type _start,@function\n"
        "_start:\n"
        "  jmp _start_ps4_c\n");

#endif /* __ORBIS__ */
