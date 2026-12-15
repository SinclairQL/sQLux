/*
 * (c) UQLX - see COPYRIGHT
 */

/************************************************************************************************/
/* Modification history                                                                         */
/* 0712 TF Adapted to linux ARM                                                                 */
/*      Removed all references to EMX                                                           */
/*      Signal handling aligned between Linux arm and Linux x86                                 */
/*      Major code cleanup                                                                      */
/*      NOTE: Not tested on Linux/68k                                                           */
/************************************************************************************************/

#ifdef __WIN32__
#define __USE_MINGW_ALARM
#include <windows.h>
#include <shlobj.h>
#endif

#include "QL68000.h"

#include <sys/types.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>

#include <inttypes.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <unistd.h>

#include "debug.h"
#include "emulator_options.h"
#include "xcodes.h"
#include "QL_config.h"
#include "QInstAddr.h"

#include "unix.h"
#include "boot.h"
#include "dummies.h"
#include "iexl_general.h"
#include "QDisk.h"
#include "QL_cconv.h"
#include "QL_files.h"
#include "QL_sound.h"
#include "uxfile.h"
#include "QL_screen.h"
#include "SDL3screen.h"
#include "version.h"
#include "Xscreen.h"
#include "mdv.h"
#include "ipc.h"
#include "zx8301.h"

#ifdef SQLUX_MCP_BRIDGE
#include "mcp_bridge.h"
#endif

#define TIME_DIFF 283996800
void GetDateTime(w32 *);
long long qlClock = 0;

#ifdef VTIME
int qlttc = 50;
int qltime = 0;
int qitc = 10;
#endif

int ux_boot = 0;
int ux_bfd = 0;
char *ux_bname = "";
int start_iconic = 0;
char *pwindow = NULL;
int UQLX_optind;
int UQLX_argc;
char **UQLX_argv;

char *homedir = "";

extern uw32 rtop_hard;
extern int screen_drawable;

int do_update = 0; /* initial delay for screen drawing */

#ifndef min
#define min(_a_, _b_) (_a_ < _b_ ? _a_ : _b_)
#endif

#ifndef max
#define max(_a_, _b_) (_a_ > _b_ ? _a_ : _b_)
#endif

int QLdone = 0;

extern void FlushDisplay(void);

extern void DbgInfo(void);

void btrap3(void);

extern void SchedulerCmd(void);
extern void KbdCmd(void);

extern void  ProcessInterrupts(void); 		// Included because it is now used here
#ifndef XAW
extern void process_events(void);
#endif

int script = 0;
int redir_std = 0;

int scrcnt = 0;
//volatile int doPoll = 0;

#ifdef VTIME
volatile poll_req = 0; /* debug only */
#endif

int noints = 0;
int schedCount = 0;
extern int min_idle;
int HasDialog;

long pagesize = 4096;
int pageshift = 12;

void cleanup_dialog()
{
}

int rtc_emu_on = 0;
void prep_rtc_emu()
{
}

void set_rtc_emu()
{
}

/* Read a system variable word sized from QDOS memory    */
/* NOTE(TF): Apparently not used anywhere in the code!   */
uw16 sysvar_w(uw32 a)
{
	return RW((Ptr)memBase + ql_sysvars + a);
}

/* Read a system variable (long) from QDOS memory        */
uw32 sysvar_l(uw32 a)
{
	return RL((Ptr)memBase + ql_sysvars + a);
}

#ifdef SHOWINTS
static long alrm_count = 0;
static long a_ticks = 0;
static long aa_cnt = 0;
#endif

static int flptest = 0;

void dosignal()
{
	SDL_SetAtomicInt(&doPoll, 0);

	if (--scrcnt < 0) {
		set_rtc_emu();
	}

	if (flptest++ > 25) {
		flptest = 0;
		TestCloseDevs();
	}

#ifndef xx_VTIME
	FrameInt();         // real vertical sync: 50 Hz PAL / 60 Hz NTSC
#endif
}

extern int xbreak;
void cleanup(int err)
{
	int ret;

	SDL_Event event;

	event.user.type = SDL_EVENT_USER;
	event.user.code = USER_CODE_EMUEXIT;
	event.user.data1 = NULL;
	event.user.data2 = NULL;

	event.type = SDL_EVENT_USER;

	ret = SDL_PushEvent(&event);
	if (ret <= 0) {
		printf("PushEvent error %d\n", ret);
	}
}

#ifdef UX_WAIT
#include <sys/wait.h>
struct cleanup_entry {
	void (*cleanup)(pid_t, int);
	unsigned long int id;
	pid_t pid;
	struct cleanup_entry *next;
};

static struct cleanup_entry *cleanup_list = NULL;
static int run_reaper;

static int qm_wait(int *fc)
{
	int pid;

	pid = wait3(fc, WNOHANG, (struct rusage *)NULL);
	return pid;
}

/* exactly like fork but registers cleanup handler */
int qm_fork(void (*cleanup)(), unsigned long id)
{
	struct cleanup_entry *ce;
	int pid;

	pid = fork();
	if (pid > 0) {
		ce = (void *)malloc(sizeof(struct cleanup_entry));
		ce->pid = pid;
		ce->id = id;
		ce->cleanup = cleanup;
		ce->next = cleanup_list;
		cleanup_list = ce;
	}
	return pid;
}

static void qm_reaper()
{
	struct cleanup_entry *ce, **last;
	int pid, found;
	int failcode;

	run_reaper = 0;
	while ((pid = qm_wait(&failcode)) > 0) {
		ce = cleanup_list;
		last = &cleanup_list;
		found = 0;
		while (ce) {
			if (pid == ce->pid) {
				*last = ce->next;
				(*(ce->cleanup))(ce->pid, ce->id);
				free(ce);
				found = 1;
				break;
			}
			last = &(ce->next);
			ce = ce->next;
		}
		if (!found)
			printf("hm, pid %d not found in cleanup list?\n", pid);
	}
}
#endif

void DbgInfo(void)
{
	int i;

	/* "ssp" is ssp *before* sv-mode was entered (if active now) */
	/* USP is saved value of a7 or meaningless if not in sv-mode */
	printf("DebugInfo: PC=%" PRIXPTR
	       ", code=%x, SupervisorMode: %s USP=%x SSp=%x A7=%x\n",
	       (Ptr)pc - (Ptr)memBase, code, (supervisor ? "yes" : "no"), usp,
	       ssp, *m68k_sp);
	printf("Register Dump:\t Dn\t\tAn\n");
	for (i = 0; i < 8; i++)
		printf("%d\t\t%8x\t%8x\n", i, reg[i], aReg[i]);
}

long uqlx_tz;

long ux2qltime(long t)
{
	return t + TIME_DIFF + uqlx_tz;
}

long ql2uxtime(long t)
{
	return t - TIME_DIFF - uqlx_tz;
}

void GetDateTime(w32 *t)
{
	struct timeval tp;

#ifndef VTIME

	gettimeofday(&tp, (void *)0);
	*t = ux2qltime(tp.tv_sec) + qlClock;
	;
#else
	*t = qltime;
#endif
}

void init_uqlx_tz()
{
	struct tm ltime;
	struct tm gtime;
	time_t ut;

	ut = time(NULL);
	ltime = *localtime(&ut);
	gtime = *gmtime(&ut);

	gtime.tm_isdst = ltime.tm_isdst;
	uqlx_tz = mktime(&ltime) - mktime(&gtime);
}

w32 ReadQlClock(void)
{
	w32 t;

	GetDateTime(&t);
	return t;
}

int verbose = 2;
static char obuf[BUFSIZ];

void SetHome()
{
	char *home;

#ifdef __WIN32__
	struct stat stat_res;
	char my_documents[MAX_PATH + 1];
	HRESULT result = SHGetFolderPath(NULL, CSIDL_PERSONAL, NULL,
					 SHGFP_TYPE_CURRENT, my_documents);

	if (result == S_OK) {
		strncat(my_documents, "\\sQLux", MAX_PATH);
		if (stat(my_documents, &stat_res) < 0) {
			int res = mkdir(my_documents);
			if (res < 0) {
				perror("Error");
				printf("Creating Home %s", my_documents);
			} else {
				homedir = strdup(my_documents);
			}
		} else {
			homedir = strdup(my_documents);
		}
	}
#else
	home = getenv("HOME");
	if (home)
		homedir = strdup(home);
#endif
}

/* ------------------------------------------------------------------------- */
/*  Emulated time keeps running while the CPU is stopped                     */
/* ------------------------------------------------------------------------- */

extern uint64_t ql_cycles;

// Time budget for the tape at unlimited speed while the CPU is stopped, in
// cycles (one 50 Hz frame at 7.5 MHz).
#define MDV_IDLE_TURBO_BUDGET 150000

// Step by which the tape advances while the CPU is stopped, in cycles
// (about 16 typical 68008 instructions).
#define MDV_IDLE_STEP 400

// While the CPU is stopped time keeps running, as on the hardware: with
// SPEED > 0 the emulated clock advances through the rest of the frame, so
// the tape keeps moving and the line by line screen capture follows the
// beam; at unlimited speed it only advances while the tape is moving. It
// returns as soon as an interrupt wakes the CPU or the budget is used up.
// Returns the number of cycles consumed.
extern uint64_t ql_snapshot_at;
extern void QLSDLSnapshotLine(void);
extern int uqlxSpeed;             // defined below

static long idle_advance(long budget)
{
	long used = 0;

	if (!uqlxSpeed && !mdv_is_selected())
		return 0;

	while (used < budget) {
		uint64_t step = (uint64_t)(budget - used);

		if (mdv_is_selected() && step > MDV_IDLE_STEP)
			step = MDV_IDLE_STEP;
		if (ql_snapshot_at > ql_cycles && ql_snapshot_at - ql_cycles < step)
			step = ql_snapshot_at - ql_cycles;
		if (step == 0)
			step = 1;

		ql_cycles += step;
		used += (long)step;
		mdv_sync();
		ipc_lle_sync();
		if (ql_cycles >= ql_snapshot_at) {
			ql_snapshot_at = UINT64_MAX;
			QLSDLSnapshotLine();
		}

		if (pendingInterrupt == 7 || pendingInterrupt > iMask) {
			ProcessInterrupts();      // services the IRQ and clears stopped
			break;
		}
	}
	return used;
}

int uqlxSpeed = 0;

/* Request from the keyboard (host thread), served by QLRun between two
 * instructions: F10 toggles between the configured speed and unlimited
 * speed. */
extern uint64_t ql_frame_end;     // iexl_general.c
/* Cycle at which the current frame begins. The 68008 only stops between two
 * instructions, so the frame interrupt is raised a few cycles later, but the
 * ZX8301 (its lines, its chunks and the beam) starts the frame at this exact
 * cycle: on a QL they never move with respect to the clock of the CPU. */
uint64_t ql_frame_origin = 0;
extern void hw_trace_vsync_late(uint64_t late);   // general.c
SDL_AtomicInt speed_toggle_request;
/* F12 resets the QL: also asked from the host thread and served by QLRunStep
 * between two instructions, when no ROM call of the emulator is running */
SDL_AtomicInt reset_request;
extern void emulatorReset(void);  // src/emulator_init.c

void emulatorRequestReset(void)
{
    SDL_SetAtomicInt(&reset_request, 1);
}
/* CPU_HOG = 0: QDOS is idle, run the rest of the frame at once (xqlmouse.c) */
int qdos_idle_request = 0;

/*
 * The emulation loop, split so that a host which cannot block (a browser,
 * through the SDL callbacks) can drive it as well as the emulator thread:
 *
 *   QLRunInit()  once, before the first step;
 *   QLRunStep()  runs the emulation for a while and returns 1 when it has
 *                to wait for the next tick of the host clock (Pulse50Thread,
 *                50.08 Hz), 0 when it can be called again at once;
 *   QLRunTick()  once that tick has arrived.
 *
 * QLRun() runs one step and blocks on the tick if needed.
 */
static int speed_cfg;           // speed restored by F10
// Frame budget in 68008 clock cycles actually consumed (SPEED = 1 ->
// 7.5 MHz: 149760 cycles per PAL frame, 124188 per NTSC frame).
// idle_advance also adds to ql_cycles, so time spent stopped is
// accounted for automatically.
static uint64_t frame_budget;
static uint64_t frame_start;
static bool synced;             // the host tick of this frame has been waited
static enum { TICK_NONE, TICK_SYNC, TICK_UNLIMITED } tick_wanted = TICK_NONE;

void QLRunInit(void)
{
    uqlxSpeed = (int)(atof(emulatorOptionString("speed")) * 20.0);
    speed_cfg = uqlxSpeed ? uqlxSpeed : 20;
    frame_budget = zx8301_frame_budget(uqlxSpeed);
    frame_start = ql_cycles;
    synced = false;
    tick_wanted = TICK_NONE;
}

int QLRunStep(void)
{
    if (SDL_GetAtomicInt(&reset_request)) {
        SDL_SetAtomicInt(&reset_request, 0);
        emulatorReset();
        printf("QL reset\n");
        fflush(stdout);
    }

    if (SDL_GetAtomicInt(&speed_toggle_request)) {
        SDL_SetAtomicInt(&speed_toggle_request, 0);
        uqlxSpeed = uqlxSpeed ? 0 : speed_cfg;
        frame_start = ql_cycles;
        synced = false;
        if (uqlxSpeed)
            printf("SPEED = %g\n", uqlxSpeed / 20.0);
        else
            printf("SPEED = 0 (unlimited)\n");
        fflush(stdout);
    }

    // With a cycle budget the frame of the 68008 is executed in one go and
    // then the emulator waits for the host clock. It waits where the picture
    // has just been completed (the end of the last visible line), not at
    // the frame interrupt: the lines of vertical blanking that follow are
    // executed when the host tick arrives, just before the interrupt. The
    // keys pressed during the wait enter the keyboard matrix there, so the
    // 8049 has scanned them when QDOS polls it in the interrupt, and what
    // they change is in the picture completed in this same go.
    frame_budget = zx8301_frame_budget(uqlxSpeed);   // may be changed by emu_speed()
    uint64_t sync_point = frame_budget *
                          (zx8301_first_visible() + ZX_VISIBLE_LINES) /
                          zx8301_lines();
    // where the 68008 stops next: the wait, or the end of the frame
    uint64_t limit = (uqlxSpeed && !synced) ? sync_point : frame_budget;

    // QDOS is idle (CPU_HOG = 0): the time up to there passes at once, as
    // for STOP, instead of sleeping with the emulated time stopped.
    if (qdos_idle_request) {
        qdos_idle_request = 0;
        if (uqlxSpeed) {
            long budget = (long)limit - (long)(ql_cycles - frame_start);
            if (budget > 0)
                idle_advance(budget);
        }
    }

    // The CPU is stopped: let time run up to there. If an interrupt is
    // raised meanwhile, the CPU wakes up immediately.
    if (stopped) {
        long budget = uqlxSpeed ? (long)limit - (long)(ql_cycles - frame_start)
                                : MDV_IDLE_TURBO_BUDGET;
        if (budget > 0)
            idle_advance(budget);
        if (!stopped)
            return 0;
    }

    if (uqlxSpeed && sem50Hz) {
        uint64_t elapsed = ql_cycles - frame_start;

        if (!synced && elapsed >= sync_point) {
            // The picture is complete: wait for the host tick
            tick_wanted = TICK_SYNC;
        } else if (elapsed >= frame_budget) {
            // New frame. The excess of the previous frame (the last chunk
            // may overrun by a few instructions) is deducted from the next
            // one.
            uint64_t carry = elapsed - frame_budget;
            hw_trace_vsync_late(carry);
            if (carry > zx8301_speed_unit()) carry = zx8301_speed_unit();
            frame_start = ql_cycles - carry;
            ql_frame_origin = frame_start;
            synced = false;

            // The frame interrupt: it also wakes the QL from STOP. If it
            // came too late for the instruction that was running, the
            // 68000 runs one more instruction before taking it.
            dosignal();
            if (zx_contention && !stopped && !zx8301_irq_in_time(frame_start))
                ExecuteOne();
            ProcessInterrupts();
        } else {
            // Normal Mode: the chunk stops at the wait or at the end of
            // the frame
            uint64_t before = ql_cycles;
            ql_frame_end = frame_start + limit;
            ExecuteChunk(300);
            // If nothing was executed (e.g. odd PC), charge part of the
            // frame so that the loop does not spin without waiting.
            if (ql_cycles == before)
                frame_start -= zx8301_speed_unit();
        }
    }
    // Unlimited speed: the host tick is the frame
    else if (stopped) {
        tick_wanted = TICK_UNLIMITED;
    } else {
        // Turbo mode (w/o wait)
        ql_frame_end = UINT64_MAX;
        ExecuteChunk(3000);
    }

#ifdef UX_WAIT
    if (run_reaper) qm_reaper();
#endif

#ifdef VTIME
    // Legacy internal timers
    if ((qlttc--) <= 0) { qlttc = 3750; qltime++; }
    if ((qitc--) < 0) { qitc = 3; doPoll = 1; poll_req++; }
#endif

    return tick_wanted != TICK_NONE;
}

void QLRunTick(void)
{
    switch (tick_wanted) {
    case TICK_SYNC:
        synced = true;
        break;
    case TICK_UNLIMITED:
        frame_start = ql_cycles;
        ql_frame_origin = frame_start;
        synced = false;

        // Upon exiting the Wait, interrupts are processed IMMEDIATELY,
        // which wakes the QL from the 'stopped' state.
        dosignal();
        ProcessInterrupts();
        break;
    case TICK_NONE:
        break;
    }
    tick_wanted = TICK_NONE;
}

int QLRun(void)
{
#ifdef SQLUX_MCP_BRIDGE
    mcp_bridge_capture();
#endif
    if (QLRunStep()) {
        // Exactly when the SDL Timer triggers (50Hz stable).
        if (sem50Hz) {
            SDL_WaitSemaphore(sem50Hz);
            while (SDL_TryWaitSemaphore(sem50Hz)) {
                // Consume accumulated ticks
            }
        } else {
            // Fallback in case the semaphore is missing (should not
            // happen)
            SDL_Delay(20);
        }
        QLRunTick();
    }

    return 0;
}