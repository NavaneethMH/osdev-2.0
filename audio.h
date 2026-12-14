#ifndef TINYOS_AUDIO_H
#define TINYOS_AUDIO_H

void audio_initialize(void);
int audio_play_tone(unsigned int frequency_hz, unsigned int duration_ticks);
int audio_play_demo(void);
void audio_stop(void);

#endif
