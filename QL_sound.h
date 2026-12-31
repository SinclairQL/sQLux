/* sQLux Sound */
#ifndef _QL_sound_
#define _QL_sound_

#include <stdbool.h>

/* Peak with SOUND = 10 of each source: the beeper (of any of the two IPC)
 * and the PSG (its three channels together) */
#define SOUND_PEAK 8192

extern volatile bool soundOn;

void initSound(int volume);
void BeepSound(unsigned char*);
void KillSound(void);
void closeSound();
#endif
