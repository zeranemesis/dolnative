#pragma once
/* the layout of Windows x64's own: the engine jumps back with its longjmp */
typedef struct __declspec(align(16)) { unsigned long long Part[2]; } _JBTYPE;
typedef _JBTYPE jmp_buf[16];
typedef struct { unsigned long long Frame; } _JUMP_BUFFER; /* its first field, all that ppc.h touches */
/* its second argument is that frame, for an unwinding ppc.h never asks for (PPC_SETJMP_TAKEN) */
__attribute__((returns_twice)) int doln_setjmp(jmp_buf, void* frame);
#define setjmp(buffer) doln_setjmp(buffer, 0)
