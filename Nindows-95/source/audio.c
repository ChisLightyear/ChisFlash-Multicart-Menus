#include <gba_dma.h>
#include <gba_interrupt.h>
#include <gba_sound.h>
#include <gba_timers.h>
#include <string.h>

#include "adpcm.h"
#include "audio.h"
#include "w95_back_adpcm.h"
#include "w95_confirm_adpcm.h"
#include "w95_error_adpcm.h"
#include "w95_move_adpcm.h"
#include "w95_start_adpcm.h"
#include "w95_startup_adpcm.h"

/* 10922.67 Hz: 16777216 / (0x10000 - 0xFA00) = 10922.67 */
#define AUDIO_UI_RATE_RELOAD      0xFA00
/* 8192 Hz: 16777216 / (0x10000 - 0xF800) = 8192 */
#define AUDIO_STARTUP_RATE_RELOAD 0xF800

#define AUDIO_UI_BUFFER_SIZE      4096
#define AUDIO_STARTUP_BUFFER_SIZE 32768
#define AUDIO_END_PADDING         64
#define AUDIO_VOLUME_DIVISOR      128

typedef struct AudioSample_
{
	const u8 *data;
	u16 length;
} AudioSample;

static const AudioSample sEffects[UI_SOUND_COUNT] = {
	{ w95_move_adpcm,    w95_move_adpcm_size },
	{ w95_confirm_adpcm, w95_confirm_adpcm_size },
	{ w95_start_adpcm,   w95_start_adpcm_size },
	{ w95_back_adpcm,    w95_back_adpcm_size },
	{ w95_error_adpcm,   w95_error_adpcm_size }
};

EWRAM_BSS static s8 sPlaybackBuffer[AUDIO_UI_BUFFER_SIZE] ALIGN(4);
EWRAM_BSS static s8 sStartupBuffer[AUDIO_STARTUP_BUFFER_SIZE] ALIGN(4);
static volatile BOOL sAudioReady;
static BOOL sEffectsEnabled = TRUE;

static void AudioStopPlayback(void)
{
	REG_TM0CNT_H = 0;
	REG_TM1CNT_H = 0;
	REG_DMA1CNT = 0;
	REG_DMA2CNT = 0;
	REG_SOUNDCNT_H = SNDA_VOL_100 | SNDA_R_ENABLE | SNDA_L_ENABLE | SNDA_RESET_FIFO;
	REG_IF = IRQ_TIMER1;
}

static void AudioTimerInterrupt(void)
{
	AudioStopPlayback();
}

static void AudioStartDma(const s8 *buffer, u32 length, u16 rate_reload)
{
	u16 ime = REG_IME;
	REG_IME = 0;
	AudioStopPlayback();

	REG_SOUNDCNT_X = SNDSTAT_ENABLE;
	REG_SOUNDCNT_H = SNDA_VOL_100 | SNDA_R_ENABLE | SNDA_L_ENABLE | SNDA_RESET_FIFO;
	REG_DMA1SAD = (u32)buffer;
	REG_DMA1DAD = (u32)&REG_FIFO_A;
	REG_DMA1CNT = DMA_DST_FIXED | DMA_SRC_INC | DMA_REPEAT | DMA32 | DMA_SPECIAL | DMA_ENABLE;
	REG_TM1CNT_L = (u16)(0x10000 - (u16)length);
	REG_TM1CNT_H = TIMER_COUNT | TIMER_IRQ | TIMER_START;
	REG_TM0CNT_L = rate_reload;
	REG_TM0CNT_H = TIMER_START;
	REG_IME = ime;
}

static void AudioPlaySample(const AudioSample *sample, u8 volume)
{
	u32 max_samples = AUDIO_UI_BUFFER_SIZE - AUDIO_END_PADDING;
	u32 decoded = AdpcmDecodeToS8(sample->data, sample->length, sPlaybackBuffer, max_samples);
	if (decoded == 0) return;
	if (volume < AUDIO_VOLUME_DIVISOR)
	{
		for (u32 i = 0; i < decoded; i++)
		{
			s16 value = sPlaybackBuffer[i];
			sPlaybackBuffer[i] = (s8)((value * volume) / AUDIO_VOLUME_DIVISOR);
		}
	}
	memset(sPlaybackBuffer + decoded, 0, AUDIO_END_PADDING);
	AudioStartDma(sPlaybackBuffer, decoded + AUDIO_END_PADDING, AUDIO_UI_RATE_RELOAD);
}

void AudioInitialize(void)
{
	AudioStopPlayback();
	REG_SOUNDCNT_X = SNDSTAT_ENABLE;
	irqSet(IRQ_TIMER1, AudioTimerInterrupt);
	irqEnable(IRQ_TIMER1);
	sAudioReady = TRUE;
}

void AudioShutdown(void)
{
	if (!sAudioReady) return;
	sAudioReady = FALSE;
	irqDisable(IRQ_TIMER1);
	AudioStopPlayback();
	REG_SOUNDCNT_H = 0;
	REG_SOUNDCNT_X = 0;
}

void AudioVBlank(void)
{
}

void AudioFrame(void)
{
}

void AudioPlay(UiSound sound)
{
	if (!sAudioReady || !sEffectsEnabled || sound >= UI_SOUND_COUNT) return;
	AudioPlaySample(&sEffects[sound], 128);
}

void AudioPlayMove(BOOL repeated)
{
	if (!sAudioReady || !sEffectsEnabled) return;
	AudioPlaySample(&sEffects[UI_SOUND_MOVE], repeated ? 78 : 112);
}

void AudioPlayStartupChime(void)
{
	if (!sAudioReady || !sEffectsEnabled) return;
	u32 max_samples = AUDIO_STARTUP_BUFFER_SIZE - AUDIO_END_PADDING;
	u32 decoded = AdpcmDecodeToS8(w95_startup_adpcm, w95_startup_adpcm_size, sStartupBuffer, max_samples);
	if (decoded == 0) return;
	memset(sStartupBuffer + decoded, 0, AUDIO_END_PADDING);
	AudioStartDma(sStartupBuffer, decoded + AUDIO_END_PADDING, AUDIO_STARTUP_RATE_RELOAD);
}

void AudioSetEnabled(BOOL enabled)
{
	sEffectsEnabled = enabled;
	if (!enabled && sAudioReady) AudioStopPlayback();
}

BOOL AudioIsEnabled(void)
{
	return sEffectsEnabled;
}
