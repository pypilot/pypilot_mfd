/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include "platform.h"
#include "settings.h"
#include "buzzer.h"
#ifdef LINUX_AUDIO_SDL2
#include <SDL.h>
#endif

namespace {
std::atomic<int> frequency{0}, pattern{0}, volume{0};
std::atomic<int64_t> deadline{0};
#ifdef LINUX_AUDIO_SDL2
SDL_AudioDeviceID device;
bool initialized, failed;
double phase;
constexpr int sample_rate = 48000;
void audio_callback(void *, Uint8 *bytes, int length)
{
    auto *samples = reinterpret_cast<float *>(bytes);
    const int count = length / sizeof(float);
    const int hz = frequency.load(), mode = pattern.load();
    const int64_t now = esp_timer_get_time(), end = deadline.load();
    const float amplitude = 0.2f * volume.load() / 10;
    for (int i = 0; i < count; ++i) {
        const int64_t t = now + int64_t(i) * 1000000 / sample_rate;
        const int ms = t / 1000;
        bool active = t < end && hz > 0;
        if (mode == 1 && ms % 400 > 200) active = false;
        if (mode == 2 && ms % 600 > 200) active = false;
        if (mode == 3 && ms % 300 > 100) active = false;
        // A short release ramp reduces clicks at the end of a beep.
        float envelope = std::clamp(float(end - t) / 3000, 0.0f, 1.0f);
        samples[i] = active ? amplitude * envelope * std::sin(phase) : 0;
        phase += 2 * 3.14159265358979323846 * hz / sample_rate;
        if (phase >= 2 * 3.14159265358979323846) phase -= 2 * 3.14159265358979323846;
    }
}
#endif
}

void linux_audio_setup()
{
    if (!host_options.sound) return;
#ifdef LINUX_AUDIO_SDL2
    if (device || failed) return;
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) == 0) {
        initialized = true;
        SDL_AudioSpec wanted{}, obtained{};
        wanted.freq = sample_rate;
        wanted.format = AUDIO_F32SYS;
        wanted.channels = 1;
        wanted.samples = 512;
        wanted.callback = audio_callback;
        device = SDL_OpenAudioDevice(nullptr, 0, &wanted, &obtained, 0);
        if (device) {
            linux_trace("audio enabled, %d Hz", sample_rate);
            return;
        }
    }
    fprintf(stderr, "Audio unavailable: %s; continuing silently\n", SDL_GetError());
    failed = true;
    linux_audio_shutdown();
#else
    static bool reported;
    if (!reported) fprintf(stderr, "Built without SDL2 audio; continuing silently\n");
    reported = true;
#endif
}

void linux_audio_shutdown()
{
#ifdef LINUX_AUDIO_SDL2
    if (device) { SDL_CloseAudioDevice(device); device = 0; }
    if (initialized) { SDL_QuitSubSystem(SDL_INIT_AUDIO); initialized = false; }
#endif
}

void buzzer_buzz(int freq, int duration, int mode)
{
    frequency = std::clamp(freq, 0, 20000);
    pattern = mode;
    volume = std::clamp(settings.buzzer_volume, 0, 10);
    // Opening a device starts background audio threads even when silent.
    // Defer that until a real beep; start its duration after initialization.
    if (frequency > 0 && duration > 0 && volume > 0) linux_audio_setup();
    deadline = esp_timer_get_time() + int64_t(std::max(duration, 0)) * 1000;
#ifdef LINUX_AUDIO_SDL2
    if (device) SDL_PauseAudioDevice(device, 0);
#endif
    linux_trace("buzzer %d Hz, %d ms, pattern %d, volume %d",
                freq, duration, mode, int(volume.load()));
}
void buzzer_poll()
{
    volume = std::clamp(settings.buzzer_volume, 0, 10);
#ifdef LINUX_AUDIO_SDL2
    // Keep nearby key beeps responsive, then stop the device and hotplug
    // threads. Pausing alone still makes SDL feed silence to the sound server.
    if (device && esp_timer_get_time() >= deadline + 2000000)
        linux_audio_shutdown();
#endif
}
