/* The few calls to Windows that the engine makes, answered by Linux (windows.h, next to this file). */
#include "windows.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/userfaultfd.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>

/* ---- time */
static LONGLONG nanoseconds(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000000ll + t.tv_nsec;
}
BOOL QueryPerformanceCounter(LARGE_INTEGER* t) { t->QuadPart = nanoseconds(); return TRUE; }
BOOL QueryPerformanceFrequency(LARGE_INTEGER* t) { t->QuadPart = 1000000000; return TRUE; }
ULONGLONG GetTickCount64(void) { return (ULONGLONG)nanoseconds() / 1000000; }
void Sleep(DWORD ms) {
    if (!ms) { sched_yield(); return; }
    struct timespec t = {ms / 1000, ms % 1000 * 1000000l};
    while (nanosleep(&t, &t) && errno == EINTR) {}
}
BOOL SwitchToThread(void) { return !sched_yield(); }
DWORD GetCurrentThreadId(void) {
    static _Thread_local DWORD id;
    if (!id) id = (DWORD)syscall(SYS_gettid);
    return id;
}
void ExitProcess(unsigned code) { fflush(NULL); _exit((int)code); }

/* ---- events and timers: files, that poll() waits for together. A handle is the file's number plus one */
static HANDLE handle(int fd) { return fd < 0 ? NULL : (HANDLE)(intptr_t)(fd + 1); }
static int file(HANDLE h) { return (int)(intptr_t)h - 1; }
HANDLE CreateEventW(void* security, BOOL manual, BOOL set, const wchar_t* name) {
    (void)security;
    if (manual || name) return NULL;
    return handle(eventfd(set != 0, EFD_NONBLOCK | EFD_CLOEXEC));
}
HANDLE OpenEventA(DWORD access, BOOL inherit, const char* name) { (void)access, (void)inherit, (void)name; return NULL; }
BOOL SetEvent(HANDLE h) { uint64_t one = 1; return write(file(h), &one, sizeof one) == sizeof one; }
BOOL ResetEvent(HANDLE h) { uint64_t n; (void)!read(file(h), &n, sizeof n); return TRUE; }
HANDLE CreateWaitableTimerExW(void* security, const wchar_t* name, DWORD flags, DWORD access) {
    (void)security, (void)name, (void)flags, (void)access;
    return handle(timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC));
}
BOOL SetWaitableTimer(HANDLE h, const LARGE_INTEGER* due, LONG period, void* done, void* arg, BOOL resume) {
    (void)done, (void)arg, (void)resume;
    if (due->QuadPart >= 0 || period) return FALSE; /* from now on, once: all that is used */
    LONGLONG ns = -due->QuadPart * 100;
    struct itimerspec t = {{0, 0}, {ns / 1000000000, ns % 1000000000}};
    return !timerfd_settime(file(h), 0, &t, NULL);
}
DWORD WaitForMultipleObjects(DWORD n, const HANDLE* h, BOOL all, DWORD ms) {
    struct pollfd p[8];
    if (all || n > 8) return WAIT_FAILED;
    for (DWORD i = 0; i < n; i++) p[i] = (struct pollfd){file(h[i]), POLLIN, 0};
    LONGLONG end = nanoseconds() + ms * 1000000ll;
    for (;;) {
        int left = ms == INFINITE ? -1 : (int)((end - nanoseconds() + 999999) / 1000000);
        int r = poll(p, n, ms != INFINITE && left < 0 ? 0 : left);
        if (r < 0 && errno != EINTR) return WAIT_FAILED;
        for (DWORD i = 0; r > 0 && i < n; i++) {
            uint64_t count;
            if (p[i].revents && read(p[i].fd, &count, sizeof count) == sizeof count) return WAIT_OBJECT_0 + i;
            if (p[i].revents & (POLLERR | POLLNVAL)) return WAIT_FAILED;
        }
        if (ms != INFINITE && nanoseconds() >= end) return WAIT_TIMEOUT;
    }
}
DWORD WaitForSingleObject(HANDLE h, DWORD ms) { return WaitForMultipleObjects(1, &h, FALSE, ms); }
BOOL CloseHandle(HANDLE h) { return !h || !close(file(h)); }

/* ---- threads */
typedef struct { LPTHREAD_START_ROUTINE run; void* arg; } Start;
static void* thread_start(void* p) {
    Start s = *(Start*)p;
    free(p);
    return (void*)(uintptr_t)s.run(s.arg);
}
HANDLE CreateThread(void* security, size_t stack, LPTHREAD_START_ROUTINE run, void* arg, DWORD flags, DWORD* id) {
    (void)security, (void)stack, (void)flags;
    Start* s = malloc(sizeof *s);
    *s = (Start){run, arg};
    pthread_t t;
    if (pthread_create(&t, NULL, thread_start, s)) free(s);
    else pthread_detach(t);
    if (id) *id = 0;
    return NULL;
}
_Static_assert(sizeof(pthread_mutex_t) <= sizeof(CRITICAL_SECTION), "room for a mutex");
static pthread_mutex_t* mutex(CRITICAL_SECTION* s) { return (pthread_mutex_t*)(void*)s->mutex; }
void InitializeCriticalSection(CRITICAL_SECTION* s) {
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(mutex(s), &a);
    pthread_mutexattr_destroy(&a);
}
void EnterCriticalSection(CRITICAL_SECTION* s) { pthread_mutex_lock(mutex(s)); }
BOOL TryEnterCriticalSection(CRITICAL_SECTION* s) { return !pthread_mutex_trylock(mutex(s)); }
void LeaveCriticalSection(CRITICAL_SECTION* s) { pthread_mutex_unlock(mutex(s)); }
void DeleteCriticalSection(CRITICAL_SECTION* s) { pthread_mutex_destroy(mutex(s)); }

/* ---- fibers: a stack each, and what a C function finds again after a call (System V ABI: rbx, rbp, r12 to r15, the
   rounding of mxcsr and of the x87) */
typedef struct { void* sp; void* stack; size_t size; LPFIBER_START_ROUTINE run; void* arg; } Fiber;
static _Thread_local Fiber* fiber_now;
#define FIBER_STACK ((size_t)8 << 20) /* as a program's own: the graphics driver runs on it. Only what is used takes memory */

void fiber_switch(void** from, void* to); /* leaves the running stack in *from */
__asm__(".text\n.p2align 4\n.type fiber_switch,@function\nfiber_switch:\n"
        "  pushq %rbp\n  pushq %rbx\n  pushq %r12\n  pushq %r13\n  pushq %r14\n  pushq %r15\n"
        "  subq $8, %rsp\n  stmxcsr (%rsp)\n  fnstcw 4(%rsp)\n"
        "  movq %rsp, (%rdi)\n  movq %rsi, %rsp\n"
        "  ldmxcsr (%rsp)\n  fldcw 4(%rsp)\n  addq $8, %rsp\n"
        "  popq %r15\n  popq %r14\n  popq %r13\n  popq %r12\n  popq %rbx\n  popq %rbp\n  ret\n"
        ".size fiber_switch,.-fiber_switch\n"
        /* where a new fiber begins, the stack aligned: nobody called it, for whoever walks the stack */
        ".type fiber_enter,@function\nfiber_enter:\n  .cfi_startproc\n  .cfi_undefined rip\n"
        "  xorl %ebp, %ebp\n  call fiber_begin\n  ud2\n  .cfi_endproc\n.size fiber_enter,.-fiber_enter\n");
extern void fiber_enter(void);
__attribute__((used, noinline)) void fiber_begin(void) {
    fiber_now->run(fiber_now->arg);
    _exit(0); /* as on Windows: the thread ends with its fiber. The engine never lets one come back */
}
void* ConvertThreadToFiber(void* arg) {
    Fiber* f = calloc(1, sizeof *f);
    f->arg = arg;
    return fiber_now = f;
}
void* CreateFiber(size_t stack, LPFIBER_START_ROUTINE run, void* arg) {
    size_t size = stack > FIBER_STACK ? stack : FIBER_STACK;
    char* p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_STACK, -1, 0);
    if (p == MAP_FAILED) return NULL;
    mprotect(p, 4096, PROT_NONE); /* going past the end stops there, and says so */
    Fiber* f = calloc(1, sizeof *f);
    uint64_t* sp = (uint64_t*)(p + size) - 2;
    *--sp = (uint64_t)(uintptr_t)fiber_enter; /* where the first switch returns: the stack is then a multiple of 16 */
    for (int i = 0; i < 6; i++) *--sp = 0;
    *--sp = 0x1F80 | 0x37Full << 32; /* mxcsr and the x87's word, as a new thread has them */
    *f = (Fiber){sp, p, size, run, arg};
    return f;
}
/* never inlined: the thread's own variable is read again on the other side */
__attribute__((noinline)) void SwitchToFiber(void* fiber) {
    Fiber* from = fiber_now;
    if (from == fiber) return;
    fiber_now = fiber;
    fiber_switch(&from->sp, ((Fiber*)fiber)->sp);
}
void DeleteFiber(void* fiber) {
    Fiber* f = fiber;
    if (f->stack) munmap(f->stack, f->size);
    free(f);
}
__attribute__((noinline)) void* GetCurrentFiber(void) { return fiber_now; }
__attribute__((noinline)) BOOL IsThreadAFiber(void) { return fiber_now != NULL; }

/* ---- memory, and which of its pages were written */
#define PAGE 4096u
void* VirtualAlloc(void* at, size_t size, DWORD how, DWORD protection) {
    (void)at, (void)how, (void)protection;
    void* p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    return p == MAP_FAILED ? NULL : p;
}

/* Linux 6.7 and later keep the list by themselves (the headers of the build may be older: what is asked is written here) */
#ifndef UFFD_FEATURE_WP_ASYNC
#define UFFD_FEATURE_WP_ASYNC (1 << 15)
#endif
#ifndef UFFD_USER_MODE_ONLY
#define UFFD_USER_MODE_ONLY 1
#endif
struct scan { uint64_t size, flags, start, end, walk_end, vec, vec_len, max_pages, inverted, all, any, give; };
struct region { uint64_t start, end, what; };
#define SCAN _IOWR('f', 16, struct scan)
enum { SCAN_PROTECT = 1, SCAN_CHECK = 2, WRITTEN = 2 };
static int pagemap = -1;

static int kernel_watch(char* base, size_t size) {
    int u = (int)syscall(SYS_userfaultfd, O_CLOEXEC | O_NONBLOCK | UFFD_USER_MODE_ONLY);
    if (u < 0) return 0;
    struct uffdio_api api = {.api = UFFD_API, .features = UFFD_FEATURE_WP_ASYNC};
    struct uffdio_register r = {.range = {(uintptr_t)base, size}, .mode = UFFDIO_REGISTER_MODE_WP};
    struct uffdio_writeprotect w = {.range = {(uintptr_t)base, size}, .mode = UFFDIO_WRITEPROTECT_MODE_WP};
    if (ioctl(u, UFFDIO_API, &api) || ioctl(u, UFFDIO_REGISTER, &r) || ioctl(u, UFFDIO_WRITEPROTECT, &w)) { close(u); return 0; }
    int p = open("/proc/self/pagemap", O_RDONLY | O_CLOEXEC);
    struct region one;
    struct scan s = {.size = sizeof s, .flags = SCAN_CHECK, .start = (uintptr_t)base, .end = (uintptr_t)base + size,
                     .vec = (uintptr_t)&one, .vec_len = 1, .all = WRITTEN, .give = WRITTEN};
    if (p < 0 || ioctl(p, SCAN, &s) < 0) { close(u); if (p >= 0) close(p); return 0; }
    pagemap = p; /* u stays open: the watch ends with it */
    return 1;
}

/* Before: the memory is made read-only, and a write into it, a fault that marks the page and lets it pass */
static char* watched;
static size_t watched_size;
static volatile uint8_t* wrote;
static struct sigaction faults_before;
static int allow(char* at) {
    if (!watched || at < watched || at >= watched + watched_size) return 0;
    size_t page = (size_t)(at - watched) / PAGE;
    wrote[page] = 1;
    return !mprotect(watched + page * PAGE, PAGE, PROT_READ | PROT_WRITE);
}
static void on_fault(int sig, siginfo_t* i, void* context) {
    int kept = errno;
    /* 2: a write (the processor's error code) */
    if (((ucontext_t*)context)->uc_mcontext.gregs[REG_ERR] & 2 && allow(i->si_addr)) { errno = kept; return; }
    errno = kept;
    if (faults_before.sa_flags & SA_SIGINFO) faults_before.sa_sigaction(sig, i, context);
    else signal(sig, SIG_DFL); /* it faults again, and stops there */
}
void host_about_to_write(void* at, size_t size) {
    if (!wrote || !size) return;
    for (char *p = (char*)((uintptr_t)at & ~(uintptr_t)(PAGE - 1)), *end = (char*)at + size; p < end; p += PAGE) allow(p);
}

DWORD GetWriteWatch(DWORD flags, void* base, size_t size, void** at, ULONG_PTR* count, DWORD* page) {
    size_t most = *count, n = 0;
    *page = PAGE;
    if (flags != WRITE_WATCH_FLAG_RESET) return 1;
    if (!watched) { /* the first time: all of it was written */
        const char* faults = getenv("DOLN_WATCH_FAULTS"); /* tests: as on an older Linux */
        if (!(faults && *faults == '1') && kernel_watch(base, size)) watched = base;
        else {
            wrote = calloc(size / PAGE, 1);
            if (!wrote) return 1;
            struct sigaction a = {.sa_sigaction = on_fault, .sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER};
            sigaction(SIGSEGV, &a, &faults_before);
            watched_size = size, watched = base;
            if (mprotect(base, size, PROT_READ)) return 1;
        }
        for (; n < size / PAGE && n < most; n++) at[n] = (char*)base + n * PAGE;
        *count = n;
        return 0;
    }
    if (pagemap >= 0) {
        static struct region found[4096];
        struct scan s = {.size = sizeof s, .flags = SCAN_CHECK | SCAN_PROTECT, .start = (uintptr_t)base, .end = (uintptr_t)base + size,
                         .vec = (uintptr_t)found, .vec_len = 4096, .all = WRITTEN, .give = WRITTEN};
        while (s.start < s.end) {
            long got = ioctl(pagemap, SCAN, &s);
            if (got < 0) { if (errno == EINTR) continue; return 1; }
            for (long i = 0; i < got; i++)
                for (uint64_t a = found[i].start; a < found[i].end; a += PAGE) { if (n == most) return 1; at[n++] = (void*)(uintptr_t)a; }
            s.start = s.walk_end;
        }
    } else {
        for (size_t p = 0; p < size / PAGE; p++) {
            if (!wrote[p]) continue;
            size_t from = p;
            for (; p < size / PAGE && wrote[p]; p++) { if (n == most) return 1; at[n++] = (char*)base + p * PAGE; wrote[p] = 0; }
            if (mprotect((char*)base + from * PAGE, (p - from) * PAGE, PROT_READ)) return 1; /* neighbours in one call */
        }
    }
    *count = n;
    return 0;
}

/* ---- files */
DWORD GetModuleFileNameA(HMODULE module, char* path, DWORD size) {
    (void)module;
    ssize_t n = readlink("/proc/self/exe", path, size - 1);
    if (n < 0) return 0;
    path[n] = 0;
    return (DWORD)n;
}
BOOL CreateDirectoryA(const char* path, void* security) { (void)security; return !mkdir(path, 0777); }
DWORD GetFileAttributesA(const char* path) { struct stat s; return stat(path, &s) ? INVALID_FILE_ATTRIBUTES : 0; }

/* ---- texts: UTF-8 on Linux, whatever the locale says */
static wchar_t* widen(const char* s) {
    wchar_t *w = malloc((strlen(s) + 1) * sizeof *w), *o = w;
    for (const unsigned char* p = (const unsigned char*)s; *p;) {
        unsigned c = *p++;
        int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (more) for (c &= 0x3F >> more; more-- && (*p & 0xC0) == 0x80;) c = c << 6 | (*p++ & 0x3F);
        *o++ = (wchar_t)c;
    }
    *o = 0;
    return w;
}
static char* narrow(const wchar_t* w) {
    char *s = malloc(wcslen(w) * 4 + 1), *o = s;
    for (; *w; w++) {
        unsigned c = (unsigned)*w;
        if (c < 0x80) *o++ = (char)c;
        else if (c < 0x800) *o++ = (char)(0xC0 | c >> 6), *o++ = (char)(0x80 | (c & 0x3F));
        else if (c < 0x10000) *o++ = (char)(0xE0 | c >> 12), *o++ = (char)(0x80 | (c >> 6 & 0x3F)), *o++ = (char)(0x80 | (c & 0x3F));
        else *o++ = (char)(0xF0 | c >> 18), *o++ = (char)(0x80 | (c >> 12 & 0x3F)), *o++ = (char)(0x80 | (c >> 6 & 0x3F)), *o++ = (char)(0x80 | (c & 0x3F));
    }
    *o = 0;
    return s;
}
const wchar_t* _wgetenv(const wchar_t* name) {
    char* n = narrow(name);
    const char* v = getenv(n);
    free(n);
    return v ? widen(v) : NULL; /* asked for a few times in all: never freed */
}
FILE* _wfopen(const wchar_t* path, const wchar_t* mode) {
    char *p = narrow(path), *m = narrow(mode);
    FILE* f = fopen(p, m);
    free(p), free(m);
    return f;
}
BOOL GetFileAttributesExW(const wchar_t* path, int level, WIN32_FILE_ATTRIBUTE_DATA* a) {
    (void)level;
    char* p = narrow(path);
    struct stat s;
    int ok = !stat(p, &s) && S_ISREG(s.st_mode);
    free(p);
    if (ok) *a = (WIN32_FILE_ATTRIBUTE_DATA){(DWORD)((uint64_t)s.st_size >> 32), (DWORD)s.st_size};
    return ok;
}
int MultiByteToWideChar(unsigned page, DWORD flags, const char* s, int size, wchar_t* to, int room) {
    (void)page, (void)flags;
    if (size != -1) return 0;
    wchar_t* w = widen(s);
    int n = (int)wcslen(w) + 1;
    if (to && n <= room) wmemcpy(to, w, (size_t)n);
    free(w);
    return to && n > room ? 0 : n;
}

/* The language of the system, by its primary number for Windows; English when it says nothing. */
unsigned short GetUserDefaultUILanguage(void) {
    static const struct { char name[3]; unsigned short id; } all[] = {{"fr", 0x40C}, {"es", 0xC0A}, {"de", 0x407}, {"it", 0x410}, {"ja", 0x411}, {"nl", 0x413}, {"pt", 0x416}};
    static const char* const said[] = {"LANGUAGE", "LC_ALL", "LC_MESSAGES", "LANG"};
    const char* v = NULL;
    for (int i = 0; i < 4 && !(v && *v); i++) v = getenv(said[i]);
    for (unsigned i = 0; v && i < sizeof all / sizeof *all; i++) if (!strncmp(v, all[i].name, 2)) return all[i].id;
    return 0x409;
}
