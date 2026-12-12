#pragma once
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
// Kind: 1 move, 2/3 button down/up, 4 wheel, 5/6 virtual key down/up, 7 release all.
// Mouse coordinates are fractions of the captured image (0..65535).
typedef struct {
    uint16_t kind, x, y, value;
} StreamInput;
void seamless_share_window(uint64_t window, uint32_t pid);
int seamless_stop_stream(void);
void stream_watch(void);
void *stream_source(uint64_t window, uint32_t pid);
int stream_frame(void *s, uint8_t *jpeg, int capacity);
void stream_control(void *s, const StreamInput *event);
void stream_source_close(void *s);
void *stream_view(void);
int stream_present(void *v, const uint8_t *jpeg, int count, StreamInput *events, int capacity);
void stream_view_close(void *v);
typedef struct AudioRoute AudioRoute;
AudioRoute *stream_audio_open(uint32_t pid);
int stream_audio_read(AudioRoute *route, uint8_t *pcm, int capacity, int *rate);
void stream_audio_close(AudioRoute *route);
void *stream_speaker(void);
void stream_play(void *speaker, const uint8_t *pcm, int bytes, int rate);
void stream_speaker_close(void *speaker);
#ifdef __cplusplus
}
#endif
