/*
 * (c) UQLX - see COPYRIGHT
 */

/* hook for QDOS poll routine */


/*#include "QLtypes.h"*/
#include "instructions.h"
#include "QL68000.h"
#include "xcodes.h"
#include "QL.h"
#include "QDOS.h"
#include "QInstAddr.h"
#include "QL_hardware.h"
#include "unix.h"
#include "ipc.h"

/*extern int schedCount;*/
extern volatile int poll_req;

#if 0
extern uw8	IPCR_buff[22];
extern uw16	IPCR_ascii[22];
extern short IPCR_n;
extern short IPCR_p;

extern uw16 asciiChar;
#endif

void init_poll()
{
  /* The routine only passes the keys of the high level IPC emulation to
   * Minerva: otherwise it is not linked, as QDOS would call it in every
   * frame interrupt and a real QL spends no time on it */
  if (!isMinerva || ipc_lle_active())
    return;

  reg[1]=0x10;
  reg[2]=0;
  QLtrap(1,0x18,2000000l);

  if (*reg==0)
    {
      Ptr p=(Ptr)memBase+aReg[0];
      p = p + 4;

      WL( p, POLL_CMD_ADDR);
      WW((Ptr)memBase+POLL_CMD_ADDR, POLL_CMD_CODE);

      QLtrap(1,0x1c,200000l);
    }
}


void PollCmd()
{
  if((Ptr)gPC-(Ptr)memBase-2!=POLL_CMD_ADDR)
    {
      exception=4;
      extraFlag=true;
      nInst2=nInst;
      nInst=0;
      return;
    }

#ifdef VTIME
  if (poll_req>1)
    printf("poll_req=%d in PollCmd()\n",poll_req);
  poll_req=0;
#endif

  /* Keyboard of the high level IPC emulation for Minerva: with the real
   * IPC (IPC_ROM) the keys come from the 8049, as on a QL, and passing them
   * here as well would deliver each key twice */
  if (isMinerva && !ipc_lle_active())
    MReadKbd();

  rts();
}


