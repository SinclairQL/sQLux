/* sQLux Sound */
#ifndef _QL_sound_
#define _QL_sound_

#include <stdbool.h>

/* Peak with SOUND = 10 of each source: the beeper (of any of the two IPC)
 * and the PSG (its three channels together) */
#define SOUND_PEAK 8192

extern volatile bool soundOn;

/* SOUND = speaker[,PSG], each from 0 to 10; with only one, it is for both */
void soundVolumes(const char *option, int *speaker, int *psg);
void initSound(const char *option);
void BeepSound(unsigned char*);
void KillSound(void);
void closeSound();
#endif
