#include "runtime/tek_live_settings.h"
#include "runtime/tek_achievements.h"
#include "runtime/ps2_splash.h"
#include "runtime/ps2_audio.h"
#include "runtime/ps2_memory.h"
#include "ps2_host_backend.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace
{
    std::atomic<bool> g_tekWindowFocused{true}; // PS2AudioBackend::setWindowFocused

    std::vector<uint8_t> buildWavFromPcm(const int16_t *pcm, size_t sampleCount, uint32_t sampleRate)
    {
        const uint32_t dataSize = static_cast<uint32_t>(sampleCount * 2);
        const uint32_t fileSize = 36 + dataSize;
        std::vector<uint8_t> wav(8 + fileSize);

        uint8_t *p = wav.data();
        p[0] = 'R';
        p[1] = 'I';
        p[2] = 'F';
        p[3] = 'F';
        p[4] = static_cast<uint8_t>(fileSize);
        p[5] = static_cast<uint8_t>(fileSize >> 8);
        p[6] = static_cast<uint8_t>(fileSize >> 16);
        p[7] = static_cast<uint8_t>(fileSize >> 24);
        p[8] = 'W';
        p[9] = 'A';
        p[10] = 'V';
        p[11] = 'E';
        p[12] = 'f';
        p[13] = 'm';
        p[14] = 't';
        p[15] = ' ';
        p[16] = 16;
        p[17] = 0;
        p[18] = 0;
        p[19] = 0;
        p[20] = 1;
        p[21] = 0;
        p[22] = 1;
        p[23] = 0;
        p[24] = static_cast<uint8_t>(sampleRate);
        p[25] = static_cast<uint8_t>(sampleRate >> 8);
        p[26] = static_cast<uint8_t>(sampleRate >> 16);
        p[27] = static_cast<uint8_t>(sampleRate >> 24);
        const uint32_t byteRate = sampleRate * 2;
        p[28] = static_cast<uint8_t>(byteRate);
        p[29] = static_cast<uint8_t>(byteRate >> 8);
        p[30] = static_cast<uint8_t>(byteRate >> 16);
        p[31] = static_cast<uint8_t>(byteRate >> 24);
        p[32] = 2;
        p[33] = 0;
        p[34] = 16;
        p[35] = 0;
        p[36] = 'd';
        p[37] = 'a';
        p[38] = 't';
        p[39] = 'a';
        p[40] = static_cast<uint8_t>(dataSize);
        p[41] = static_cast<uint8_t>(dataSize >> 8);
        p[42] = static_cast<uint8_t>(dataSize >> 16);
        p[43] = static_cast<uint8_t>(dataSize >> 24);
        std::memcpy(p + 44, pcm, dataSize);
        return wav;
    }
}

namespace ps2_vag
{
    bool decode(const uint8_t *data, uint32_t sizeBytes,
                std::vector<int16_t> &outPcm, uint32_t &outSampleRate);
}

struct PS2AudioBackend::Impl
{
    struct TrackedSound
    {
        Sound snd;
        uint32_t sampleKey;
    };
    std::vector<TrackedSound> activeSounds;

    // The AutoDMA PCM stream: a ring of interleaved stereo samples, filled by submitPcmStream (the IOP), drained
    // by the audio thread's callback.
    static constexpr uint32_t kPcmRate = 48000u;
    static constexpr size_t kPcmRingFrames = kPcmRate;          // 1 s of room
    static constexpr size_t kPcmMaxQueuedFrames = kPcmRate / 2u; // hard cap (500 ms); rate control keeps it near the target
    static constexpr size_t kPcmTargetFrames = kPcmRate / 8u;    // 125 ms: where rate control holds the queue
    double pcmRatio = 1.0; // input frames consumed per output frame
    double pcmFrac = 0.0;  // position between the current and next input frame
    // Jitter buffer: the stream arrives in 10.7 ms chunks (a sound driver's half-buffers) while the audio device
    // pulls its own block size; play only with ~100 ms in reserve, and after running dry refill it before
    // resuming — rather than a click every few milliseconds.
    static constexpr size_t kPcmPrimeFrames = kPcmRate / 10u;
    bool pcmPrimed = false;
    static constexpr size_t kPcmFadeFrames = 96u; // 2 ms fade out when the queue runs dry, and in when it resumes
    size_t pcmFadeIn = 0u;                        // frames of fade-in left
    std::mutex pcmMutex;
    std::vector<int16_t> pcmRing = std::vector<int16_t>(kPcmRingFrames * 2u);
    size_t pcmRead = 0u;   // in frames
    size_t pcmQueued = 0u; // frames waiting
    bool pcmStreamStarted = false;
    // VENDETTA_AUDIOLOG=1: underruns (frames of silence the callback had to play) and submissions per 5 s of audio
    uint64_t pcmUnderrunFrames = 0u;
    uint64_t pcmSubmittedFrames = 0u;
    uint64_t pcmDroppedFrames = 0u;
    // Dec 7 (night): every gap counted whole - the silence from running dry until the reserve is back (the old
    // underrun count only had the first callback's share) - and the longest wait between two blocks from the game
    bool pcmEverPrimed = false;
    uint64_t pcmGapFrames = 0u;      // the gap in progress
    uint64_t pcmGapTotalFrames = 0u; // all gaps so far
    uint32_t pcmGaps = 0u;
    std::chrono::steady_clock::time_point pcmLastSubmit{};
    std::FILE *pcmDump = nullptr; // VENDETTA_AUDIODUMP=<file>: the raw stream (s16le stereo 48 kHz)
#if !defined(PLATFORM_VITA)
    AudioStream pcmStream{};
#endif
};

namespace
{
    PS2AudioBackend::Impl *g_pcmStreamOwner = nullptr; // raylib's stream callback has no user pointer

    void pcmStreamCallback(void *buffer, unsigned int frames)
    {
        // TeKComps (2026-12-05): dynamic rate control. The stream comes from the emulated SPU2, timed by the game's
        // clock, which never runs at exactly the audio device's 48 kHz; the queue drifted until it overflowed
        // (dropped frames) or ran dry (silence), and each one was a pop, loudest in loud music. Now playback runs
        // up to 1% faster or slower (inaudible) to hold the queue near its target, with linear interpolation.
        auto *out = static_cast<int16_t *>(buffer);
        PS2AudioBackend::Impl *impl = g_pcmStreamOwner;
        size_t written = 0u;
        if (impl)
        {
            std::lock_guard<std::mutex> lock(impl->pcmMutex);
            using Impl = PS2AudioBackend::Impl;
            static const bool fades = std::getenv("VENDETTA_NOFADE") == nullptr; // =1: old hard cuts (A/B)
            if (!impl->pcmPrimed && impl->pcmQueued >= Impl::kPcmPrimeFrames)
            {
                impl->pcmPrimed = true;
                if (impl->pcmEverPrimed && impl->pcmGapFrames)
                {
                    static const bool gapLog = std::getenv("VENDETTA_AUDIOLOG") != nullptr;
                    static uint32_t gapsLogged = 0u;
                    if (gapLog && gapsLogged++ < 300u)
                        std::fprintf(stderr, "[audiogap] %.1f ms of silence before stream %.3f s\n",
                                     1000.0 * static_cast<double>(impl->pcmGapFrames) / Impl::kPcmRate,
                                     static_cast<double>(impl->pcmSubmittedFrames - impl->pcmQueued) / Impl::kPcmRate);
                    impl->pcmGapTotalFrames += impl->pcmGapFrames;
                    ++impl->pcmGaps;
                }
                impl->pcmGapFrames = 0u;
                impl->pcmEverPrimed = true;
                if (fades)
                    impl->pcmFadeIn = Impl::kPcmFadeFrames; // resuming after running dry: fade in, not a click
            }
            if (impl->pcmPrimed)
            {
                const double target = static_cast<double>(Impl::kPcmTargetFrames);
                double err = (static_cast<double>(impl->pcmQueued) - target) / target;
                if (err > 1.0) err = 1.0;
                if (err < -1.0) err = -1.0;
                // smooth the correction so the pitch never wobbles audibly
                // (cap 1% since 2026-12-05; it was 0.5% and the rate sat at the cap - see [iopclock] in the IOP)
                impl->pcmRatio += (1.0 + 0.01 * err - impl->pcmRatio) * 0.05;
                for (; written < frames; ++written)
                {
                    if (impl->pcmQueued < 2u)
                        break;
                    const size_t f0 = impl->pcmRead % Impl::kPcmRingFrames;
                    const size_t f1 = (impl->pcmRead + 1u) % Impl::kPcmRingFrames;
                    const double t = impl->pcmFrac;
                    for (int c = 0; c < 2; ++c)
                    {
                        const double a = impl->pcmRing[f0 * 2u + c];
                        const double b = impl->pcmRing[f1 * 2u + c];
                        double v = a + (b - a) * t;
                        if (impl->pcmFadeIn > 0u)
                            v *= 1.0 - static_cast<double>(impl->pcmFadeIn) / Impl::kPcmFadeFrames;
                        if (v > 32767.0) v = 32767.0;
                        if (v < -32768.0) v = -32768.0;
                        out[written * 2u + c] = static_cast<int16_t>(v);
                    }
                    if (impl->pcmFadeIn > 0u)
                        --impl->pcmFadeIn;
                    impl->pcmFrac += impl->pcmRatio;
                    while (impl->pcmFrac >= 1.0 && impl->pcmQueued > 0u)
                    {
                        impl->pcmFrac -= 1.0;
                        impl->pcmRead = (impl->pcmRead + 1u) % Impl::kPcmRingFrames;
                        --impl->pcmQueued;
                    }
                }
                if (written < frames)
                {
                    // ran dry (the game fell behind real time, e.g. while a level starts): fade the last 2 ms out
                    // instead of cutting to silence mid-wave, which clicks
                    const size_t fade = !fades ? 0u : written < Impl::kPcmFadeFrames ? written : Impl::kPcmFadeFrames;
                    for (size_t i = 0; i < fade; ++i)
                    {
                        const double g = static_cast<double>(fade - 1u - i) / static_cast<double>(fade);
                        for (int c = 0; c < 2; ++c)
                        {
                            int16_t &s = out[(written - fade + i) * 2u + c];
                            s = static_cast<int16_t>(s * g);
                        }
                    }
                    // VENDETTA_AUDIOLOG: where in the stream (= the VENDETTA_AUDIODUMP file) each underrun happened
                    static const bool underrunLog = std::getenv("VENDETTA_AUDIOLOG") != nullptr;
                    static uint32_t logged = 0u;
                    if (underrunLog && logged < 200u)
                    {
                        ++logged;
                        std::fprintf(stderr, "[audiounderrun] at stream frame %llu (%.3f s): %u frames of silence\n",
                                     static_cast<unsigned long long>(impl->pcmSubmittedFrames - impl->pcmQueued),
                                     static_cast<double>(impl->pcmSubmittedFrames - impl->pcmQueued) / Impl::kPcmRate,
                                     frames - written);
                    }
                    impl->pcmUnderrunFrames += frames - written;
                    impl->pcmGapFrames += frames - written;
                    impl->pcmPrimed = false; // ran dry: rebuild the reserve
                }
            }
            else if (impl->pcmEverPrimed)
                impl->pcmGapFrames += frames; // refilling the reserve: silence
        }
        std::memset(out + written * 2u, 0, (frames - written) * 2u * sizeof(int16_t)); // underrun: silence
        // TeKComps: the achievement chime (tek_achievements.h), on top of the game's sound
        tek_achievements::mixChime(out, frames, static_cast<int>(PS2AudioBackend::Impl::kPcmRate));
        // TeKComps: the intro's sound (ps2_splash.h)
        ps2_splash::mixSound(out, frames, static_cast<int>(PS2AudioBackend::Impl::kPcmRate));
        // VENDETTA_PLAYDUMP=<file>: what this callback hands the audio device (s16le stereo 48 kHz), for measuring
        // gaps and clicks at the output; VENDETTA_AUDIODUMP is the stream before the queue
        static std::FILE *playDump = [] {
            const char *path = std::getenv("VENDETTA_PLAYDUMP");
            return path && *path ? std::fopen(path, "wb") : nullptr;
        }();
        if (playDump)
            std::fwrite(out, sizeof(int16_t) * 2u, frames, playDump);
        // VENDETTA_MUTE=1: the queue and rate control ran as usual above; only what reaches the speakers is silenced
        // (the game's master volume is 0 too, see ps2_runtime.cpp)
        static const bool mute = [] {
            const char *v = std::getenv("VENDETTA_MUTE");
            return v && *v && *v != '0';
        }();
        if (mute)
            std::memset(out, 0, frames * 2u * sizeof(int16_t));
        // TEK_MUTE_IN_BACKGROUND=1 (settings [sound] mute_in_background, live from the F1 menu): silent while another
        // window has the focus; and silent while the game is held still (the F1 menu, pause in background)
        if ((tek_live::values().muteInBackground.load(std::memory_order_relaxed) &&
             !g_tekWindowFocused.load(std::memory_order_relaxed)) ||
            tek_live::paused())
            std::memset(out, 0, frames * 2u * sizeof(int16_t));
    }
}

void PS2AudioBackend::setWindowFocused(bool focused)
{
    const bool muteInBackground = tek_live::values().muteInBackground.load(std::memory_order_relaxed);
    if (g_tekWindowFocused.exchange(focused, std::memory_order_relaxed) != focused && muteInBackground)
        std::fprintf(stderr, "[audio] %s\n", focused ? "window in front: sound on" : "window in the background: muted");
}

PS2AudioBackend::PS2AudioBackend() : m_impl(std::make_unique<Impl>())
{
}

PS2AudioBackend::~PS2AudioBackend()
{
    if (m_impl)
        stopAll();
}

void PS2AudioBackend::onVagTransfer(const uint8_t *rdram, uint32_t srcAddr, uint32_t sizeBytes)
{
    if (!rdram || sizeBytes < 48)
        return;

    const uint32_t physAddr = srcAddr & PS2_RAM_MASK;
    if (physAddr + sizeBytes > PS2_RAM_BACKING_SIZE)
        return;

    std::vector<int16_t> pcm;
    uint32_t sampleRate = 44100;
    if (!ps2_vag::decode(rdram + physAddr, sizeBytes, pcm, sampleRate))
        return;

    std::lock_guard<std::mutex> lock(m_mutex);
    DecodedSample sample;
    sample.pcm = std::move(pcm);
    sample.sampleRate = sampleRate;
    m_sampleBank[physAddr] = std::move(sample);
    m_mostRecentSampleKey = physAddr;
}

void PS2AudioBackend::onVagTransferFromBuffer(const uint8_t *data, uint32_t sizeBytes, uint32_t keyAddr)
{
    if (!data || sizeBytes < 48)
        return;

    std::vector<int16_t> pcm;
    uint32_t sampleRate = 44100;
    if (!ps2_vag::decode(data, sizeBytes, pcm, sampleRate))
        return;

    const uint32_t physAddr = keyAddr & PS2_RAM_MASK;
    std::lock_guard<std::mutex> lock(m_mutex);
    DecodedSample sample;
    sample.pcm = std::move(pcm);
    sample.sampleRate = sampleRate;
    m_sampleBank[physAddr] = sample;
    m_mostRecentSampleKey = physAddr;
    m_loadOrderSamples.push_back(std::move(sample));
    m_loadOrderSampleKeys.push_back(physAddr);
    constexpr size_t kMaxLoadOrderSamples = 32;
    if (m_loadOrderSamples.size() > kMaxLoadOrderSamples)
    {
        m_loadOrderSamples.erase(m_loadOrderSamples.begin());
        m_loadOrderSampleKeys.erase(m_loadOrderSampleKeys.begin());
    }
}

namespace
{
    constexpr uint32_t LIBSD_CMD_SET_VOICE = 0x8010u;
}

void PS2AudioBackend::onSoundCommand(uint32_t sid, uint32_t rpcNum,
                                     const uint8_t *sendBuf, uint32_t sendSize,
                                     uint8_t *recvBuf, uint32_t recvSize)
{
    if (sid != 0x80000701u)
        return;

    if ((rpcNum == LIBSD_CMD_SET_VOICE || (rpcNum & 0xFF00u) == 0x8100u) &&
        sendBuf && sendSize >= 20)
    {
        uint32_t sampleAddr = 0;
        uint32_t voiceIndex = 0xFFFFFFFFu;
        for (int vo = 4; vo >= 0 && voiceIndex == 0xFFFFFFFFu; vo -= 4)
        {
            if (vo < static_cast<int>(sendSize))
            {
                uint32_t v = 0;
                std::memcpy(&v, sendBuf + vo, sizeof(v));
                if (v < 24u)
                    voiceIndex = v;
            }
        }

        constexpr uint32_t kMinPlausibleAddr = 0x1000u;
        for (int off = 12; off <= 24 && sampleAddr == 0; off += 4)
        {
            if (sendSize >= static_cast<uint32_t>(off + 4))
            {
                uint32_t cand = 0;
                std::memcpy(&cand, sendBuf + off, sizeof(cand));
                if (cand >= kMinPlausibleAddr && (cand < PS2_RAM_SIZE))
                    sampleAddr = cand;
            }
        }
        if (sampleAddr == 0)
            sampleAddr = m_mostRecentSampleKey;

        float pitch = 1.0f;
        if (sendSize >= 12)
        {
            uint16_t pitchHalf = 0;
            std::memcpy(&pitchHalf, sendBuf + 8, sizeof(pitchHalf));
            if (pitchHalf != 0)
                pitch = 4096.0f / static_cast<float>(pitchHalf);
        }
        play(sampleAddr, pitch, 1.0f, voiceIndex);
    }
}

void PS2AudioBackend::play(uint32_t sampleAddr, float pitch, float volume, uint32_t voiceIndex)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    DecodedSample *sampleToPlay = nullptr;
    uint32_t sampleKey = 0;

    auto it = m_sampleBank.find(sampleAddr & PS2_RAM_MASK);
    if (it != m_sampleBank.end())
    {
        sampleToPlay = &it->second;
        sampleKey = it->first;
    }
    else if (voiceIndex != 0xFFFFFFFFu &&
             voiceIndex < m_loadOrderSamples.size() &&
             voiceIndex < m_loadOrderSampleKeys.size())
    {
        sampleToPlay = &m_loadOrderSamples[voiceIndex];
        sampleKey = m_loadOrderSampleKeys[voiceIndex];
    }
    else
    {
        it = m_sampleBank.find(m_mostRecentSampleKey);
        if (it == m_sampleBank.end())
            return;
        sampleToPlay = &it->second;
        sampleKey = it->first;
    }
    if (!sampleToPlay || sampleToPlay->pcm.empty())
        return;

    const bool isBgm = (sampleToPlay->pcm.size() > static_cast<size_t>(sampleToPlay->sampleRate * 5));
    playDecodedSample(sampleKey, *sampleToPlay, pitch, volume, isBgm);
}

void PS2AudioBackend::pruneFinishedSounds()
{
#if defined(PLATFORM_VITA)
    return;
#else
    auto &sounds = m_impl->activeSounds;
    auto it = sounds.begin();
    while (it != sounds.end())
    {
        if (!IsSoundPlaying(it->snd))
        {
            UnloadSound(it->snd);
            it = sounds.erase(it);
        }
        else
        {
            ++it;
        }
    }
#endif
}

void PS2AudioBackend::playDecodedSample(uint32_t sampleKey, DecodedSample &sample, float pitch, float volume,
                                        bool isBgm)
{
#if defined(PLATFORM_VITA)
    (void)sampleKey;
    (void)sample;
    (void)pitch;
    (void)volume;
    (void)isBgm;
    return;
#else
    if (!m_audioReady || sample.pcm.empty())
        return;

    pruneFinishedSounds();

    for (const auto &t : m_impl->activeSounds)
    {
        if (t.sampleKey == sampleKey && IsSoundPlaying(t.snd))
            return;
    }

    auto &sounds = m_impl->activeSounds;
    if (isBgm)
    {
        for (auto it = sounds.begin(); it != sounds.end();)
        {
            if (IsSoundPlaying(it->snd))
            {
                StopSound(it->snd);
                UnloadSound(it->snd);
                it = sounds.erase(it);
            }
            else
                ++it;
        }
    }

    constexpr int kMaxConcurrentSounds = 4;
    while (static_cast<int>(sounds.size()) >= kMaxConcurrentSounds)
    {
        StopSound(sounds.front().snd);
        UnloadSound(sounds.front().snd);
        sounds.erase(sounds.begin());
    }

    std::vector<uint8_t> wav = buildWavFromPcm(sample.pcm.data(), sample.pcm.size(), sample.sampleRate);
    Wave wave = LoadWaveFromMemory(".wav", wav.data(), static_cast<int>(wav.size()));
    if (wave.frameCount <= 0)
        return;
    Sound snd = LoadSoundFromWave(wave);
    UnloadWave(wave);
    SetSoundPitch(snd, pitch);
    SetSoundVolume(snd, volume);
    m_impl->activeSounds.push_back({snd, sampleKey});
    PlaySound(snd);
#endif
}

void PS2AudioBackend::submitPcmStream(const int16_t *frames, size_t frameCount)
{
#if defined(PLATFORM_VITA)
    (void)frames;
    (void)frameCount;
#else
    if (!m_audioReady || !frames || frameCount == 0u)
        return;
    Impl &impl = *m_impl;
    static const bool audioLog = std::getenv("VENDETTA_AUDIOLOG") != nullptr;
    static const char *dumpPath = std::getenv("VENDETTA_AUDIODUMP");
    if (dumpPath && !impl.pcmDump)
        impl.pcmDump = std::fopen(dumpPath, "wb");
    if (impl.pcmDump)
    {
        std::fwrite(frames, sizeof(int16_t) * 2u, frameCount, impl.pcmDump);
        std::fflush(impl.pcmDump);
    }
    {
        std::lock_guard<std::mutex> lock(impl.pcmMutex);
        const uint64_t before = impl.pcmSubmittedFrames;
        if (audioLog)
        {
            // [audiofeed]: the game sent no sound for this long (it comes in ~5 ms blocks); what the queue had left
            const auto now = std::chrono::steady_clock::now();
            if (impl.pcmLastSubmit != std::chrono::steady_clock::time_point{})
            {
                const double ms = std::chrono::duration<double, std::milli>(now - impl.pcmLastSubmit).count();
                static uint32_t feedLogged = 0u;
                if (ms > 40.0 && feedLogged++ < 300u)
                    std::fprintf(stderr, "[audiofeed] no sound from the game for %.0f ms (queue had %.0f ms) at stream %.3f s\n",
                                 ms, 1000.0 * static_cast<double>(impl.pcmQueued) / Impl::kPcmRate,
                                 static_cast<double>(impl.pcmSubmittedFrames) / Impl::kPcmRate);
            }
            impl.pcmLastSubmit = now;
        }
        impl.pcmSubmittedFrames += frameCount;
        if (audioLog && before / (Impl::kPcmRate * 5u) != impl.pcmSubmittedFrames / (Impl::kPcmRate * 5u))
        {
            // the wall time too (Dec 7): submitted frames / 48000 against it = how fast the game's sound runs
            static const auto t0 = std::chrono::steady_clock::now();
            const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            std::fprintf(stderr, "[audiolog] wall=%.3f s submitted=%llu queued=%zu underrun=%llu dropped=%llu (frames) rate=%.5f gaps=%u gap-ms=%.0f\n",
                         wall, static_cast<unsigned long long>(impl.pcmSubmittedFrames), impl.pcmQueued,
                         static_cast<unsigned long long>(impl.pcmUnderrunFrames),
                         static_cast<unsigned long long>(impl.pcmDroppedFrames), impl.pcmRatio, impl.pcmGaps,
                         1000.0 * static_cast<double>(impl.pcmGapTotalFrames) / Impl::kPcmRate);
        }
        for (size_t i = 0; i < frameCount; ++i)
        {
            if (impl.pcmQueued >= Impl::kPcmMaxQueuedFrames) // running ahead of playback: drop the oldest
            {
                impl.pcmRead = (impl.pcmRead + 1u) % Impl::kPcmRingFrames;
                --impl.pcmQueued;
                ++impl.pcmDroppedFrames;
            }
            const size_t frame = (impl.pcmRead + impl.pcmQueued) % Impl::kPcmRingFrames;
            impl.pcmRing[frame * 2u] = frames[i * 2u];
            impl.pcmRing[frame * 2u + 1u] = frames[i * 2u + 1u];
            ++impl.pcmQueued;
        }
    }
    if (!impl.pcmStreamStarted)
    {
        impl.pcmStreamStarted = true;
        g_pcmStreamOwner = &impl;
        impl.pcmStream = LoadAudioStream(Impl::kPcmRate, 16, 2);
        SetAudioStreamCallback(impl.pcmStream, pcmStreamCallback);
        PlayAudioStream(impl.pcmStream);
    }
#endif
}

void PS2AudioBackend::stop(uint32_t voiceId)
{
    (void)voiceId;
}

void PS2AudioBackend::stopAll()
{
    std::lock_guard<std::mutex> lock(m_mutex);
#if defined(PLATFORM_VITA)
    return;
#else
    for (auto &t : m_impl->activeSounds)
    {
        StopSound(t.snd);
        UnloadSound(t.snd);
    }
    m_impl->activeSounds.clear();
    if (m_impl->pcmStreamStarted)
    {
        StopAudioStream(m_impl->pcmStream);
        UnloadAudioStream(m_impl->pcmStream);
        m_impl->pcmStreamStarted = false;
        g_pcmStreamOwner = nullptr;
        std::lock_guard<std::mutex> pcmLock(m_impl->pcmMutex);
        m_impl->pcmQueued = 0u;
    }
#endif
}
