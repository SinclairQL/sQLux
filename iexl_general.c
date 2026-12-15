/*
 * (c) UQLX - see COPYRIGHT
 */

#include <stdio.h>

#include "QL68000.h"
#include "debug.h"
#include "SDL3screen.h"
#include "memaccess.h"
#include "mmodes.h"
#include "unixstuff.h"
#include "mdv.h"
#include "ipc.h"
#include "cycles68k.h"
#include "zx8301.h"
#include "trump.h"
extern unsigned hw_trace_irq_taken[8];   /* general.c, HW_TRACE */
extern void ql_irq_accepted(int level);  /* general.c */
extern void hw_trace_sample(void);       /* general.c, HW_TRACE >= 3 */

void    (**qlux_table)(void);

#ifdef DEBUG
int trace_rts=0;
#endif

int extInt=0;
extern uint64_t ql_snapshot_at;
extern void QLSDLSnapshotLine(void);

#ifdef DEBUG
#define TRR  {trace_rts=20;}
#else 
#define TRR
#endif

#define D_ISREG


rw32
(*iexl_GetEA[8])(ashort) /*REGP1*/ ={GetEA_mBad,GetEA_mBad,GetEA_m2,GetEA_mBad,GetEA_mBad,
		    GetEA_m5,GetEA_m6,GetEA_m7};
vml rw32 (**ll_GetEA)(ashort) /*REGP1*/ =iexl_GetEA;

rw8
(*iexl_GetFromEA_b[8])(void)={GetFromEA_b_m0,GetFromEA_b_mBad,GetFromEA_b_m2,
			 GetFromEA_b_m3,GetFromEA_b_m4,GetFromEA_b_m5,GetFromEA_b_m6,GetFromEA_b_m7};
vml rw8 (**ll_GetFromEA_b)(void)=iexl_GetFromEA_b;


rw16
(*iexl_GetFromEA_w[8])(void)={GetFromEA_w_m0,GetFromEA_w_m1,GetFromEA_w_m2,
			 GetFromEA_w_m3,GetFromEA_w_m4,GetFromEA_w_m5,GetFromEA_w_m6,GetFromEA_w_m7};
vml rw16 (**ll_GetFromEA_w)(void)=iexl_GetFromEA_w;

rw32
(*iexl_GetFromEA_l[8])(void)={GetFromEA_l_m0,GetFromEA_l_m1,GetFromEA_l_m2,
			 GetFromEA_l_m3,GetFromEA_l_m4,GetFromEA_l_m5,GetFromEA_l_m6,GetFromEA_l_m7};
vml rw32 (**ll_GetFromEA_l)(void)=iexl_GetFromEA_l;

void
(*iexl_PutToEA_b[8])(ashort,aw8) /*REGP2*/ ={PutToEA_b_m0,PutToEA_b_mBad,PutToEA_b_m2,PutToEA_b_m3,PutToEA_b_m4,PutToEA_b_m5,PutToEA_b_m6,PutToEA_b_m7};

vml void (**ll_PutToEA_b)(ashort,aw8) /*REGP2*/ =iexl_PutToEA_b;

void
(*iexl_PutToEA_w[8])(ashort,aw16) /*REGP2*/ ={PutToEA_w_m0,PutToEA_w_m1,PutToEA_w_m2,
			    PutToEA_w_m3,PutToEA_w_m4,PutToEA_w_m5,PutToEA_w_m6,PutToEA_w_m7};

vml void (**ll_PutToEA_w)(ashort,aw16) /*REGP2*/ =iexl_PutToEA_w;

void
(*iexl_PutToEA_l[8])(ashort,aw32) /*REGP2*/ ={PutToEA_l_m0,PutToEA_l_m1,PutToEA_l_m2,
			    PutToEA_l_m3,PutToEA_l_m4,PutToEA_l_m5,PutToEA_l_m6,PutToEA_l_m7};

void (**ll_PutToEA_l)(ashort,aw32) /*REGP2*/ =iexl_PutToEA_l;

Cond
(*ConditionTrue[16])(void)={CondT,CondF,CondHI,CondLS,CondCC,CondCS,CondNE,
			    CondEQ,CondVC,CondVS,CondPL,CondMI,CondGE,CondLT,CondGT,CondLE};
vml Cond (**ll_ConditionTrue)(void)=ConditionTrue;

#ifndef G_reg
w32             reg[16];                        /* registri d0-d7/a0-a7 */
#endif
w32             usp,ssp;                        /* user and system stack
						   pointer (aggiornato solo quello non attivo) */

#ifndef GREGS
uw16    *pc;                            /* program counter : Ptr nella */
gshort    code;
int      nInst;
#endif

uint64_t ql_total_instructions = 0;
uint64_t ql_cycles = 0;            /* emulated 68008 clock cycles */

/* Dynamic part of the cost: evaluated BEFORE the instruction is executed,
 * while flags, registers and the extension word are still unchanged. */
static unsigned cycles_extra(uw16 op)
{
  int cond = 0;
  switch (cyc_kind[op]) {
  case CYC_K_BCC:
  case CYC_K_DBCC:
  case CYC_K_SCC:
    cond = ConditionTrue[(op >> 8) & 15]() ? 1 : 0;
    break;
  default:
    break;
  }
  return cycles_dynamic(op, cond, (const int32_t *)reg, (uint16_t)RW(pc));
}

Cond    trace,supervisor,xflag,negative,zero,overflow,carry;    /*flags */
char    iMask;                          /* SR interrupt mask */
Cond    stopped;                        /* processor status */
volatile char   pendingInterrupt;       /* interrupt requesting service */


#ifndef ZEROMAP
w32             *memBase;                        /* Ptr to ROM in Mac memory */
#endif

w32             *ramTop;                        /* Ptr to RAM top in Mac
						   memory */
w32             RTOP;                           /* QL ram top address */
short   exception;                      /* pending exception */
w32             badAddress;                     /* bad address address */
w16             readOrWrite;            /* bad address action */
rw16            saved_sr;
w32             dummy;                          /* free 4 bytes for who care */
Ptr             dest;                           /* Mac address for
read+write operations */

#if 1
Cond mea_acc;
#else
Cond    isHW;                           /* dest is a HW register ? */
#if !defined(VM_SCR)
Cond    isDisplay;                      /* dest is in display RAM ? */
#endif
#endif
w32             lastAddr;                       /* QL address for
						   read+write operations */

volatile Cond   extraFlag;      /* signals exception or trace */


char    dispScreen=0;           /* screen 0 or 1 */
Cond    dispMode=0;                     /* mode 4 or 8 */
Cond    dispActive=true;        /* display is on ? */
Cond    badCodeAddress;

int   nInst2;
extern int script;

volatile w8     theInt=0;

Cond doTrace;            /* trace after current instruction */

void ProcessInterrupts(void) 
{   
  /* gestione interrupts */
  if( exception==0 && (pendingInterrupt==7 || pendingInterrupt>iMask)
      && !doTrace)
    {    
      if(!supervisor)
	{   
	  usp=(*m68k_sp);
	  (*m68k_sp)=ssp;
	}
      uint64_t t0 = ql_cycles;
      uw32 ret = (Ptr)pc-(Ptr)memBase;
      ql_cycles += cyc_interrupt;
      if (zx_contention)
        zx8301_irq(t0);
      hw_trace_irq_taken[pendingInterrupt & 7]++;
      ExceptionIn(24+pendingInterrupt);
      /* stacked in the order of the 68000: PC low, SR, PC high */
      WriteWord((*m68k_sp)-2,(uw16)ret);
      WriteWord((*m68k_sp)-6,GetSR());
      WriteWord((*m68k_sp)-4,(uw16)(ret>>16));
      (*m68k_sp)-=6;
      SetPCX(24+pendingInterrupt);
      if (zx_contention)
        zx8301_insn_end((uint32_t)((Ptr)pc-(Ptr)memBase));
      iMask=pendingInterrupt;
      /* the request stays while its source is pending (level 2 and 5) */
      ql_irq_accepted(iMask);
      supervisor=true;
      trace=false;
      stopped=false;
      extraFlag=false;
    }
}

rw16 GetSR(void)
{   
  rw16 sr;
  sr=(w16)iMask<<8;
  if(trace) sr|=0x8000;
  if(supervisor) sr|=0x2000;
  if(xflag) sr|=16;
  if(negative) sr|=8;
  if(zero) sr|=4;
  if(overflow) sr|=2;
  if(carry) sr|=1;
  return sr;
}

void REGP1 PutSR(aw16 sr)
{
  Cond oldSuper;
  oldSuper=supervisor;
  trace=(sr&0x8000)!=0;
  iMask=(char)(sr>>8)&7;
  /* A pending interrupt is taken right after the instruction that lowers
   * the mask (MOVE to SR, ANDI to SR, RTE), not at the end of the chunk */
  extraFlag=doTrace || trace || exception!=0 || pendingInterrupt==7 ||
    pendingInterrupt>iMask;
  if(extraFlag)
    {
      nInst2=nInst;
      nInst=0;
    }
  supervisor=(sr&0x2000)!=0;
  xflag=(sr&0x0010)!=0;
  negative=(sr&0x0008)!=0;
  zero=(sr&0x0004)!=0;
  overflow=(sr&0x0002)!=0;
  carry=(sr&0x0001)!=0;
  if(oldSuper!=supervisor)
    {
      if(supervisor)
	{
	  usp=(*m68k_sp);
	  (*m68k_sp)=ssp;
	}
      else
	{
	  ssp=(*m68k_sp);
	  (*m68k_sp)=usp;
	}
    }
  ProcessInterrupts();
}

rw16 REGP1 BusErrorCode(aw16 dataOrCode)
{
  if(supervisor) dataOrCode+=4;
  if(badCodeAddress) dataOrCode+=8;
  return (code&0xffe0)+dataOrCode+readOrWrite;
}


void REGP1 SetPCX(int i)
{
#ifdef BACKTRACE
  Ptr p=pc;
#endif

  pc=(uw16*)((Ptr)memBase+(RL(&memBase[i])&ADDR_MASK));

#ifdef TRACE
  CheckTrace();
#ifdef BACKTRACE
  AddBackTrace(p,-i);
#endif
#endif

  if(((char)(uintptr_t)pc&1)!=0)
    {
      saved_sr=GetSR();
      exception=3;
      extraFlag=true;
      nInst2=nInst;
      nInst=0;
      readOrWrite=16;
      badAddress=(Ptr)pc-(Ptr)memBase;
      badCodeAddress=true;
    }
}

#ifdef BACKTRACE
void SetPCB(w32 addr, int type)
{
  /*  printf("SetPC: addr=%x\n",addr); */

  Ptr p=pc;


  if(((char)addr&1)!=0)
    {
      saved_sr=GetSR();
      exception=3;
      extraFlag=true;
      nInst2=nInst;
      nInst=0;
      readOrWrite=16;
      badAddress=addr;
      badCodeAddress=true;

      return;
    }

  pc=(uw16*)((Ptr)memBase+(addr&ADDR_MASK));
  if(trump_mapped && ((addr&ADDR_MASK)-0xC000u)<0x14000u)
    trump_touch(addr&ADDR_MASK);

  CheckTrace();
  AddBackTrace(p,type);
}

#endif

void REGP1 SetPC(w32 addr)
{
  /*  printf("SetPC: addr=%x\n",addr); */

  if(((char)addr&1)!=0)
    {
      saved_sr=GetSR();
      exception=3;
      extraFlag=true;
      nInst2=nInst;
      nInst=0;
      readOrWrite=16;
      badAddress=addr;
      badCodeAddress=true;

      return;
    }

  pc=(uw16*)((Ptr)memBase+(addr&ADDR_MASK));
  /* the GAL of the Trump Card sees the instruction fetches too */
  if(trump_mapped && ((addr&ADDR_MASK)-0xC000u)<0x14000u)
    trump_touch(addr&ADDR_MASK);
#ifdef TRACE
  CheckTrace();
#endif
}

#if 1
void ShowException(void){}
#else
void ShowException(void)
{
  short i;
  int p1,p2,p4;
  unsigned char *p3;

  long xc=exception+3;

  if (exception==0) return;


  p1=(xc);
  p2=((Ptr)pc-(Ptr)memBase-(xc==4? 0:2));
  if(xc==4)
    {
      p3="Illegal code=";
      p4=(code);
    }
  else
    {
      p3="";
      if(xc==3) p3="address error";
      if(xc==5) p3="divide by zero";
      if(xc==6) p3="CHK instruction";
      if(xc==7) p3="TRAPV instruction";
      if(xc==8) p3="privilege violation";
      if(xc==9) p3="trace xc";
      if(xc==10) p3="Axxx instruction code";
      if(xc==11) p3="Fxxx instruction code";
      if(xc>35 && xc<48) {p3="TRAP instruction"; p4=xc-35;}
      else p4=0;
    }
  printf("Exception %s %d at PC=%x, xx=%d\n",p3,p1,p2,p4);
}
#endif

extern int tracetrap;

#define UpdateNowRegisters()
#if 0
#define ExceptionIn(x)
#else
void REGP1 ExceptionIn(char x)
{
  if (!tracetrap) return;

  printf("Entering TRAP #%d\n",x-32);
  DbgInfo();
}
#endif
#if 1
void ExceptionOut()
{
  if (!tracetrap) return;

  printf("RTE\n");
  DbgInfo();
}

#endif

void ExceptionProcessing()
{
  if(pendingInterrupt!=0 && !doTrace) ProcessInterrupts();
  if(exception!=0)
    {
      int is_trap;
      uw32 ret;

      if(exception<32 || exception>36) /* tutte le eccezioni
					  tranne le trap 0-4 */
	{
	  extraFlag=exception<3 || (exception>9 &&
				    exception<32) || exception>47;
	  if(!extraFlag) extraFlag=ReadLong(ql_sysvars + 0x50)==0;
	  if(extraFlag)
	    {
	      UpdateNowRegisters();
	      /*ShowException(); */
	      nInst=nInst2=0;
	    }
	}
      if(!supervisor)
	{
	  usp=(*m68k_sp);
	  (*m68k_sp)=ssp;
	}
      ExceptionIn(exception);
      is_trap = exception >= 32 && exception <= 47;
      ret = (uintptr_t)pc-(uintptr_t)memBase;
      (*m68k_sp)-=6;
      /* stacked in the order of the 68000: PC low, SR, PC high */
      WriteWord((*m68k_sp)+4,(uw16)ret);
      WriteWord((*m68k_sp),(exception==3)? saved_sr : GetSR());
      WriteWord((*m68k_sp)+2,(uw16)(ret>>16));
      SetPCX(exception);
      if (zx_contention && is_trap)
        zx8301_insn_end((uint32_t)((Ptr)pc-(Ptr)memBase));
      if(exception==3) /* address error */
	{
	  (*m68k_sp)-=8;
	  WriteWord((*m68k_sp)+6,code);
	  WriteLong((*m68k_sp)+2,badAddress);
	  WriteWord((*m68k_sp),BusErrorCode(badCodeAddress? 2:1));
	  badCodeAddress=false;
	  xflag = (saved_sr & 16) != 0;
	  negative = (saved_sr & 8) != 0;
	  zero = (saved_sr & 4) != 0;
	  overflow = (saved_sr & 2) != 0;
	  carry = (saved_sr & 1) != 0;
	}
      exception=0; /* allow interrupts */
      extraFlag=false;
      supervisor=true;
      trace=false;
    }
   if(doTrace)
    {
      if(!supervisor)
	{
	  usp=(*m68k_sp);
	  (*m68k_sp)=ssp;
	}
      ExceptionIn(9);
      (*m68k_sp)-=6;
      WriteLong((*m68k_sp)+2,(Ptr)pc-(Ptr)memBase);
      WriteWord((*m68k_sp),GetSR());
      SetPCX(9);
      if(nInst==0) exception=9;       /* no interrupt allowed here */
      supervisor=true;
      /*doTrace=*/trace=false;
      extraFlag=false;
      stopped=false;
    }
  doTrace=trace;
  if(doTrace) {nInst2=nInst;nInst=1;}
  if(pendingInterrupt!=0 && !doTrace)   /* delay interrupt after trace exception */
    {
      extraFlag=true;
      nInst2=nInst;
      nInst=0;
    }

}

/******************************************************************/
/* now read in ReadByte etc macros */

rw32 AREGP GetEA_mBad(ashort r)
{
  exception=4;
  extraFlag=true;
  nInst2=nInst;
  nInst=0;
  return 0;
}

/* Cycle at which the current frame ends (vertical sync), set by QLRun.
 * Execution stops at the instruction that reaches it, so the frame interrupt
 * is raised on time, as on a QL; UINT64_MAX at unlimited speed. */
uint64_t ql_frame_end = UINT64_MAX;

void ExecuteLoop(void)  /* fetch and dispatch loop */
{
  while(--nInst>=0)
    {
      ql_total_instructions++; // Continuous monotonic instruction counter

#ifdef TRACE
      if (pc>tracelo) DoTrace();
#endif

      uint64_t t0 = ql_cycles;
      unsigned extra = 0;
      code = RW(pc++) & 0xffff;
      ql_cycles += cyc_table[code];
      if (cyc_kind[code]) {
        extra = cycles_extra((uw16)code);
        ql_cycles += extra;
      }
      if (zx_contention)
        zx8301_insn(t0, (uint32_t)((Ptr)pc - (Ptr)memBase) - 2, (uw16)code, extra);
      qlux_table[code]();
      /* a TRAP ends in ExceptionProcessing(), once its handler is known */
      if (zx_contention && (exception < 32 || exception > 47))
        zx8301_insn_end((uint32_t)((Ptr)pc - (Ptr)memBase));

      if (ql_cycles >= ql_snapshot_at) {
          ql_snapshot_at = UINT64_MAX;
          QLSDLSnapshotLine();
      }

      // Vertical sync: stop here, QLRun raises the frame interrupt. A
      // pending exception is still processed below, but no more
      // instructions are executed in this frame.
      if (ql_cycles >= ql_frame_end) {
          nInst = 0;
          nInst2 = 0;
      }

      // The tape advances continuously, not only when the CPU accesses its
      // registers, so the gap edge raises its interrupt in time.
      if ((ql_total_instructions & 15) == 0) {
        mdv_sync();
        ipc_lle_sync();
        hw_trace_sample();
      }
    }

  /* With a cycle budget (SPEED > 0) the frame is closed by QLRun when the
   * 68008 has executed all its cycles; firing the frame interrupt here, when
   * the host tick arrives, would cut the frame short. Only at unlimited speed
   * is the host tick the time reference. */
  if (!uqlxSpeed && SDL_GetAtomicInt(&doPoll)) dosignal();

  if(extraFlag)
    {
      nInst=nInst2;
      ExceptionProcessing();
      if(nInst>0) ExecuteLoop();
    }
}

/* Execute one instruction, before a pending interrupt is taken */
void ExecuteOne(void)
{
  if((uintptr_t)pc&1) return;
  exception=0;
  extraFlag=false;
  nInst=1;
  ExecuteLoop();
}

void ExecuteChunk(long n)       /* execute n emulated 68K istructions */
{
  if((uintptr_t)pc&1) return;

  extraFlag=false;
  ProcessInterrupts();

  if(stopped) return;
  exception=0;

  extraFlag=trace || doTrace || pendingInterrupt==7 ||
    pendingInterrupt>iMask;

  nInst=n+1;
  if(extraFlag)
    {
      nInst2=nInst;
      nInst=0;
    }

  ExecuteLoop();
}

void InitialSetup(void) /* 68K state when powered on */
{
  ssp=*m68k_sp=RL(&memBase[0]);
  SetPC(RL(&memBase[1]));
  if(V3)printf("initial PC=%x SP=%x\n",(w32)((void*)pc-(void*)memBase),ssp);
	
  iMask=7;
  supervisor=true;
  trace=doTrace=false;
  exception=0;
  extraFlag=false;
  pendingInterrupt=0;
  stopped=false;
  badCodeAddress=false;
}
