/* The few calls to Windows that the engine makes, for Linux: windows.c answers them. Only what is used is there. */
#pragma once
#define _WINDOWS_
#include <stdint.h>
#include <string.h>
#include "crt.h"
#ifdef __cplusplus
extern "C" {
#endif
#define WINAPI
#define MAX_PATH 4096
#define TRUE 1
#define FALSE 0
#define INFINITE 0xFFFFFFFFu
#define WAIT_OBJECT_0 0u
#define WAIT_TIMEOUT 258u
#define WAIT_FAILED 0xFFFFFFFFu
#define INVALID_FILE_ATTRIBUTES 0xFFFFFFFFu
#define MEM_COMMIT 0x1000u
#define MEM_RESERVE 0x2000u
#define MEM_WRITE_WATCH 0x200000u
#define PAGE_READWRITE 4u
#define WRITE_WATCH_FLAG_RESET 1u
#define SYNCHRONIZE 0x100000u
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 2u
#define TIMER_ALL_ACCESS 0x1F0003u
typedef int BOOL, LONG;
typedef unsigned DWORD, ULONG;
typedef uintptr_t ULONG_PTR, DWORD64;
typedef long long LONGLONG;
typedef unsigned long long ULONGLONG;
typedef void *HANDLE, *HMODULE, *LPVOID, *PVOID;
typedef union { struct { DWORD LowPart; LONG HighPart; }; LONGLONG QuadPart; } LARGE_INTEGER;
typedef DWORD (*LPTHREAD_START_ROUTINE)(void*);

BOOL QueryPerformanceCounter(LARGE_INTEGER* t);
BOOL QueryPerformanceFrequency(LARGE_INTEGER* t);
ULONGLONG GetTickCount64(void);
void Sleep(DWORD ms);
BOOL SwitchToThread(void);
DWORD GetCurrentThreadId(void);
void ExitProcess(unsigned code) __attribute__((noreturn));

/* one auto-reset event or timer at a time, as the engine uses them */
HANDLE CreateEventW(void* security, BOOL manual, BOOL set, const wchar_t* name);
HANDLE OpenEventA(DWORD access, BOOL inherit, const char* name);
BOOL SetEvent(HANDLE h);
BOOL ResetEvent(HANDLE h);
HANDLE CreateWaitableTimerExW(void* security, const wchar_t* name, DWORD flags, DWORD access);
BOOL SetWaitableTimer(HANDLE h, const LARGE_INTEGER* due, LONG period, void* done, void* arg, BOOL resume);
DWORD WaitForSingleObject(HANDLE h, DWORD ms);
DWORD WaitForMultipleObjects(DWORD n, const HANDLE* h, BOOL all, DWORD ms);
BOOL CloseHandle(HANDLE h);
/* the thread runs by itself: nothing to close */
HANDLE CreateThread(void* security, size_t stack, LPTHREAD_START_ROUTINE run, void* arg, DWORD flags, DWORD* id);

typedef struct { char mutex[64]; } __attribute__((aligned(16))) CRITICAL_SECTION;
void InitializeCriticalSection(CRITICAL_SECTION* s);
void EnterCriticalSection(CRITICAL_SECTION* s);
BOOL TryEnterCriticalSection(CRITICAL_SECTION* s);
void LeaveCriticalSection(CRITICAL_SECTION* s);
void DeleteCriticalSection(CRITICAL_SECTION* s);

#define YieldProcessor() __builtin_ia32_pause()
#define InterlockedCompareExchange(p, v, old) __sync_val_compare_and_swap(p, old, v)
#define InterlockedExchange(p, v) __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST)
#define InterlockedIncrement(p) __atomic_add_fetch(p, 1, __ATOMIC_SEQ_CST)
#define InterlockedDecrement(p) __atomic_sub_fetch(p, 1, __ATOMIC_SEQ_CST)

typedef void (*LPFIBER_START_ROUTINE)(void*);
void* ConvertThreadToFiber(void* arg);
void* CreateFiber(size_t stack, LPFIBER_START_ROUTINE run, void* arg);
void SwitchToFiber(void* fiber);
void DeleteFiber(void* fiber);
void* GetCurrentFiber(void);
BOOL IsThreadAFiber(void);

void* VirtualAlloc(void* at, size_t size, DWORD how, DWORD protection);
/* one watched memory at a time, asked for and taken back whole */
DWORD GetWriteWatch(DWORD flags, void* base, size_t size, void** at, ULONG_PTR* count, DWORD* page);

/* `module`: always the program itself. The path has the separators of Linux */
DWORD GetModuleFileNameA(HMODULE module, char* path, DWORD size);
BOOL CreateDirectoryA(const char* path, void* security);
DWORD GetFileAttributesA(const char* path);
typedef struct { DWORD nFileSizeHigh, nFileSizeLow; } WIN32_FILE_ATTRIBUTE_DATA;
#define GetFileExInfoStandard 0
BOOL GetFileAttributesExW(const wchar_t* path, int level, WIN32_FILE_ATTRIBUTE_DATA* a);
#define CP_UTF8 65001u
unsigned short GetUserDefaultUILanguage(void);
/* a whole text, its end included (`size` -1) */
int MultiByteToWideChar(unsigned page, DWORD flags, const char* s, int size, wchar_t* to, int room);
#ifdef __cplusplus
}
#endif
