#pragma once
/// @file sound_engine.hpp
/// @brief Studio-grade PulseAudio recording (WAV PCM, gain, noise gate, pause/resume, markers, VU)
///        and playback engine (click-to-seek, variable speed, waveform peaks) for VAXP Sound Recorder.

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace vrec {

enum class QualityPreset : uint8_t {
    StudioStereo = 0, // 48 kHz, Stereo, 16-bit PCM WAV
    VoiceMono    = 1, // 44.1 kHz, Mono, 16-bit PCM WAV
    HiResStereo  = 2, // 96 kHz, Stereo, 16-bit PCM WAV
};

struct RecordingItem {
    std::string        title;
    std::string        path;
    std::string        date_str;
    std::string        file_size_str;
    uint64_t           mtime_epoch  = 0;
    uint64_t           size_bytes   = 0;
    double             duration_sec = 0.0;
    uint32_t           sample_rate  = 48000;
    uint16_t           channels     = 2;
    std::vector<float> waveform; ///< Normalized 0..1 envelope bars (96 bars)
    std::vector<double> markers; ///< Chapter marker timestamps in seconds
};

struct MeterSnapshot {
    float rms_l    = 0.0f;
    float rms_r    = 0.0f;
    float db_l     = -60.0f;
    float db_r     = -60.0f;
    bool  clipping = false;
};

class SoundEngine {
public:
    SoundEngine() = default;
    ~SoundEngine();

    SoundEngine(const SoundEngine&) = delete;
    SoundEngine& operator=(const SoundEngine&) = delete;

    // ── Recording Controls ──
    bool startRecording(QualityPreset preset, std::string& out_error);
    void togglePauseRecording();
    std::string stopRecording(); // returns saved file path (or empty)
    void addMarker();

    [[nodiscard]] bool   isRecording() const noexcept { return rec_active_.load(std::memory_order_acquire); }
    [[nodiscard]] bool   isRecordingPaused() const noexcept { return rec_paused_.load(std::memory_order_acquire); }
    [[nodiscard]] double recordingElapsed() const noexcept { return rec_elapsed_sec_.load(std::memory_order_acquire); }

    void setInputGain(float gain) noexcept;
    [[nodiscard]] float inputGain() const noexcept { return input_gain_.load(std::memory_order_acquire); }
    void setNoiseGate(bool on) noexcept { noise_gate_.store(on, std::memory_order_release); }
    [[nodiscard]] bool noiseGate() const noexcept { return noise_gate_.load(std::memory_order_acquire); }

    [[nodiscard]] std::vector<float>  liveWaveformSnapshot();
    [[nodiscard]] std::vector<double> liveMarkersSnapshot();

    // ── Playback Controls ──
    bool playFile(const std::string& path, std::string& out_error);
    void togglePlayPause();
    void stopPlayback();
    void seekFraction(double frac);
    void skipSeconds(double delta_sec);
    void setPlaybackSpeed(float speed) noexcept;

    [[nodiscard]] bool   isPlaying() const noexcept { return play_active_.load(std::memory_order_acquire) && !play_paused_.load(std::memory_order_acquire); }
    [[nodiscard]] bool   isPlaybackLoaded() const noexcept { return play_active_.load(std::memory_order_acquire); }
    [[nodiscard]] double playbackPosition() const noexcept { return play_pos_sec_.load(std::memory_order_acquire); }
    [[nodiscard]] double playbackDuration() const noexcept { return play_dur_sec_.load(std::memory_order_acquire); }
    [[nodiscard]] float  playbackSpeed() const noexcept { return play_speed_.load(std::memory_order_acquire); }
    [[nodiscard]] std::string playingPath();

    // ── Live Metering ──
    [[nodiscard]] MeterSnapshot meterSnapshot();

    // ── Library Utilities ──
    [[nodiscard]] static std::string recordingsDir();
    [[nodiscard]] static std::vector<RecordingItem> listRecordings();
    [[nodiscard]] static bool renameRecording(const std::string& old_path, const std::string& new_title, std::string& out_new_path);
    [[nodiscard]] static bool deleteRecording(const std::string& path);
    static void openRecordingsFolder();
    [[nodiscard]] static std::string formatDuration(double sec, bool show_tenths = false);
    [[nodiscard]] static const char* presetLabel(QualityPreset p) noexcept;

private:
    void recordLoop(QualityPreset preset, std::string file_path);
    void playbackLoop(std::string file_path);

    // Recording state
    std::atomic<bool>   rec_active_{false};
    std::atomic<bool>   rec_paused_{false};
    std::atomic<bool>   rec_stop_req_{false};
    std::atomic<double> rec_elapsed_sec_{0.0};
    std::atomic<float>  input_gain_{1.0f};
    std::atomic<bool>   noise_gate_{false};
    std::thread         rec_thread_;
    std::mutex          rec_mu_;
    std::string         rec_current_path_;
    std::vector<float>  rec_live_wave_;
    std::vector<double> rec_live_markers_;

    // Playback state
    std::atomic<bool>   play_active_{false};
    std::atomic<bool>   play_paused_{false};
    std::atomic<bool>   play_stop_req_{false};
    std::atomic<double> play_pos_sec_{0.0};
    std::atomic<double> play_dur_sec_{0.0};
    std::atomic<float>  play_speed_{1.0f};
    std::atomic<double> play_seek_req_{-1.0};
    std::thread         play_thread_;
    std::mutex          play_mu_;
    std::string         play_path_;

    // Shared real-time VU meter
    std::mutex    meter_mu_;
    MeterSnapshot meter_{};
};

} // namespace vrec

