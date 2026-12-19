/* audio.h — Native kernel PCM playback interface.
 *
 * The first backend is Intel HDA. Callers supply signed 16-bit interleaved
 * stereo samples at 48 kHz. Playback copies the samples into driver-owned DMA
 * memory and waits for completion. The caller retains ownership of its data.
 */
#ifndef HELIX_AUDIO_H
#define HELIX_AUDIO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Discover the controller and codec, configure a direct analog output route,
 * and play frames of PCM. Returns false on unsupported hardware, invalid input,
 * allocation failure, timeout, or a concurrent playback request. Call from
 * kernel thread context after the scheduler and clock have started. */
bool audio_play_pcm(const int16_t *samples, size_t frames);

#endif
