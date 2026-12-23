/* Project Kida: achievements reported to RecompLauncher. LGPL-2.1-or-later. Original author code.
 * Every call does nothing unless RecompLauncher started the game (RL_SESSION). at_recomplauncher.c. */
#ifndef AT_RECOMPLAUNCHER_H
#define AT_RECOMPLAUNCHER_H
void at_rl_start(void);                          /* once, before the others */
void at_rl_frame(void);                          /* every VBlank: the frame number messages carry */
void at_rl_event(const char *id, int earlier);   /* earned just now, or already had (a save, an earlier session) */
void at_rl_save_loaded(void);
void at_rl_casual(const char *reason);           /* later unlocks can't be Ranked */
int  at_rl_quiet(void);                          /* RecompLauncher shows the pop-ups */
#endif
