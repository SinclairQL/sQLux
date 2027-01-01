/* Sound updated for SDL3 */
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "debug.h"
#include "QL68000.h"
#include "QL_sound.h"
#include "qsound.h"
extern int qliont_ay_mapped; /* memaccess.c */
#include "ipc.h"
#include "emulator_options.h"

/*
 * Structures only used in this file
 */
typedef struct {		// Beep parameters written to ipc8049
    unsigned int length;
    unsigned int pitch;
    unsigned int pitch_2;
    unsigned int grd_x;
    int grd_y;
    unsigned int wrap;
    unsigned int random;
    unsigned int fuzz;
} ipc_sound;

typedef struct {
	SDL_Mutex* mutex; 	// Mutex protecting writing to the structure
	int in_use;		// Index to pic_sound buffer being played
	int last_written;	// Latest buffer to play
	ipc_sound beep[3];	// The buffers
} sound_data;

typedef struct {
    unsigned int current_pitch;	// currently playing pitch - may include random
    int random;			// Random number to be added to pitch
    int fuzz;			// Random adjustment in wavelength
    int left;			// Total samples left to write
    int pitch_left;		// Sample left for current pitch
    int half_cycle;		// sample per half period
    int wave_state;		// High or low (with silence in between)
    int cycle_point;		// Current sample position in wave cycle
    int w_count;		// wrap count
    int direction;		// Direction of pitch travel
} current_sound;

/*
 * Local variables
 */
static bool sound_enabled = false;	// True if sound enabled successfully
static int speaker_peak; 		// peak of the speaker, 0 to SOUND_PEAK

static SDL_AudioStream *QLSDLStream = NULL;
static SDL_AudioSpec have;

static sound_data sound;
static current_sound c_sound;


/*
 * Local functions
 */
void audioCallback(void* userdata, Uint8* stream, int len);
static void SDLCALL QLAudioStreamCallback(void* userdata, SDL_AudioStream* stream,
					  int additional_amount, int total_amount);

static void setPitchDuration();
static void getNewPitch();
static void randomAdjust();
static void fuzzAdjust();

static int pitchToHalfSampleCount(int pitch);
static void populateBuffer(int start, int samples, Sint16* buffer, int len);
static void silenceBuffer(int start, Sint16* buffer, int len);

/*
 * Local definitions
 */
#define UNUSED(x) (void)(x)
#define TICK_8049 22917		// Number of IPC ticks per second

#define FREQUENCY 44100		// Requested sampling frequency
#define SAMPLES 512		// Number of samples in a callback
#define MAX_IPC_PARAMS 16 	// For the case where all 16 slots yield 8 bits

static int clampVolume(int volume) {
	return volume < 0 ? 0 : volume > 10 ? 10 : volume;
}

void soundVolumes(const char *option, int *speaker, int *psg) {
	const char *comma = strchr(option, ',');

	*speaker = clampVolume(atoi(option));
	*psg = comma ? clampVolume(atoi(comma + 1)) : *speaker;
}

void initSound(const char *option) {
	int speaker, psg;

	soundVolumes(option, &speaker, &psg);

	if ((speaker || psg) && (!sound_enabled)) {
		// Create the sound driver
		if(!SDL_Init(SDL_INIT_AUDIO)) {
			if (V1) {
				printf("Audio Failed to initialize: %s\n", SDL_GetError());
			}
			return;
		}

		SDL_zero(have);
		have.freq = FREQUENCY;
		have.format = SDL_AUDIO_S16;
		have.channels = 2; // Open SDL audio device in stereo

		// SDL3 converts our buffers to the device format via the stream,
		// so we always generate at the requested FREQUENCY.
		QLSDLStream = SDL_OpenAudioDeviceStream(
			SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &have,
			QLAudioStreamCallback, NULL);

		if(!QLSDLStream) {
			if (V1) {
				printf("Failed to open audio device: %s\n", SDL_GetError());
			}
			return;
		}
		if (V1) {
			printf("Audio frequency: %d Hz\n", have.freq);
		}
		sound.mutex = SDL_CreateMutex();

		if (!sound.mutex) {
			if (V1) {
				printf("Failed to create sound mutex\n");
			}
			return;
		}

		speaker_peak = SOUND_PEAK * speaker / 10;
		sound.in_use = -1; 		// index in use by callback (-1 = none)
		sound.last_written = -1;	// index last written by by BeepSound (-1 = None)
		sound_enabled = true;

		/* Initialize QSound */
		int qsfreq = emulatorOptionInt("qsfreq");
		if (qliont_ay_mapped && qsfreq <= 0)
			qsfreq = QLIONT_AY_CLOCK;
		const int qsstereo = emulatorOptionInt("qsstereo");
		qsound_init(qsfreq, have.freq, qsstereo,
			    SOUND_PEAK * psg / 10);
		ipc_lle_audio_init(have.freq, speaker_peak);

		// The device is opened paused; start it running.
		SDL_ResumeAudioStreamDevice(QLSDLStream);
	}
	return;
}

void closeSound() {
	sound_enabled = false;

	if (sound.mutex)
		SDL_DestroyMutex(sound.mutex);

	if (QLSDLStream) {
		SDL_DestroyAudioStream(QLSDLStream);
		QLSDLStream = NULL;
	}
}

void PackIPCCommand(unsigned char *arg, unsigned char *pack) {

	int mask = (arg[5] + (int)(arg[4] << 8) +
		   (int)(arg[3] << 16) + (int)(arg[2] << 24));
	int num_bytes = (arg[1] < MAX_IPC_PARAMS) ? arg[1] : MAX_IPC_PARAMS;
	int count = 0;
	bool half = false;
	int i_mask;

#ifdef DEBUG_SOUND
	int bit;
	printf("num_bytes: %i\n",num_bytes);
	for (int j=0; j<16; ++j) {
		bit = 2 * j + 1;
		(mask & (0x1 << bit)) ? printf("1") : printf("0");
		--bit;
		(mask & (0x1 << bit)) ? printf("1") : printf("0");

		printf(" %i %x\n", j+6, arg[j+6]);
	}
	printf("Mask: %0x\n",mask);
#endif

	for (int i=0; i<num_bytes; ++i) {
		i_mask = (mask >> (2*i)) & 0x03;

		if (!i_mask) {			// take lower 4 bits
			if (!half) {
				pack[count] = ((arg[6+i] & 0x0f) << 4);
			}
			else {
				pack[count] += (arg[6+i] & 0x0f);
				count++;
			}
			half = !half;
		}
		else if (i_mask == 0x2 ){	// take whole bytes
			if (!half) {
				pack[count++] = arg[6+i];
			}
			else {			// Assume how to handle this case
				pack[count] += (arg[6+i] & 0xf0) >> 4;
				count++;
				pack[count] = (arg[6+i] & 0x0f) << 4;
			}
		}
		// otherwise ignore
	}
}

void BeepSound(unsigned char *arg) {
	if (sound_enabled) {
		// pack the parameters
		unsigned char params[MAX_IPC_PARAMS] = {0}; // Init to all 0
		PackIPCCommand(arg, params);

		// Find correct param structure
		int write_num;

		soundOn = true; // Sound will soon be on!

		SDL_LockMutex(sound.mutex);
		for (write_num=0; write_num<3; ++write_num) {
			if ((write_num != sound.in_use) && (write_num != sound.last_written))
				break;
		}

		sound.beep[write_num].pitch = params[0];
		sound.beep[write_num].pitch_2 = params[1];

		sound.beep[write_num].grd_x = params[2] | ((params[3] & 0x7f) << 8);
		sound.beep[write_num].length = params[4] | ((params[5] & 0x7f) << 8);

		sound.beep[write_num].grd_y = ((params[6] & 0xf0) >> 4);
		if (sound.beep[write_num].grd_y > 7)
			sound.beep[write_num].grd_y -= 0x10;

		sound.beep[write_num].wrap = (params[6] & 0x0f);
		sound.beep[write_num].random = ((params[7] & 0xf0) >> 4);
		sound.beep[write_num].fuzz = (params[7] & 0x0f);

		// Calculate data and write
		sound.last_written = write_num;
		SDL_UnlockMutex(sound.mutex);

#ifdef DEBUG_SOUND
		printf("length %u pitch %u pitch2 %u grd_x %u grd_y %i wrap %u fuzz %u random %u\n",
		sound.beep[write_num].length, sound.beep[write_num].pitch, sound.beep[write_num].pitch_2,
		sound.beep[write_num].grd_x, sound.beep[write_num].grd_y, sound.beep[write_num].wrap,
		sound.beep[write_num].fuzz, sound.beep[write_num].random);
#endif

		// Make sure the device is running, in case it was paused
		SDL_ResumeAudioStreamDevice(QLSDLStream);
	}
}

void KillSound() {
#ifdef DEBUG_SOUND
	printf("Kill sound\n");
#endif
	if (sound_enabled) {
		SDL_LockMutex(sound.mutex);
		sound.in_use = -1;
		sound.last_written = -1;
		SDL_UnlockMutex(sound.mutex);
	}
}

/*
 * SDL3 audio stream callback. SDL asks us for `additional_amount` bytes of
 * data; we generate it in SAMPLES-sized chunks using the existing
 * audioCallback() (which fills a buffer SDL2-style) and feed it to the stream.
 * The format is signed 16-bit stereo, so a sample frame is 4 bytes.
 */
static void SDLCALL QLAudioStreamCallback(void* userdata, SDL_AudioStream* stream,
					  int additional_amount, int total_amount)
{
	UNUSED(total_amount);

	Sint16 buffer[SAMPLES * 2];
	const int frame = 2 * sizeof(Sint16);

	while (additional_amount > 0) {
		// Whole sample frames only
		int len = ((additional_amount + frame - 1) / frame) * frame;

		if (len > (int)sizeof(buffer))
			len = (int)sizeof(buffer);

		audioCallback(userdata, (Uint8*)buffer, len);
		SDL_PutAudioStreamData(stream, buffer, len);

		additional_amount -= len;
	}
}

void audioCallback(void* userdata, Uint8* stream, int len) {
	UNUSED(userdata);

	/* Clear 16-bit audio buffer */
	memset(stream, 0, len);
	
	Sint16* buffer = (Sint16*)stream;
	// In stereo (16-bit x 2 channels = 4 bytes per frame), total time frames is:
	int total_samples = len / (2 * sizeof(Sint16)); // 16-bit sample count
    
	int written = 0;		// Total samples written this callback
	int to_write = 0;		// Samples to write in next iteration

	bool new_found = false;
	SDL_LockMutex(sound.mutex);

	if (c_sound.left < 0) {
		// Used all of the buffer, so no longer in use
		sound.in_use = -1;
	}

	if ((sound.last_written >=0) && (sound.last_written != sound.in_use)) {
		sound.in_use = sound.last_written;
		sound.last_written = -1;	// Have taken latest buffer
		new_found = true;
	}

	SDL_UnlockMutex(sound.mutex);

	if (new_found) {
		c_sound.current_pitch = (sound.beep[sound.in_use].grd_y < 0)
					? sound.beep[sound.in_use].pitch_2
					: sound.beep[sound.in_use].pitch;
		c_sound.random = 0;  	// No randomness on first pitch
		c_sound.fuzz = 0;
		c_sound.half_cycle = pitchToHalfSampleCount(c_sound.current_pitch);
		c_sound.left = (sound.beep[sound.in_use].length * have.freq) / TICK_8049;

		setPitchDuration();
		c_sound.cycle_point = 0;
		c_sound.wave_state = 0;
		c_sound.direction = 1;
		c_sound.w_count = sound.beep[sound.in_use].wrap;
		fuzzAdjust();
	}

	if ((c_sound.left < 0) || (sound.in_use == -1)){
		soundOn = false;
	}
	else {
		do {
			if (c_sound.pitch_left == 0) {
				// Play one note forever
				to_write = total_samples - written;
			}
			else if (c_sound.pitch_left > (total_samples - written)) {
				// Can fill buffer with current note
				to_write = total_samples - written;
				c_sound.pitch_left -= to_write;
				if (c_sound.left) {
					c_sound.left -= to_write;
				}
			}
			else {
				// Need to change note or stop playing
				to_write = c_sound.pitch_left;
				if (c_sound.left) {
					if (c_sound.left > c_sound.pitch_left) {
						c_sound.left -= to_write;
				    	}
					else {
						c_sound.left = -1;
					}
				}
				c_sound.pitch_left = -1;
			}

			populateBuffer(written, to_write, buffer, total_samples);
			written += to_write;

			if (written < total_samples) {
				// Reached the end of the pitch
				// New pitch, or silence?
				if (c_sound.left >= 0) {
					getNewPitch();
					setPitchDuration();
				}
				else {
					silenceBuffer(written, buffer, total_samples);
					written = total_samples;
				}
			}
		}
		while (written < total_samples);
	}
	/* Mix 16-bit QSound audio in stereo */
	qsound_render_mix_s16((int16_t *)stream, total_samples);
	/* Speaker driven by the low level IPC */
	ipc_lle_audio_mix((int16_t *)stream, total_samples);
}


static void getNewPitch() {
	int change = sound.beep[sound.in_use].grd_y;
	unsigned int try_pitch = c_sound.current_pitch;

	if (change) {
		if (change == -8)
		{
			// we cycle through the whole set of pitches
			// this is confirmed on a BBQL
			c_sound.current_pitch = (c_sound.current_pitch + 248) % 0x100;
		}
		else {
			// Now have -7 to +7
			try_pitch += change * c_sound.direction;
			try_pitch &= 0xff;

			if ((try_pitch > sound.beep[sound.in_use].pitch) &&
				(try_pitch < sound.beep[sound.in_use].pitch_2)) {
				// Pitch in range
				c_sound.current_pitch = try_pitch;
			}
			else {
				// Reached the end of the sequence - are we wrapping?
				if (c_sound.w_count > 0) {
					// We are not so go back to the original pitch
					c_sound.current_pitch = ((change * c_sound.direction) < 0)
					? sound.beep[sound.in_use].pitch_2
					: sound.beep[sound.in_use].pitch;

					if (c_sound.w_count != 15) {
						--c_sound.w_count;
					}
				}
				else {
					// Use the pitch we have calculated
					c_sound.current_pitch = try_pitch;
					c_sound.w_count = sound.beep[sound.in_use].wrap;
					c_sound.direction *= -1;
				}
			}
		}
	}
	randomAdjust();
	c_sound.half_cycle = pitchToHalfSampleCount(c_sound.current_pitch +
							c_sound.random +
							c_sound.fuzz);

	// Emulate the BBQL "click"
	c_sound.cycle_point =
		((c_sound.cycle_point + 1) < c_sound.half_cycle)
		? c_sound.cycle_point + 1 : c_sound.cycle_point - 1;
}

/*
 * Fuzz adjust is called whenever the wave_state changes
 */
static void fuzzAdjust() {

	if (sound.beep[sound.in_use].fuzz > 7) {
		int val = (sound.beep[sound.in_use].fuzz - 7);
		c_sound.fuzz = rand() % (0x1 << val);
		c_sound.half_cycle =
		 pitchToHalfSampleCount(c_sound.current_pitch +
					c_sound.random +
					c_sound.fuzz);
	}
	else {
		c_sound.fuzz = 0;
	}
}

/*
 * Random adjust is called whenever a pich change is evaluated
 */
static void randomAdjust()
{
	if (sound.beep[sound.in_use].random > 7) {
		int val = (sound.beep[sound.in_use].random - 7);
		c_sound.random = rand() % (0x1 << val);

	}
	else {
		c_sound.random = 0;
	}
}

static void setPitchDuration()
{
	c_sound.pitch_left = (sound.beep[sound.in_use].grd_x * have.freq) / TICK_8049;

	// Bound pitch_left, if it is bigger than left
	if (c_sound.left) {
		if (c_sound.pitch_left) {
			c_sound.pitch_left = (c_sound.pitch_left > c_sound.left)
						? c_sound.left : c_sound.pitch_left;
		}
		else {
			c_sound.pitch_left = c_sound.left;
		}
	}
}

/*
 * The number of samples in one *half cycle* for a given QL pich value
 */
static int pitchToHalfSampleCount(int pitch)
{
	// Correct for off by 1 in ROM
	pitch = (pitch + 255) % 256;

	float b = pitch + 10.6;

	return (int)((have.freq * b / TICK_8049) + 0.5f);
}

static void populateBuffer(int start, int samples, Sint16* buffer, int len)
{
	if (!c_sound.wave_state){
		c_sound.wave_state = -1;
		fuzzAdjust();
		c_sound.cycle_point = 0;
	}
	int buffer_pos = start;

	while (buffer_pos < (samples + start)) {
		Sint16 val = (Sint16)(speaker_peak * c_sound.wave_state);
		// Write beeper sample to both channels (Left and Right)
		buffer[buffer_pos * 2]     = val;
		buffer[buffer_pos * 2 + 1] = val;
		buffer_pos++;
		++c_sound.cycle_point;

		if (c_sound.cycle_point >= (c_sound.half_cycle)) {
			c_sound.wave_state *= -1;
			fuzzAdjust();
			c_sound.cycle_point = 0;
		}
	}
}

static void silenceBuffer(int start, Sint16* buffer, int len)
{
	int buffer_pos = start;
	while (buffer_pos < len) {
		buffer[buffer_pos * 2]     = 0;
		buffer[buffer_pos * 2 + 1] = 0;
		buffer_pos++;
	}
	c_sound.wave_state = 0;
	c_sound.cycle_point = 0;
}