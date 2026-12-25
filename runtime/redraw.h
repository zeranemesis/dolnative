/* Images added between two steps, drawn by the game itself (redraw.c). An engine's file (games/) calls redraw_mark when the
   game begins to draw its step, then redraw_step once the step's image is drawn and copied to be shown. */
#pragma once
#include "ppc.h"

extern int ppc_redrawing; /* an image is being added: what the game plays or advances while it draws is skipped */
int redraw_wanted(void);
void redraw_mark(void);
/* shown: the retrace the last step's image was shown at; fields: how many this step lasts; rest: the ticks the game still
   needs before that is over; draw: places what moves at `at` (0 the last step, 1 this one) in the game's memory, then
   draws and copies a whole image */
void redraw_step(PPCContext* c, uint32_t shown, int fields, double rest, void (*draw)(PPCContext* c, float at));
/* the same for a game paced by the clock: when the last step's image was shown, and when this one's is to be, in ticks */
void redraw_step_at(PPCContext* c, long long t0, long long t1, double rest, void (*draw)(PPCContext* c, float at));

float redraw_f(const uint8_t* p);
int redraw_goes(const uint8_t* z, const uint8_t* a, const uint8_t* b, int n, float lim, float turn);
void redraw_place(uint32_t to, const uint8_t* a, const uint8_t* b, int n, float turn, float at);
void redraw_move(uint32_t to, const uint8_t* z, const uint8_t* a, const uint8_t* b, int n, float lim, float turn, float at);
void redraw_color(uint32_t to, const uint8_t* a, const uint8_t* b, int n, float at);
void redraw_mtx(uint32_t to, const uint8_t* a, const uint8_t* b, float at);

/* What moves, kept at each step (after redraw_mark), named by its address, then all placed at once before an image is added;
   or noted as the game draws it, under a key of the caller's (its highest bit set), and put as it is drawn again (1: moved).
   tag: what lives there (its model, its age...): another one than at the last step, and it is not placed. lim: how far it
   may go in a step whatever its speed was before (its place, for a matrix) */
enum { REDRAW_F32, REDRAW_MTX, REDRAW_BLEND, REDRAW_ANGLE, REDRAW_U8, REDRAW_DEG, REDRAW_RAD, REDRAW_BOTH };
/* BLEND: matrices mixed from others; ANGLE: 65536 a turn; DEG, RAD: floats that turn; BOTH: the bits set at both steps */
void redraw_keep(uint32_t at, uint32_t tag, int kind, int n, float lim);
void redraw_place_kept(float at);
void redraw_note(uint64_t key, uint32_t tag, int kind, const void* at, int n, float lim);
int redraw_put(uint64_t key, void* to);
void redraw_forget(void); /* another scene: the same addresses hold other things */

/* A key for what is placed as it is drawn: the thing's address, the call (redraw_nth: how many times a was drawn from b in
   this image, 0 first), which of its fields */
uint32_t redraw_nth(uint32_t a, uint32_t b);
uint64_t redraw_key(uint32_t a, uint32_t from, uint32_t nth, uint32_t what);
/* notes it, or puts it in an image added (1: moved) */
int redraw_either(uint64_t key, uint32_t tag, int kind, void* at, int n, float lim);
int redraw_field(uint32_t a, uint32_t call, uint32_t what, uint32_t tag, int kind, uint32_t at, int n, float lim);
void redraw_arguments(PPCContext* c, uint64_t key, uint32_t tag, int first, int n, float lim); /* f[first]... */
