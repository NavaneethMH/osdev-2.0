#include "audio.h"

#include "timer.h"

#define PIT_COMMAND_PORT 0x43U
#define PIT_CHANNEL2_PORT 0x42U
#define PC_SPEAKER_PORT 0x61U
#define PIT_CHANNEL2_SQUARE_WAVE 0xB6U
#define PIT_INPUT_FREQUENCY 1193182U
#define AUDIO_MIN_FREQUENCY 37U
#define AUDIO_MAX_FREQUENCY 20000U
#define AUDIO_NOTE_TICKS 8U
#define AUDIO_PAUSE_TICKS 4U

static int audio_ready;

static unsigned char inb(unsigned short port)
{
    unsigned char value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static void outb(unsigned short port, unsigned char value)
{
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static void wait_ticks(unsigned int duration_ticks)
{
    unsigned int start = timer_ticks();
    while ((unsigned int)(timer_ticks() - start) < duration_ticks) {
        __asm__ volatile ("hlt");
    }
}

void audio_initialize(void)
{
    audio_ready = 1;
    audio_stop();
}

int audio_play_tone(unsigned int frequency_hz, unsigned int duration_ticks)
{
    if (!audio_ready || frequency_hz < AUDIO_MIN_FREQUENCY ||
        frequency_hz > AUDIO_MAX_FREQUENCY || duration_ticks == 0U) {
        return 0;
    }
    unsigned int divisor = PIT_INPUT_FREQUENCY / frequency_hz;
    unsigned char speaker = inb(PC_SPEAKER_PORT);
    outb(PIT_COMMAND_PORT, PIT_CHANNEL2_SQUARE_WAVE);
    outb(PIT_CHANNEL2_PORT, (unsigned char)(divisor & 0xFFU));
    outb(PIT_CHANNEL2_PORT, (unsigned char)((divisor >> 8) & 0xFFU));
    outb(PC_SPEAKER_PORT, (unsigned char)(speaker | 0x03U));
    wait_ticks(duration_ticks);
    audio_stop();
    return 1;
}

int audio_play_demo(void)
{
    static const unsigned int notes[] = {
        440U, 554U, 659U, 880U, 659U, 554U, 440U
    };
    if (!audio_ready) return 0;
    for (unsigned int i = 0U; i < sizeof(notes) / sizeof(notes[0]); ++i) {
        if (!audio_play_tone(notes[i], AUDIO_NOTE_TICKS)) {
            audio_stop();
            return 0;
        }
        if (i + 1U < sizeof(notes) / sizeof(notes[0])) {
            wait_ticks(AUDIO_PAUSE_TICKS);
        }
    }
    audio_stop();
    return 1;
}

void audio_stop(void)
{
    unsigned char speaker = inb(PC_SPEAKER_PORT);
    outb(PC_SPEAKER_PORT, (unsigned char)(speaker & (unsigned char)~0x03U));
}
