/* No-op curses for Android builds of dump1090: interactive mode is never used by the app. */
#pragma once
typedef struct { int dummy; } WINDOW;
typedef unsigned int chtype;
static WINDOW _stub_win;
#define stdscr (&_stub_win)
static inline WINDOW *initscr(void) { return stdscr; }
static inline int endwin(void) { return 0; }
static inline int refresh(void) { return 0; }
static inline int clear(void) { return 0; }
static inline int move(int y, int x) { (void)y; (void)x; return 0; }
static inline int mvaddch(int y, int x, chtype c) { (void)y; (void)x; (void)c; return 0; }
static inline int mvhline(int y, int x, chtype c, int n) { (void)y; (void)x; (void)c; (void)n; return 0; }
static inline int getmaxy(WINDOW *w) { (void)w; return 24; }
#define mvprintw(y, x, ...) ((void)(y), (void)(x), 0)
#define ACS_HLINE '-'
static inline int clrtobot(void) { return 0; }
