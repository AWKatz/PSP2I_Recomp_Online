/* The game's debug printf, to game_log.txt. See gamelog.c. */
#ifndef PSP2I_GAMELOG_H
#define PSP2I_GAMELOG_H

/* The diagnostic hooks and game_log.txt (the fixes included). */
void gamelog_init(const char *exe_dir);
/* Only the hooks that carry fixes (kept packets, skipped pure virtual calls, parked hang
 * loops), with no log: for builds where the log is off. */
void gamelog_fixes_init(void);
/* A line of our own in game_log.txt (and online_log.txt). */
void gamelog_note(const char *fmt, ...);

#endif
