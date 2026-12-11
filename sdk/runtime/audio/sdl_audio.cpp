// mixer output through SDL3's audio device
#include <SDL3/SDL.h>

#include <thread>
#include <vector>

#include "audio/audio.h"
#include "core/log.h"

namespace audio {

void StartOutput(std::function<void(float*, uint32_t)> render) {
    std::thread([render] {
        SDL_AudioSpec spec{};
        spec.format = SDL_AUDIO_F32;
        spec.channels = 2;
        spec.freq = int(kRate);
        SDL_AudioStream* stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        if (!stream) {
            LOGE("audio: %s, no sound", SDL_GetError());
            return;
        }
        SDL_ResumeAudioDevice(SDL_GetAudioStreamDevice(stream));
        constexpr uint32_t kFrames = kRate / 100;  // 10 ms a buffer, as XAudio2 had it
        constexpr uint64_t kMinQueued = kFrames * 2;
        constexpr uint64_t kMaxQueued = kFrames * 8;
        std::vector<float> buf(kFrames * 2);
        for (;;) {
            // keep a few buffers ahead of the device, no more: a long queue would delay the effects
            while (uint64_t(SDL_GetAudioStreamQueued(stream)) > kMaxQueued * 2 * sizeof(float)) SDL_Delay(2);
            render(buf.data(), kFrames);
            SDL_PutAudioStreamData(stream, buf.data(), int(buf.size() * sizeof(float)));
            if (uint64_t(SDL_GetAudioStreamQueued(stream)) < kMinQueued * 2 * sizeof(float)) SDL_Delay(2);
        }
    }).detach();
}

}  // namespace audio
