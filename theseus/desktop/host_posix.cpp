// host_posix.cpp: host.h for macOS and Linux.

#include "host.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <string.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#ifdef __ORBIS__
#include <orbis/libkernel.h>
#endif
#ifdef THESEUS_HAVE_SMB
// smb:// folders and files read over the network (the PS4 has no desktop to
// mount a share): xboxrecomp platform/host_smb.c.
#include "platform/host_smb.h"
#endif
#ifdef __APPLE__
#include <mach/mach.h>
#include <sys/sysctl.h>
#elif defined(__XSDK__)
#include <xsdk/kernel.h>
#else
#include <sys/sysinfo.h>
#endif

const char Host_PathSep = '/';

static void FillInfo(const struct stat& st, HostFileInfo* out) {
	out->attrs = S_ISDIR(st.st_mode) ? HOST_ATTR_DIR : 0;
	out->size  = (uint64_t)st.st_size;
	out->mtime = (int64_t)st.st_mtime;
}

bool Host_MakeDir(const char* path) {
	return mkdir(path, 0755) == 0 || errno == EEXIST;
}

bool Host_RemoveDir(const char* path)  { return rmdir(path) == 0; }
bool Host_RemoveFile(const char* path) { return remove(path) == 0; }

bool Host_Stat(const char* path, HostFileInfo* out) {
#ifdef THESEUS_HAVE_SMB
	if (hsmb_is_url(path)) {
		uint64_t size;
		int isDir;
		int64_t mtime;
		if (hsmb_stat(path, &size, &isDir, &mtime) != 0) return false;
		if (out) {
			out->attrs = isDir ? HOST_ATTR_DIR : 0;
			out->size  = size;
			out->mtime = mtime;
		}
		return true;
	}
#endif
	struct stat st;
	if (stat(path, &st) != 0) return false;
	if (out) FillInfo(st, out);
	return true;
}

bool Host_StatOpenFile(FILE* f, HostFileInfo* out) {
	struct stat st;
	if (!f || fstat(fileno(f), &st) != 0) return false;
	if (out) FillInfo(st, out);
	return true;
}

// FATX attribute bits have no POSIX meaning worth keeping.
bool Host_SetAttrs(const char*, uint32_t) { return true; }

bool Host_RenameReplace(const char* from, const char* to) {
	return rename(from, to) == 0;
}

bool Host_FlushToDisk(const char* path) {
	int fd = open(path, O_RDWR);
	if (fd < 0) return false;
	bool ok = fsync(fd) == 0;
#ifdef F_FULLFSYNC
	// macOS fsync stops at the drive's cache; this goes past it.
	if (ok) fcntl(fd, F_FULLFSYNC);
#endif
	close(fd);
	return ok;
}

bool Host_CopyFile(const char* from, const char* to, bool failIfExists) {
	struct stat st;
	if (failIfExists && stat(to, &st) == 0) return false;
	FILE* in = fopen(from, "rb");
	if (!in) return false;
	FILE* out = fopen(to, "wb");
	if (!out) { fclose(in); return false; }
	char buf[64 * 1024];
	size_t n;
	bool ok = true;
	while ((n = fread(buf, 1, sizeof(buf), in)) > 0)
		if (fwrite(buf, 1, n, out) != n) { ok = false; break; }
	fclose(in);
	if (fclose(out) != 0) ok = false;
	return ok;
}

bool Host_DiskSpace(const char* path, uint64_t* freeBytes, uint64_t* totalBytes) {
	struct statvfs vfs;
	if (statvfs(path, &vfs) != 0) return false;
	if (freeBytes)  *freeBytes  = (uint64_t)vfs.f_bavail * vfs.f_frsize;
	if (totalBytes) *totalBytes = (uint64_t)vfs.f_blocks * vfs.f_frsize;
	return true;
}

FILE* Host_TempFile() { return tmpfile(); }

int64_t Host_Seek(FILE* f, int64_t offset, int whence) {
	if (!f || fseeko(f, (off_t)offset, whence) != 0) return -1;
	return (int64_t)ftello(f);
}

struct HostDir {
	DIR* d;
	char path[512];
#ifdef THESEUS_HAVE_SMB
	HsmbDir* smb;
#endif
};

HostDir* Host_OpenDir(const char* path) {
#ifdef THESEUS_HAVE_SMB
	if (hsmb_is_url(path)) {
		HsmbDir* sd = hsmb_opendir(path);
		if (!sd) return NULL;
		HostDir* dir = (HostDir*)calloc(1, sizeof(HostDir));
		if (!dir) { hsmb_closedir(sd); return NULL; }
		dir->smb = sd;
		snprintf(dir->path, sizeof(dir->path), "%s", path);
		return dir;
	}
#endif
	DIR* d = opendir(path);
	if (!d) return NULL;
	HostDir* dir = (HostDir*)calloc(1, sizeof(HostDir));
	if (!dir) { closedir(d); return NULL; }
	dir->d = d;
	snprintf(dir->path, sizeof(dir->path), "%s", path);
	return dir;
}

bool Host_ReadDir(HostDir* dir, char* name, size_t nameSize, HostFileInfo* info) {
	if (!dir) return false;
#ifdef THESEUS_HAVE_SMB
	if (dir->smb) {
		int isDir;
		if (!hsmb_readdir(dir->smb, name, nameSize, &isDir)) return false;
		if (info) {
			memset(info, 0, sizeof(*info));
			char full[768];
			snprintf(full, sizeof(full), "%s/%s", dir->path, name);
			Host_Stat(full, info);
		}
		return true;
	}
#endif
	struct dirent* e = readdir(dir->d);
	if (!e) return false;
	snprintf(name, nameSize, "%s", e->d_name);
	if (info) {
		memset(info, 0, sizeof(*info));
		char full[768];
		snprintf(full, sizeof(full), "%s/%s", dir->path, e->d_name);
		Host_Stat(full, info);
	}
	return true;
}

bool Host_ReadDirType(HostDir* dir, char* name, size_t nameSize, bool* isDir) {
	if (!dir) return false;
#ifdef THESEUS_HAVE_SMB
	if (dir->smb) {
		int d = 0;
		if (!hsmb_readdir(dir->smb, name, nameSize, &d)) return false;
		*isDir = d != 0;
		return true;
	}
#endif
	struct dirent* e;
	while ((e = readdir(dir->d)) != NULL) {
		if (e->d_type == DT_DIR)      *isDir = true;
		else if (e->d_type == DT_REG) *isDir = false;
		else {
			// Symlinks and anything readdir won't commit to still need a look.
			char full[768];
			snprintf(full, sizeof(full), "%s/%s", dir->path, e->d_name);
			struct stat st;
			if (stat(full, &st) != 0) continue;
			*isDir = S_ISDIR(st.st_mode) != 0;
		}
		snprintf(name, nameSize, "%s", e->d_name);
		return true;
	}
	return false;
}

void Host_CloseDir(HostDir* dir) {
	if (!dir) return;
#ifdef THESEUS_HAVE_SMB
	if (dir->smb) { hsmb_closedir(dir->smb); free(dir); return; }
#endif
	closedir(dir->d);
	free(dir);
}

bool Host_MemoryStatus(uint64_t* totalBytes, uint64_t* availBytes) {
	uint64_t total = 0, avail = 0;
#ifdef __APPLE__
	int mib[2] = { CTL_HW, HW_MEMSIZE };
	size_t len = sizeof(total);
	sysctl(mib, 2, &total, &len, NULL, 0);
	mach_msg_type_number_t count = HOST_VM_INFO_COUNT;
	vm_statistics_data_t vmstat;
	if (host_statistics(mach_host_self(), HOST_VM_INFO, (host_info_t)&vmstat, &count) == KERN_SUCCESS)
		avail = (uint64_t)vmstat.free_count * vm_page_size;
#elif defined(__ORBIS__)
	// No sysinfo() on the PS4 kernel (it left avail at 0, so every
	// "is there room for this file" check failed). The heap comes out of
	// flexible memory, so report what is free there. OpenOrbis declares the
	// call taking size_t; the real one takes size_t*.
	{
		size_t flex = 0;
		((int32_t (*)(size_t*))sceKernelAvailableFlexibleMemorySize)(&flex);
		avail = (uint64_t)flex;
		total = 5ull << 30;   // nominal; nothing uses it beyond "nonzero"
	}
#elif defined(__XSDK__)
	// The title's share of the console's 512 MB, as the kernel counts it.
	{
		MM_QUERY_STATISTICS_RESULT st;
		memset(&st, 0, sizeof st);
		st.size = sizeof st;
		if (MmQueryStatistics(&st) == 0) {
			total = (uint64_t)st.total_physical_pages * 4096u;
			avail = (uint64_t)st.title.available_pages * 4096u;
		}
	}
#else
	struct sysinfo si;
	if (sysinfo(&si) == 0) {
		total = (uint64_t)si.totalram * si.mem_unit;
		avail = (uint64_t)si.freeram * si.mem_unit;
	}
#endif
	if (totalBytes) *totalBytes = total;
	if (availBytes) *availBytes = avail;
	return total != 0;
}

// First non-loopback IPv4 interface.
uint32_t Host_LocalIPv4(uint32_t* netmask) {
	uint32_t addr = 0, mask = 0;
	struct ifaddrs* ifa = NULL;
	if (getifaddrs(&ifa) == 0) {
		for (struct ifaddrs* cur = ifa; cur; cur = cur->ifa_next) {
			if (!cur->ifa_addr || cur->ifa_addr->sa_family != AF_INET) continue;
			uint32_t a = ((struct sockaddr_in*)cur->ifa_addr)->sin_addr.s_addr;
			if ((a & 0xFF) == 127) continue;
			addr = a;
			mask = cur->ifa_netmask ? ((struct sockaddr_in*)cur->ifa_netmask)->sin_addr.s_addr : 0;
			break;
		}
		freeifaddrs(ifa);
	}
	if (netmask) *netmask = mask;
	return addr;
}

// ---- Shared memory for a hosted game's frames (xbox_host.cpp) ----
#include <sys/mman.h>
#include <fcntl.h>
#include <unistd.h>

void* Host_ShmCreate(size_t bytes, char* pathOut, size_t pathSize)
{
	struct stat st;
	const char* dir = (stat("/dev/shm", &st) == 0 && S_ISDIR(st.st_mode)) ? "/dev/shm" : "/tmp";
	snprintf(pathOut, pathSize, "%s/theseus-xbhost-%d", dir, (int)getpid());
	int fd = open(pathOut, O_RDWR | O_CREAT | O_TRUNC, 0600);
	if (fd < 0) return NULL;
	if (ftruncate(fd, (off_t)bytes) != 0) { close(fd); unlink(pathOut); return NULL; }
	void* p = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	close(fd);
	if (p == MAP_FAILED) { unlink(pathOut); return NULL; }
	return p;
}

void Host_ShmFree(void* p, size_t bytes, const char* path)
{
	if (p) munmap(p, bytes);
	if (path && *path) unlink(path);
}

#ifdef __ORBIS__
#include <pthread.h>
namespace {
struct OrbisTlsDtor {
	void (*fn)(void*);
	void* obj;
	OrbisTlsDtor* next;
};
static pthread_key_t s_orbisTlsKey;
static pthread_once_t s_orbisTlsOnce = PTHREAD_ONCE_INIT;
static void OrbisTlsRunDtors(void* head) {
	OrbisTlsDtor* n = (OrbisTlsDtor*)head;
	while (n) {
		OrbisTlsDtor* next = n->next;
		if (n->fn) n->fn(n->obj);
		free(n);
		n = next;
	}
}
static void OrbisTlsInitKey(void) {
	pthread_key_create(&s_orbisTlsKey, OrbisTlsRunDtors);
}
}
extern "C" __attribute__((weak))
int __cxa_thread_atexit_impl(void (*dtor)(void*), void* obj, void* dso_symbol) {
	(void)dso_symbol;
	pthread_once(&s_orbisTlsOnce, OrbisTlsInitKey);
	OrbisTlsDtor* node = (OrbisTlsDtor*)malloc(sizeof(*node));
	if (!node) return -1;
	node->fn = dtor;
	node->obj = obj;
	node->next = (OrbisTlsDtor*)pthread_getspecific(s_orbisTlsKey);
	pthread_setspecific(s_orbisTlsKey, node);
	return 0;
}
#endif
