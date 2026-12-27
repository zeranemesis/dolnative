/* What the C library of Windows has and that of Linux has not, or under another name. Included before every file
   (CMakeLists.txt). The rest of Windows is in windows.h, next to this one. */
#pragma once
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <wchar.h>
#define _fseeki64 fseeko
#define _ftelli64 ftello
#define _strnicmp strncasecmp
#define _stricmp strcasecmp
#define _putenv putenv
#define _wcsdup wcsdup
#define _wcsicmp wcscasecmp
#define _wtoi(s) ((int)wcstol(s, NULL, 10))
#define _wtof(s) wcstod(s, NULL)
#ifndef __cplusplus
#define canonicalize gx_canonicalize /* gx_bridge.c has its own, that of <math.h> is not used */
#endif
#ifdef __cplusplus
extern "C" {
#endif
/* the text stays valid until the end of the program */
const wchar_t* _wgetenv(const wchar_t* name);
FILE* _wfopen(const wchar_t* path, const wchar_t* mode);
/* Linux cannot write into watched memory (GetWriteWatch) by itself on the systems where it is watched through faults: to
   be called before a read of a file into the game's memory */
void host_about_to_write(void* at, size_t size);
#ifdef __cplusplus
}
/* of a std::filesystem::path, whose own characters are not wide here */
inline FILE* _wfopen(const char* path, const wchar_t* mode) { return fopen(path, *mode == L'w' ? "wb" : *mode == L'a' ? "ab" : "rb"); }
#endif
