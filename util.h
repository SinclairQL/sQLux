/* UQLX : some usefull functions */

/* mode for check_pend :*/
#define SLC_READ 0
#define SLC_WRITE 1
#define SLC_ERR 2

#ifdef __WIN32__
#include <stdint.h>
int check_pend(uintptr_t fd, int mode);
#else
int check_pend(int fd, int mode);
#endif
