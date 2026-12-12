#import <Foundation/Foundation.h>
#import <CoreAudio/CoreAudio.h>
#import <CoreAudio/AudioHardwareTapping.h>
#import <CoreAudio/CATapDescription.h>
#import <AudioToolbox/AudioToolbox.h>
#include <libproc.h>
#include <pthread.h>
#include "window_stream.h"
struct AudioRoute {
    AudioObjectID tap, aggregate;
    AudioDeviceIOProcID io;
    pthread_mutex_t lock;
    int rate, bytes;
    int16_t samples[48000];
};
static BOOL descendant(pid_t pid, pid_t root) {
    for (int depth = 0; pid > 1 && depth < 16; depth++) {
        if (pid == root)
            return YES;
        struct proc_bsdinfo info;
        if (proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &info, sizeof(info)) != sizeof(info))
            break;
        pid = info.pbi_ppid;
    }
    return NO;
}
static NSArray *audioProcesses(pid_t root) {
    AudioObjectPropertyAddress addr = {kAudioHardwarePropertyProcessObjectList,
                                       kAudioObjectPropertyScopeGlobal, 0};
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &addr, 0, NULL, &size) || !size)
        return @[];
    NSMutableData *data = [NSMutableData dataWithLength:size];
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &addr, 0, NULL, &size,
                                   data.mutableBytes))
        return @[];
    AudioObjectID *ids = data.mutableBytes;
    NSMutableArray *found = [NSMutableArray array];
    addr.mSelector = kAudioProcessPropertyPID;
    for (unsigned i = 0; i < size / sizeof(*ids); i++) {
        pid_t pid = 0;
        UInt32 len = sizeof(pid);
        if (!AudioObjectGetPropertyData(ids[i], &addr, 0, NULL, &len, &pid) &&
            descendant(pid, root))
            [found addObject:@(ids[i])];
    }
    return found;
}
int stream_audio_available(uint32_t pid) {
    @autoreleasepool {
        if (@available(macOS 14.2, *))
            return audioProcesses(pid).count != 0;
        return -1;
    }
}
AudioRoute *stream_audio_open(uint32_t pid) {
    @autoreleasepool {
        if (@available(macOS 14.2, *)) {
            NSArray *processes = audioProcesses(pid);
            if (!processes.count)
                return NULL;
            CATapDescription *desc =
                [[CATapDescription alloc] initStereoMixdownOfProcesses:processes];
            desc.privateTap = YES;
            desc.muteBehavior = CATapMutedWhenTapped;
            desc.name = @"Seamless";
            AudioRoute *s = calloc(1, sizeof(*s));
            if (!s)
                return NULL;
            pthread_mutex_init(&s->lock, NULL);
            if (AudioHardwareCreateProcessTap(desc, &s->tap))
                goto failed;
            {
                NSDictionary *cfg = @{
                    @kAudioAggregateDeviceNameKey : @"Seamless Audio",
                    @kAudioAggregateDeviceUIDKey : NSUUID.UUID.UUIDString,
                    @kAudioAggregateDeviceIsPrivateKey : @YES,
                    @kAudioAggregateDeviceTapListKey : @[
                        @{@kAudioSubTapUIDKey : desc.UUID.UUIDString}
                    ],
                    @kAudioAggregateDeviceTapAutoStartKey : @YES
                };
                if (AudioHardwareCreateAggregateDevice((__bridge CFDictionaryRef)cfg,
                                                       &s->aggregate))
                    goto failed;
                AudioStreamBasicDescription fmt = {0};
                UInt32 len = sizeof(fmt);
                AudioObjectPropertyAddress addr = {kAudioDevicePropertyStreamFormat,
                                                   kAudioDevicePropertyScopeInput, 0};
                if (AudioObjectGetPropertyData(s->aggregate, &addr, 0, NULL, &len, &fmt) ||
                    fmt.mFormatID != kAudioFormatLinearPCM ||
                    !(fmt.mFormatFlags & kAudioFormatFlagIsFloat) || fmt.mBitsPerChannel != 32 ||
                    fmt.mChannelsPerFrame != 2 || fmt.mSampleRate < 8000 ||
                    fmt.mSampleRate > 192000)
                    goto failed;
                s->rate = lrint(fmt.mSampleRate);
                if (AudioDeviceCreateIOProcIDWithBlock(
                        &s->io, s->aggregate, NULL,
                        ^(const AudioTimeStamp *now, const AudioBufferList *in,
                          const AudioTimeStamp *at, AudioBufferList *out,
                          const AudioTimeStamp *outAt) {
                          if (!in || !in->mNumberBuffers || !in->mBuffers[0].mData)
                              return;
                          int channels = in->mBuffers[0].mNumberChannels;
                          if (channels != 2 &&
                              !(channels == 1 && in->mNumberBuffers >= 2 && in->mBuffers[1].mData))
                              return;
                          const float *left = in->mBuffers[0].mData,
                                      *right = channels == 2 ? left + 1 : in->mBuffers[1].mData;
                          int frames = in->mBuffers[0].mDataByteSize / (4 * channels);
                          if (channels == 1)
                              frames = MIN(frames, (int)in->mBuffers[1].mDataByteSize / 4);
                          if (frames <= 0 || frames > 24000 || pthread_mutex_trylock(&s->lock))
                              return;
                          if (s->bytes + 4 * frames > sizeof(s->samples))
                              s->bytes = 0;
                          int16_t *dst = s->samples + s->bytes / 2;
                          for (int i = 0; i < frames; i++) {
                              *dst++ = lrintf(fmaxf(-1, fminf(1, left[i * channels])) * 32767);
                              *dst++ = lrintf(fmaxf(-1, fminf(1, right[i * channels])) * 32767);
                          }
                          s->bytes += 4 * frames;
                          pthread_mutex_unlock(&s->lock);
                        }) ||
                    AudioDeviceStart(s->aggregate, s->io))
                    goto failed;
                return s;
            }
        failed:
            stream_audio_close(s);
        }
        return NULL;
    }
}
int stream_audio_read(AudioRoute *s, uint8_t *pcm, int cap, int *rate) {
    pthread_mutex_lock(&s->lock);
    int n = MIN(cap, s->bytes);
    memcpy(pcm, s->samples, n);
    s->bytes = 0;
    *rate = s->rate;
    pthread_mutex_unlock(&s->lock);
    return n;
}
void stream_audio_close(AudioRoute *s) {
    if (s->io) {
        AudioDeviceStop(s->aggregate, s->io);
        AudioDeviceDestroyIOProcID(s->aggregate, s->io);
    }
    if (s->aggregate)
        AudioHardwareDestroyAggregateDevice(s->aggregate);
    if (@available(macOS 14.2, *)) {
        if (s->tap)
            AudioHardwareDestroyProcessTap(s->tap);
    }
    pthread_mutex_destroy(&s->lock);
    free(s);
}
typedef struct {
    AudioQueueRef queue;
    int rate;
    int pending;
} Speaker;
static void played(void *user, AudioQueueRef q, AudioQueueBufferRef b) {
    Speaker *s = user;
    AudioQueueFreeBuffer(q, b);
    __atomic_sub_fetch(&s->pending, 1, __ATOMIC_RELAXED);
}
void *stream_speaker(void) {
    AudioObjectID output = 0;
    UInt32 len = sizeof(output);
    AudioObjectPropertyAddress addr = {kAudioHardwarePropertyDefaultOutputDevice,
                                       kAudioObjectPropertyScopeGlobal, 0};
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &addr, 0, NULL, &len, &output) ||
        !output)
        return NULL;
    return calloc(1, sizeof(Speaker));
}
void stream_play(void *raw, const uint8_t *pcm, int n, int rate) {
    Speaker *s = raw;
    if (!s->queue || rate != s->rate) {
        if (s->queue) {
            AudioQueueDispose(s->queue, true);
            s->queue = NULL;
        }
        s->rate = rate;
        s->pending = 0;
        AudioStreamBasicDescription fmt = {rate,
                                           kAudioFormatLinearPCM,
                                           kAudioFormatFlagIsSignedInteger |
                                               kAudioFormatFlagIsPacked,
                                           4,
                                           1,
                                           4,
                                           2,
                                           16,
                                           0};
        if (AudioQueueNewOutput(&fmt, played, s, NULL, NULL, 0, &s->queue))
            return;
        AudioQueueStart(s->queue, NULL);
    }
    if (__atomic_load_n(&s->pending, __ATOMIC_RELAXED) >= 5)
        return;
    AudioQueueBufferRef buf = NULL;
    if (AudioQueueAllocateBuffer(s->queue, n, &buf))
        return;
    memcpy(buf->mAudioData, pcm, n);
    buf->mAudioDataByteSize = n;
    __atomic_add_fetch(&s->pending, 1, __ATOMIC_RELAXED);
    if (AudioQueueEnqueueBuffer(s->queue, buf, 0, NULL)) {
        played(s, s->queue, buf);
    }
}
void stream_speaker_close(void *raw) {
    Speaker *s = raw;
    if (s->queue)
        AudioQueueDispose(s->queue, true);
    free(s);
}
