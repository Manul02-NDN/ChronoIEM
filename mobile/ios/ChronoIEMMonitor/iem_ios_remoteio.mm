/*
 * ChronoIEM v2.1 — Native iOS RemoteIO (32/64-smp Direct-in-Callback) Audio Engine
 * Official Apple AudioToolbox + AVFAudio APIs only (0 third-party SDKs, 0 private symbols).
 * Strictly rt_alloc == 0 inside RemoteIO render callback.
 * 100% Sovereign MIT License. Copyright (c) 2026 ChronoIEM / LanVid Contributors.
 */
#include "chrono_iem/chrono_iem_c_api.h"

#ifdef __APPLE__
#import <AVFAudio/AVFAudio.h>
#import <AudioToolbox/AudioToolbox.h>
#include <algorithm>
#include <atomic>

namespace chrono::iem::ios {

struct IosRemoteIoEngine {
    AudioComponentInstance au = nullptr;
    ChronoIemClientHandle *client = nullptr;
    static constexpr uint32_t kMaxFrames = 512u;
    float tmp_l[kMaxFrames]{};
    float tmp_r[kMaxFrames]{};

    static OSStatus render_cb(void *inRefCon, AudioUnitRenderActionFlags *,
                              const AudioTimeStamp *, UInt32, UInt32 inNumberFrames,
                              AudioBufferList *ioData) {
        auto *self = static_cast<IosRemoteIoEngine *>(inRefCon);
        if (!self || !self->client || !ioData || ioData->mNumberBuffers < 2) return noErr;
        float *out_l = static_cast<float *>(ioData->mBuffers[0].mData);
        float *out_r = static_cast<float *>(ioData->mBuffers[1].mData);
        if (out_l && out_r) {
            chrono_iem_client_render_audio_rt(self->client, out_l, out_r, inNumberFrames);
        }
        return noErr;
    }

    bool start(ChronoIemClientHandle *c) {
        client = c;
        AVAudioSession *session = [AVAudioSession sharedInstance];
        NSError *err = nil;
        [session setCategory:AVAudioSessionCategoryPlayback
                        mode:AVAudioSessionModeMeasurement
                     options:0
                       error:&err];
        [session setPreferredSampleRate:48000.0 error:&err];
        /* Request 32-sample (0.67 ms) IO buffer; iOS automatically accepts 32 or 64 samples */
        [session setPreferredIOBufferDuration:0.00067 error:&err];
        [session setActive:YES error:&err];

        const float hw_ms = static_cast<float>((session.outputLatency + session.IOBufferDuration) * 1000.0);
        chrono_iem_client_set_dac_hw_ms(client, hw_ms);

        /* Detect Bluetooth A2DP / LE warning */
        bool bt = false;
        for (AVAudioSessionPortDescription *p in session.currentRoute.outputs) {
            if ([p.portType isEqualToString:AVAudioSessionPortBluetoothA2DP] ||
                [p.portType isEqualToString:AVAudioSessionPortBluetoothLE]) {
                bt = true;
            }
        }
        chrono_iem_client_set_headphone_status(client, bt ? CMON2_HP_BLUETOOTH_WARN : CMON2_HP_WIRED_LOWLAT);

        AudioComponentDescription desc{};
        desc.componentType         = kAudioUnitType_Output;
        desc.componentSubType      = kAudioUnitSubType_RemoteIO;
        desc.componentManufacturer = kAudioUnitManufacturer_Apple;
        AudioComponent comp = AudioComponentFindNext(nullptr, &desc);
        if (!comp || AudioComponentInstanceNew(comp, &au) != noErr) return false;

        AudioStreamBasicDescription asbd{};
        asbd.mSampleRate       = 48000.0;
        asbd.mFormatID         = kAudioFormatLinearPCM;
        asbd.mFormatFlags      = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked | kAudioFormatFlagIsNonInterleaved;
        asbd.mFramesPerPacket  = 1;
        asbd.mChannelsPerFrame = 2;
        asbd.mBitsPerChannel   = 32;
        asbd.mBytesPerFrame    = 4;
        asbd.mBytesPerPacket   = 4;
        AudioUnitSetProperty(au, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &asbd, sizeof(asbd));

        AURenderCallbackStruct cb{ render_cb, this };
        AudioUnitSetProperty(au, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &cb, sizeof(cb));
        AudioUnitInitialize(au);
        return AudioOutputUnitStart(au) == noErr;
    }

    void stop() {
        if (au) {
            AudioOutputUnitStop(au);
            AudioUnitUninitialize(au);
            AudioComponentInstanceDispose(au);
            au = nullptr;
        }
    }
};

} /* namespace chrono::iem::ios */
#endif
