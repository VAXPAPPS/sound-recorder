/// @file sound_engine.cpp
/// @brief Studio-grade PulseAudio recording, safe RIFF/WAV streaming, markers, and playback engine.

#include "core/sound_engine.hpp"
#include "core/i18n.hpp"

#include <pulse/error.h>
#include <pulse/simple.h>

#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace vrec {

namespace {

struct WavInfo {
    uint32_t sample_rate     = 48000;
    uint16_t channels        = 2;
    uint16_t bits_per_sample = 16;
    uint64_t data_offset     = 44;
    uint64_t data_size       = 0;
    bool     valid           = false;
};

uint16_t readU16LE(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}

uint32_t readU32LE(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

void writeU16LE(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
}

void writeU32LE(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFF);
}

void writeWavHeader(std::ofstream& ofs, uint32_t sample_rate, uint16_t channels, uint32_t data_bytes) {
    uint8_t hdr[44]{};
    std::memcpy(hdr + 0, "RIFF", 4);
    writeU32LE(hdr + 4, 36u + data_bytes);
    std::memcpy(hdr + 8, "WAVE", 4);
    std::memcpy(hdr + 12, "fmt ", 4);
    writeU32LE(hdr + 16, 16u);
    writeU16LE(hdr + 20, 1u); // PCM
    writeU16LE(hdr + 22, channels);
    writeU32LE(hdr + 24, sample_rate);
    uint16_t block_align = static_cast<uint16_t>(channels * 2);
    writeU32LE(hdr + 28, sample_rate * block_align);
    writeU16LE(hdr + 32, block_align);
    writeU16LE(hdr + 34, 16u);
    std::memcpy(hdr + 36, "data", 4);
    writeU32LE(hdr + 40, data_bytes);
    ofs.seekp(0, std::ios::beg);
    ofs.write(reinterpret_cast<const char*>(hdr), 44);
}

WavInfo parseWavFile(const std::string& path) {
    WavInfo info;
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) return info;

    uint8_t riff[12];
    if (!ifs.read(reinterpret_cast<char*>(riff), 12)) return info;
    if (std::memcmp(riff, "RIFF", 4) != 0 || std::memcmp(riff + 8, "WAVE", 4) != 0) return info;

    bool got_fmt = false, got_data = false;
    while (ifs && !(got_fmt && got_data)) {
        uint8_t chdr[8];
        if (!ifs.read(reinterpret_cast<char*>(chdr), 8)) break;
        uint32_t csz = readU32LE(chdr + 4);
        if (std::memcmp(chdr, "fmt ", 4) == 0 && csz >= 16) {
            uint8_t fmt[16];
            if (!ifs.read(reinterpret_cast<char*>(fmt), 16)) break;
            uint16_t audio_fmt = readU16LE(fmt + 0);
            if (audio_fmt != 1) return info; // PCM only
            info.channels        = readU16LE(fmt + 2);
            info.sample_rate     = readU32LE(fmt + 4);
            info.bits_per_sample = readU16LE(fmt + 14);
            if (csz > 16) ifs.seekg(csz - 16, std::ios::cur);
            got_fmt = (info.channels >= 1 && info.channels <= 2 && info.sample_rate > 0 && info.bits_per_sample == 16);
        } else if (std::memcmp(chdr, "data", 4) == 0) {
            info.data_offset = static_cast<uint64_t>(ifs.tellg());
            info.data_size   = csz;
            got_data         = true;
            break;
        } else {
            ifs.seekg(csz + (csz & 1u), std::ios::cur);
        }
    }

    info.valid = got_fmt && got_data && info.data_size > 0;
    return info;
}

std::vector<float> computeWavEnvelope(const std::string& path, const WavInfo& info, size_t num_bars = 96) {
    std::vector<float> bars(num_bars, 0.05f);
    if (!info.valid || info.data_size < 4) return bars;

    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) return bars;

    const uint64_t total_samples = info.data_size / 2;
    const uint64_t samples_per_bar = std::max<uint64_t>(1, total_samples / num_bars);
    const size_t step = std::max<size_t>(1, static_cast<size_t>(samples_per_bar / 128));

    std::vector<int16_t> chunk(std::min<uint64_t>(samples_per_bar, 4096));
    float global_max = 0.01f;

    for (size_t b = 0; b < num_bars; ++b) {
        uint64_t byte_off = info.data_offset + b * samples_per_bar * 2;
        ifs.seekg(static_cast<std::streamoff>(byte_off), std::ios::beg);
        size_t to_read = std::min<size_t>(chunk.size(), static_cast<size_t>(samples_per_bar));
        ifs.read(reinterpret_cast<char*>(chunk.data()), static_cast<std::streamsize>(to_read * 2));
        size_t got = static_cast<size_t>(ifs.gcount()) / 2;
        if (got == 0) break;

        float peak = 0.0f;
        for (size_t i = 0; i < got; i += step) {
            float v = std::abs(static_cast<float>(chunk[i])) / 32768.0f;
            if (v > peak) peak = v;
        }
        bars[b] = peak;
        if (peak > global_max) global_max = peak;
    }

    // Gentle normalization so quiet voice memos still look clear
    float norm = std::max(0.18f, global_max);
    for (float& v : bars) {
        v = std::clamp(v / norm, 0.05f, 1.0f);
    }
    return bars;
}

std::string markersSidecarPath(const std::string& wav_path) {
    return wav_path + ".markers";
}

void saveMarkersSidecar(const std::string& wav_path, const std::vector<double>& markers) {
    if (markers.empty()) return;
    std::ofstream ofs(markersSidecarPath(wav_path), std::ios::trunc);
    if (!ofs.is_open()) return;
    for (double m : markers) {
        ofs << m << "\n";
    }
}

std::vector<double> loadMarkersSidecar(const std::string& wav_path) {
    std::vector<double> out;
    std::ifstream ifs(markersSidecarPath(wav_path));
    if (!ifs.is_open()) return out;
    double v = 0.0;
    while (ifs >> v) {
        if (v >= 0.0) out.push_back(v);
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::string formatFileSize(uint64_t bytes) {
    char buf[32];
    if (bytes >= 1024ULL * 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else if (bytes >= 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%.0f KB", static_cast<double>(bytes) / 1024.0);
    } else {
        std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
    }
    return buf;
}

float linearToDb(float rms) noexcept {
    if (rms <= 1e-4f) return -60.0f;
    return std::clamp(20.0f * std::log10(rms), -60.0f, 0.0f);
}

std::string sanitizeTitle(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (char c : raw) {
        if (c == '/' || c == '\\' || c == '\0' || c == '\n' || c == '\r') continue;
        out.push_back(c);
    }
    while (!out.empty() && out.front() == ' ') out.erase(out.begin());
    while (!out.empty() && out.back() == ' ')  out.pop_back();
    return out;
}

} // namespace

SoundEngine::~SoundEngine() {
    (void)stopRecording();
    stopPlayback();
}

std::string SoundEngine::presetLabel(QualityPreset p) {
    switch (p) {
        case QualityPreset::StudioStereo: return i18n::tr("48 kHz Stereo");
        case QualityPreset::VoiceMono:    return i18n::tr("44.1 kHz Mono");
        case QualityPreset::HiResStereo:  return i18n::tr("96 kHz Hi-Res");
    }
    return i18n::tr("48 kHz Stereo");
}

std::string SoundEngine::formatDuration(double sec, bool show_tenths) {
    if (sec < 0.0) sec = 0.0;
    int total_s = static_cast<int>(sec);
    int mins    = total_s / 60;
    int secs    = total_s % 60;
    int hrs     = mins / 60;
    mins %= 60;
    char buf[32];
    if (show_tenths) {
        int tenths = static_cast<int>((sec - std::floor(sec)) * 10.0) % 10;
        if (hrs > 0) std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d.%d", hrs, mins, secs, tenths);
        else         std::snprintf(buf, sizeof(buf), "%02d:%02d.%d", mins, secs, tenths);
    } else {
        if (hrs > 0) std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d", hrs, mins, secs);
        else         std::snprintf(buf, sizeof(buf), "%02d:%02d", mins, secs);
    }
    return buf;
}

std::string SoundEngine::recordingsDir() {
    const char* home = std::getenv("HOME");
    std::string dir = (home && home[0]) ? (std::string(home) + "/Recordings") : "/tmp/vaxp-recordings";
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}

void SoundEngine::setInputGain(float gain) noexcept {
    input_gain_.store(std::clamp(gain, 0.4f, 2.5f), std::memory_order_release);
}

void SoundEngine::setPlaybackSpeed(float speed) noexcept {
    play_speed_.store(std::clamp(speed, 0.5f, 2.0f), std::memory_order_release);
}

bool SoundEngine::startRecording(QualityPreset preset, std::string& out_error) {
    if (rec_active_.load(std::memory_order_acquire)) return false;
    stopPlayback();

    std::time_t now = std::time(nullptr);
    std::tm tm_val{};
    localtime_r(&now, &tm_val);
    char fname[64];
    std::strftime(fname, sizeof(fname), "Recording_%Y-%m-%d_%H-%M-%S.wav", &tm_val);
    std::string path = recordingsDir() + "/" + fname;

    // Quick test that PulseAudio capture device can be opened before spawning thread
    pa_sample_spec ss{};
    ss.format   = PA_SAMPLE_S16LE;
    ss.rate     = (preset == QualityPreset::VoiceMono) ? 44100u : (preset == QualityPreset::HiResStereo ? 96000u : 48000u);
    ss.channels = (preset == QualityPreset::VoiceMono) ? 1 : 2;

    int pa_err = 0;
    pa_simple* probe = pa_simple_new(nullptr, "VAXP Sound Recorder", PA_STREAM_RECORD,
                                     nullptr, "Mic Check", &ss, nullptr, nullptr, &pa_err);
    if (!probe) {
        out_error = i18n::tr("Microphone unavailable: {error}", {
            {"error", pa_strerror(pa_err) ? pa_strerror(pa_err) : i18n::tr("PulseAudio error")},
        });
        return false;
    }
    pa_simple_free(probe);

    {
        std::lock_guard<std::mutex> lk(rec_mu_);
        rec_current_path_ = path;
        rec_live_wave_.clear();
        rec_live_markers_.clear();
    }
    rec_elapsed_sec_.store(0.0, std::memory_order_release);
    rec_paused_.store(false, std::memory_order_release);
    rec_stop_req_.store(false, std::memory_order_release);
    rec_active_.store(true, std::memory_order_release);

    if (rec_thread_.joinable()) rec_thread_.join();
    rec_thread_ = std::thread([this, preset, path]() { recordLoop(preset, path); });
    return true;
}

void SoundEngine::togglePauseRecording() {
    if (!rec_active_.load(std::memory_order_acquire)) return;
    bool cur = rec_paused_.load(std::memory_order_acquire);
    rec_paused_.store(!cur, std::memory_order_release);
}

void SoundEngine::addMarker() {
    if (!rec_active_.load(std::memory_order_acquire)) return;
    double t = rec_elapsed_sec_.load(std::memory_order_acquire);
    std::lock_guard<std::mutex> lk(rec_mu_);
    if (rec_live_markers_.empty() || (t - rec_live_markers_.back()) >= 0.35) {
        rec_live_markers_.push_back(t);
    }
}

std::string SoundEngine::stopRecording() {
    const bool was_active = rec_active_.load(std::memory_order_acquire);
    rec_stop_req_.store(true, std::memory_order_release);
    if (rec_thread_.joinable()) rec_thread_.join();
    rec_active_.store(false, std::memory_order_release);
    rec_paused_.store(false, std::memory_order_release);
    if (!was_active) return "";

    {
        std::lock_guard<std::mutex> lk(meter_mu_);
        meter_ = MeterSnapshot{};
    }

    std::lock_guard<std::mutex> lk(rec_mu_);
    return rec_current_path_;
}

void SoundEngine::recordLoop(QualityPreset preset, std::string file_path) {
    const uint32_t rate = (preset == QualityPreset::VoiceMono) ? 44100u
                          : (preset == QualityPreset::HiResStereo ? 96000u : 48000u);
    const uint16_t ch   = (preset == QualityPreset::VoiceMono) ? 1 : 2;

    pa_sample_spec ss{};
    ss.format   = PA_SAMPLE_S16LE;
    ss.rate     = rate;
    ss.channels = static_cast<uint8_t>(ch);

    pa_buffer_attr attr{};
    attr.maxlength = static_cast<uint32_t>(-1);
    attr.fragsize  = (rate / 50u) * ch * 2u; // ~20ms live frames

    int pa_err = 0;
    pa_simple* pa = pa_simple_new(nullptr, "VAXP Sound Recorder", PA_STREAM_RECORD,
                                  nullptr, "Audio Capture", &ss, nullptr, &attr, &pa_err);
    if (!pa) {
        rec_active_.store(false, std::memory_order_release);
        return;
    }

    std::ofstream ofs(file_path, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        pa_simple_free(pa);
        rec_active_.store(false, std::memory_order_release);
        return;
    }

    writeWavHeader(ofs, rate, ch, 0);
    uint64_t total_data_bytes = 0;
    const size_t frames_per_read = rate / 50u; // 20ms
    std::vector<int16_t> buf(frames_per_read * ch);

    while (!rec_stop_req_.load(std::memory_order_acquire)) {
        if (pa_simple_read(pa, buf.data(), buf.size() * sizeof(int16_t), &pa_err) < 0) {
            break;
        }

        const float gain = input_gain_.load(std::memory_order_acquire);
        const bool  gate = noise_gate_.load(std::memory_order_acquire);
        const bool  paused = rec_paused_.load(std::memory_order_acquire);

        double sum_sq_l = 0.0, sum_sq_r = 0.0;
        float  peak_all = 0.0f;
        bool   clipped  = false;

        for (size_t i = 0; i < frames_per_read; ++i) {
            for (uint16_t c = 0; c < ch; ++c) {
                float s = (static_cast<float>(buf[i * ch + c]) / 32768.0f) * gain;
                // Gentle studio soft-clipper above 0.92
                if (s > 0.98f || s < -0.98f) clipped = true;
                s = std::tanh(s * 1.05f);
                if (gate && std::abs(s) < 0.004f) s *= 0.15f;

                float a = std::abs(s);
                if (a > peak_all) peak_all = a;
                if (c == 0) sum_sq_l += static_cast<double>(s) * static_cast<double>(s);
                else        sum_sq_r += static_cast<double>(s) * static_cast<double>(s);

                int32_t q = static_cast<int32_t>(std::lround(s * 32767.0f));
                buf[i * ch + c] = static_cast<int16_t>(std::clamp(q, -32768, 32767));
            }
        }

        float rms_l = static_cast<float>(std::sqrt(sum_sq_l / static_cast<double>(frames_per_read)));
        float rms_r = (ch == 2) ? static_cast<float>(std::sqrt(sum_sq_r / static_cast<double>(frames_per_read))) : rms_l;

        {
            std::lock_guard<std::mutex> lk(meter_mu_);
            meter_.rms_l    = rms_l;
            meter_.rms_r    = rms_r;
            meter_.db_l     = linearToDb(rms_l);
            meter_.db_r     = linearToDb(rms_r);
            meter_.clipping = clipped;
        }

        if (!paused) {
            ofs.write(reinterpret_cast<const char*>(buf.data()),
                      static_cast<std::streamsize>(buf.size() * sizeof(int16_t)));
            total_data_bytes += buf.size() * sizeof(int16_t);
            double elapsed = static_cast<double>(total_data_bytes) /
                             static_cast<double>(rate * ch * sizeof(int16_t));
            rec_elapsed_sec_.store(elapsed, std::memory_order_release);

            std::lock_guard<std::mutex> lk(rec_mu_);
            rec_live_wave_.push_back(std::clamp(peak_all * 1.15f, 0.04f, 1.0f));
            if (rec_live_wave_.size() > 160) {
                rec_live_wave_.erase(rec_live_wave_.begin());
            }
        }
    }

    // Finalize RIFF/WAV header so the file is 100% valid
    uint32_t safe_data_sz = static_cast<uint32_t>(std::min<uint64_t>(total_data_bytes, 0xFFFFFF00ULL));
    writeWavHeader(ofs, rate, ch, safe_data_sz);
    ofs.flush();
    ofs.close();
    pa_simple_free(pa);

    // Persist any chapter markers dropped during recording
    std::vector<double> mks;
    {
        std::lock_guard<std::mutex> lk(rec_mu_);
        mks = rec_live_markers_;
    }
    saveMarkersSidecar(file_path, mks);
}

std::vector<float> SoundEngine::liveWaveformSnapshot() {
    std::lock_guard<std::mutex> lk(rec_mu_);
    return rec_live_wave_;
}

std::vector<double> SoundEngine::liveMarkersSnapshot() {
    std::lock_guard<std::mutex> lk(rec_mu_);
    return rec_live_markers_;
}

// ── Playback Engine ──

bool SoundEngine::playFile(const std::string& path, std::string& out_error) {
    if (rec_active_.load(std::memory_order_acquire)) {
        out_error = i18n::tr("Stop recording before playing back.");
        return false;
    }
    stopPlayback();

    WavInfo info = parseWavFile(path);
    if (!info.valid) {
        out_error = i18n::tr("Unsupported or corrupted WAV recording.");
        return false;
    }

    double dur = static_cast<double>(info.data_size) /
                 static_cast<double>(info.sample_rate * info.channels * 2u);
    play_dur_sec_.store(dur, std::memory_order_release);
    play_pos_sec_.store(0.0, std::memory_order_release);
    play_seek_req_.store(-1.0, std::memory_order_release);
    play_paused_.store(false, std::memory_order_release);
    play_stop_req_.store(false, std::memory_order_release);
    play_active_.store(true, std::memory_order_release);

    {
        std::lock_guard<std::mutex> lk(play_mu_);
        play_path_ = path;
    }

    if (play_thread_.joinable()) play_thread_.join();
    play_thread_ = std::thread([this, path]() { playbackLoop(path); });
    return true;
}

void SoundEngine::togglePlayPause() {
    if (!play_active_.load(std::memory_order_acquire)) return;
    bool cur = play_paused_.load(std::memory_order_acquire);
    play_paused_.store(!cur, std::memory_order_release);
}

void SoundEngine::stopPlayback() {
    play_stop_req_.store(true, std::memory_order_release);
    if (play_thread_.joinable()) play_thread_.join();
    play_active_.store(false, std::memory_order_release);
    play_paused_.store(false, std::memory_order_release);
    play_pos_sec_.store(0.0, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lk(meter_mu_);
        meter_ = MeterSnapshot{};
    }
}

void SoundEngine::seekFraction(double frac) {
    double dur = play_dur_sec_.load(std::memory_order_acquire);
    if (dur <= 0.0) return;
    play_seek_req_.store(std::clamp(frac, 0.0, 1.0) * dur, std::memory_order_release);
}

void SoundEngine::skipSeconds(double delta_sec) {
    double dur = play_dur_sec_.load(std::memory_order_acquire);
    if (dur <= 0.0) return;
    double target = std::clamp(play_pos_sec_.load(std::memory_order_acquire) + delta_sec, 0.0, dur);
    play_seek_req_.store(target, std::memory_order_release);
}

std::string SoundEngine::playingPath() {
    std::lock_guard<std::mutex> lk(play_mu_);
    return play_path_;
}

void SoundEngine::playbackLoop(std::string file_path) {
    WavInfo info = parseWavFile(file_path);
    if (!info.valid) {
        play_active_.store(false, std::memory_order_release);
        return;
    }

    std::ifstream ifs(file_path, std::ios::binary);
    if (!ifs.is_open()) {
        play_active_.store(false, std::memory_order_release);
        return;
    }

    const uint64_t total_frames = info.data_size / (info.channels * 2u);
    std::vector<int16_t> pcm(total_frames * info.channels);
    ifs.seekg(static_cast<std::streamoff>(info.data_offset), std::ios::beg);
    ifs.read(reinterpret_cast<char*>(pcm.data()), static_cast<std::streamsize>(info.data_size));
    ifs.close();

    pa_sample_spec ss{};
    ss.format   = PA_SAMPLE_S16LE;
    ss.rate     = info.sample_rate;
    ss.channels = static_cast<uint8_t>(info.channels);

    int pa_err = 0;
    pa_simple* pa = pa_simple_new(nullptr, "VAXP Sound Recorder", PA_STREAM_PLAYBACK,
                                  nullptr, "Recording Playback", &ss, nullptr, nullptr, &pa_err);
    if (!pa) {
        play_active_.store(false, std::memory_order_release);
        return;
    }

    const size_t chunk_frames = info.sample_rate / 40u; // 25ms chunks
    std::vector<int16_t> out_buf(chunk_frames * info.channels);
    double frame_cursor = 0.0;

    while (!play_stop_req_.load(std::memory_order_acquire)) {
        double seek_s = play_seek_req_.exchange(-1.0, std::memory_order_acq_rel);
        if (seek_s >= 0.0) {
            frame_cursor = std::clamp(seek_s * static_cast<double>(info.sample_rate),
                                      0.0, static_cast<double>(total_frames));
            play_pos_sec_.store(frame_cursor / static_cast<double>(info.sample_rate), std::memory_order_release);
        }

        if (play_paused_.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            continue;
        }

        if (frame_cursor >= static_cast<double>(total_frames)) {
            break;
        }

        const float speed = play_speed_.load(std::memory_order_acquire);
        size_t written = 0;
        double sum_l = 0.0, sum_r = 0.0;

        for (size_t i = 0; i < chunk_frames && frame_cursor < static_cast<double>(total_frames); ++i) {
            size_t f0 = static_cast<size_t>(frame_cursor);
            size_t f1 = std::min<size_t>(f0 + 1, static_cast<size_t>(total_frames - 1));
            float  frac = static_cast<float>(frame_cursor - static_cast<double>(f0));

            for (uint16_t c = 0; c < info.channels; ++c) {
                float s0 = static_cast<float>(pcm[f0 * info.channels + c]);
                float s1 = static_cast<float>(pcm[f1 * info.channels + c]);
                float sv = s0 + (s1 - s0) * frac;
                out_buf[i * info.channels + c] = static_cast<int16_t>(std::clamp(static_cast<int32_t>(sv), -32768, 32767));
                float norm = sv / 32768.0f;
                if (c == 0) sum_l += static_cast<double>(norm) * static_cast<double>(norm);
                else        sum_r += static_cast<double>(norm) * static_cast<double>(norm);
            }
            frame_cursor += static_cast<double>(speed);
            written++;
        }

        if (written > 0) {
            float rms_l = static_cast<float>(std::sqrt(sum_l / static_cast<double>(written)));
            float rms_r = (info.channels == 2) ? static_cast<float>(std::sqrt(sum_r / static_cast<double>(written))) : rms_l;
            {
                std::lock_guard<std::mutex> lk(meter_mu_);
                meter_.rms_l    = rms_l;
                meter_.rms_r    = rms_r;
                meter_.db_l     = linearToDb(rms_l);
                meter_.db_r     = linearToDb(rms_r);
                meter_.clipping = false;
            }
            play_pos_sec_.store(frame_cursor / static_cast<double>(info.sample_rate), std::memory_order_release);

            if (pa_simple_write(pa, out_buf.data(), written * info.channels * sizeof(int16_t), &pa_err) < 0) {
                break;
            }
        }
    }

    pa_simple_drain(pa, &pa_err);
    pa_simple_free(pa);

    {
        std::lock_guard<std::mutex> lk(meter_mu_);
        meter_ = MeterSnapshot{};
    }
    play_active_.store(false, std::memory_order_release);
    play_paused_.store(false, std::memory_order_release);
    play_pos_sec_.store(0.0, std::memory_order_release);
}

MeterSnapshot SoundEngine::meterSnapshot() {
    std::lock_guard<std::mutex> lk(meter_mu_);
    return meter_;
}

// ── Library Management ──

std::vector<RecordingItem> SoundEngine::listRecordings() {
    std::vector<RecordingItem> list;
    std::error_code ec;
    fs::path dir(recordingsDir());
    if (!fs::is_directory(dir, ec)) return list;

    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        std::string ext = entry.path().extension().string();
        if (ext != ".wav" && ext != ".WAV") continue;

        std::string full = entry.path().string();
        WavInfo info = parseWavFile(full);
        if (!info.valid) continue;

        RecordingItem item;
        item.title       = entry.path().stem().string();
        item.path        = full;
        item.sample_rate = info.sample_rate;
        item.channels    = info.channels;
        item.duration_sec = static_cast<double>(info.data_size) /
                            static_cast<double>(info.sample_rate * info.channels * 2u);

        auto fsz = entry.file_size(ec);
        item.size_bytes    = ec ? 0 : static_cast<uint64_t>(fsz);
        item.file_size_str = formatFileSize(item.size_bytes);

        auto ft = entry.last_write_time(ec);
        if (!ec) {
            auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
                ft - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
            std::time_t tt = std::chrono::system_clock::to_time_t(sctp);
            item.mtime_epoch = (tt > 0) ? static_cast<uint64_t>(tt) : 0;
            std::tm tm_val{};
            localtime_r(&tt, &tm_val);
            char dbuf[32];
            std::strftime(dbuf, sizeof(dbuf), "%b %d, %H:%M", &tm_val);
            item.date_str = dbuf;
        }

        item.waveform = computeWavEnvelope(full, info, 96);
        item.markers  = loadMarkersSidecar(full);
        list.push_back(std::move(item));
    }

    std::sort(list.begin(), list.end(), [](const RecordingItem& a, const RecordingItem& b) {
        return a.mtime_epoch > b.mtime_epoch;
    });
    return list;
}

bool SoundEngine::renameRecording(const std::string& old_path, const std::string& new_title, std::string& out_new_path) {
    std::string clean = sanitizeTitle(new_title);
    if (clean.empty()) return false;

    std::error_code ec;
    fs::path old_p(old_path);
    fs::path new_p = old_p.parent_path() / (clean + ".wav");
    if (new_p == old_p) {
        out_new_path = old_path;
        return true;
    }
    if (fs::exists(new_p, ec)) return false;

    fs::rename(old_p, new_p, ec);
    if (ec) return false;

    // Also rename markers sidecar if present
    fs::path old_m(markersSidecarPath(old_path));
    if (fs::exists(old_m, ec)) {
        fs::rename(old_m, markersSidecarPath(new_p.string()), ec);
    }

    out_new_path = new_p.string();
    return true;
}

bool SoundEngine::deleteRecording(const std::string& path) {
    std::error_code ec;
    bool ok = fs::remove(path, ec) && !ec;
    fs::remove(markersSidecarPath(path), ec);
    return ok;
}

void SoundEngine::openRecordingsFolder() {
    std::string dir = recordingsDir();
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        pid_t pid2 = fork();
        if (pid2 == 0) {
            if (access("/usr/bin/vaxp-files", X_OK) == 0) {
                execl("/usr/bin/vaxp-files", "vaxp-files", dir.c_str(), static_cast<char*>(nullptr));
            }
            execlp("vaxp-files", "vaxp-files", dir.c_str(), static_cast<char*>(nullptr));
            execlp("xdg-open", "xdg-open", dir.c_str(), static_cast<char*>(nullptr));
            _exit(127);
        }
        _exit(0);
    } else if (pid > 0) {
        int status = 0;
        waitpid(pid, &status, 0);
    }
}

} // namespace vrec

