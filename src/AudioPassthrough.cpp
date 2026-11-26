#include "AudioPassthrough.h"

#include <algorithm>
#include <cstring>

namespace ultracap {
namespace {

bool isDefaultName(const std::string& name) {
    return name.empty() || name == "auto" || name == "default";
}

} // namespace

AudioPassthrough::~AudioPassthrough() {
    stop();
}

std::vector<std::string> AudioPassthrough::devices(bool recording) {
    std::vector<std::string> result;
    int count = 0;
    SDL_AudioDeviceID* ids = recording ? SDL_GetAudioRecordingDevices(&count)
                                       : SDL_GetAudioPlaybackDevices(&count);
    if (!ids) return result;
    for (int i = 0; i < count; ++i) {
        const char* name = SDL_GetAudioDeviceName(ids[i]);
        if (name) result.emplace_back(name);
    }
    SDL_free(ids);
    return result;
}

SDL_AudioDeviceID AudioPassthrough::findDevice(bool recording, const std::string& name) {
    if (isDefaultName(name)) {
        return recording ? SDL_AUDIO_DEVICE_DEFAULT_RECORDING
                         : SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    }

    int count = 0;
    SDL_AudioDeviceID* ids = recording ? SDL_GetAudioRecordingDevices(&count)
                                       : SDL_GetAudioPlaybackDevices(&count);
    if (!ids) {
        return recording ? SDL_AUDIO_DEVICE_DEFAULT_RECORDING
                         : SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    }

    SDL_AudioDeviceID chosen = recording ? SDL_AUDIO_DEVICE_DEFAULT_RECORDING
                                         : SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    for (int i = 0; i < count; ++i) {
        const char* deviceName = SDL_GetAudioDeviceName(ids[i]);
        if (!deviceName) continue;
        if (name == deviceName) {
            chosen = ids[i];
            break;
        }
        if (chosen == (recording ? SDL_AUDIO_DEVICE_DEFAULT_RECORDING
                                 : SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK) &&
            std::string(deviceName).find(name) != std::string::npos) {
            chosen = ids[i];
        }
    }
    SDL_free(ids);
    return chosen;
}

bool AudioPassthrough::start(const Config& config, std::string* error) {
    stop();
    if (!config.audioEnabled) return true;

    SDL_AudioSpec spec{};
    spec.format = SDL_AUDIO_S16;
    spec.channels = 2;
    spec.freq = 48000;

    m_input = SDL_OpenAudioDeviceStream(findDevice(true, config.audioInput), &spec, nullptr, this);
    if (!m_input) {
        if (error) *error = std::string("Cannot open capture-card audio: ") + SDL_GetError();
        stop();
        return false;
    }

    m_output = SDL_OpenAudioDeviceStream(findDevice(false, config.audioOutput), &spec,
                                         playbackCallback, this);
    if (!m_output) {
        if (error) *error = std::string("Cannot open audio output: ") + SDL_GetError();
        stop();
        return false;
    }

    if (!SDL_SetAudioStreamPutCallback(m_input, capturedCallback, this)) {
        if (error) *error = std::string("Cannot set audio capture callback: ") + SDL_GetError();
        stop();
        return false;
    }

    SDL_AudioSpec inputFormat{};
    SDL_AudioSpec outputFormat{};
    SDL_GetAudioStreamFormat(m_input, &inputFormat, nullptr);
    SDL_GetAudioStreamFormat(m_output, &outputFormat, nullptr);
    const int frequency = inputFormat.freq > 0 ? inputFormat.freq : 48000;
    const int channels = inputFormat.channels > 0 ? inputFormat.channels : 2;
    m_bytesPerMs = std::max(1, frequency * channels * 2 / 1000);
    setDelayMs(config.audioDelayMs);
    setVolume(config.volume, config.muted);

    SDL_ResumeAudioStreamDevice(m_input);
    SDL_ResumeAudioStreamDevice(m_output);
    m_active = true;
    return true;
}

void AudioPassthrough::stop() {
    m_active = false;
    if (m_output) {
        SDL_DestroyAudioStream(m_output);
        m_output = nullptr;
    }
    if (m_input) {
        SDL_DestroyAudioStream(m_input);
        m_input = nullptr;
    }
}

void AudioPassthrough::setVolume(float volume, bool muted) {
    m_volume.store(volume, std::memory_order_relaxed);
    m_muted.store(muted, std::memory_order_relaxed);
}

void AudioPassthrough::setDelayMs(int milliseconds) {
    m_delayBytes = static_cast<uint64_t>(std::max(0, milliseconds) * m_bytesPerMs);
}

int AudioPassthrough::bufferedMs() const {
    if (m_bytesPerMs <= 0) return 0;
    const uint64_t bytes = m_ring.available();
    return static_cast<int>(std::min<uint64_t>(bytes / m_bytesPerMs, 10000));
}

void AudioPassthrough::capturedCallback(void* userdata, SDL_AudioStream* stream,
                                        int, int) {
    auto* self = static_cast<AudioPassthrough*>(userdata);
    if (!self) return;
    uint8_t chunk[8192];
    while (true) {
        const int available = SDL_GetAudioStreamAvailable(stream);
        if (available <= 0) break;
        const int length = std::min(available, static_cast<int>(sizeof(chunk)));
        const int read = SDL_GetAudioStreamData(stream, chunk, length);
        if (read <= 0) break;
        self->m_ring.write(chunk, static_cast<size_t>(read));
    }
}

void AudioPassthrough::playbackCallback(void* userdata, SDL_AudioStream* stream,
                                        int additionalAmount, int) {
    auto* self = static_cast<AudioPassthrough*>(userdata);
    if (!self || additionalAmount <= 0) return;

    const bool muted = self->m_muted.load(std::memory_order_relaxed);
    const float gain = muted ? 0.0f : self->m_volume.load(std::memory_order_relaxed);
    const uint64_t delay = self->m_delayBytes;

    uint8_t chunk[8192];
    int remaining = additionalAmount;
    while (remaining > 0) {
        const int length = std::min(remaining, static_cast<int>(sizeof(chunk)));
        const uint64_t available = self->m_ring.available();
        if (available <= delay) {
            std::memset(chunk, 0, static_cast<size_t>(length));
            SDL_PutAudioStreamData(stream, chunk, length);
            remaining -= length;
            continue;
        }

        const size_t readable = static_cast<size_t>(
            std::min<uint64_t>(static_cast<uint64_t>(length), available - delay));
        const size_t read = self->m_ring.read(chunk, readable);
        if (read < static_cast<size_t>(length)) {
            std::memset(chunk + read, 0, static_cast<size_t>(length) - read);
        }

        if (gain != 1.0f) {
            auto* samples = reinterpret_cast<int16_t*>(chunk);
            const size_t sampleCount = static_cast<size_t>(length) / sizeof(int16_t);
            for (size_t i = 0; i < sampleCount; ++i) {
                const int value = static_cast<int>(samples[i] * gain);
                samples[i] = static_cast<int16_t>(std::clamp(value, -32768, 32767));
            }
        }
        SDL_PutAudioStreamData(stream, chunk, length);
        remaining -= length;
    }
}

} // namespace ultracap
