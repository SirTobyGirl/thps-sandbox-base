// Live gameplay video + audio recorder for thps_viewer.
// Encodes raw RGBA frames on a background thread using `ffmpeg` (H.264/AAC -> .mp4) if available,
// falling back to `gst-launch-1.0` (Theora/Vorbis -> .ogv), while teeing 44.1 kHz stereo PCM audio
// into a temporary file and stream-copy muxing on stop for deadlock-free A/V sync.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace thps {

enum class VideoBackend : uint8_t {
  None = 0,
  Ffmpeg,     // H.264 + AAC (.mp4)
  GStreamer,  // Theora + Vorbis (.ogv)
};

class VideoRecorder {
 public:
  static constexpr int kDefaultFps = 30;
  static constexpr int kAudioSampleRate = 44100;

  VideoRecorder() = default;
  ~VideoRecorder();

  VideoRecorder(const VideoRecorder&) = delete;
  VideoRecorder& operator=(const VideoRecorder&) = delete;

  // Detects the best installed backend on PATH (`ffmpeg` preferred, else `gst-launch-1.0`).
  static VideoBackend detect_backend();
  static const char* backend_name(VideoBackend b);
  static const char* default_extension(VideoBackend b);

  // Generates a timestamped output path outside the workspace (~/Videos/thps_YYYYMMDD_HHMMSS.<ext>, fallback /tmp).
  static std::string make_default_path(VideoBackend b);

  // Starts recording `width` x `height` RGBA frames at `fps` into `output_path` (auto-generated if empty).
  // `has_audio` enables the temp PCM audio stream for muxing on stop.
  bool start(int width, int height, int fps, bool has_audio, const std::string& output_path, std::string* err);

  // Enqueues one RGBA frame (`width * height * 4` bytes). If `bottom_up` is true (glReadPixels), the
  // background thread flips it vertically before encoding. When `wait_if_full` is false (live play),
  // returns false immediately if the queue is full so the render thread never stalls.
  bool push_frame(std::vector<uint8_t> rgba, bool bottom_up = true, bool wait_if_full = false);

  // Appends interleaved stereo int16 PCM samples at 44.1 kHz (thread-safe; called from SDL's audio thread).
  void push_audio(const int16_t* samples, int frames);

  // Stops encoding, muxes audio if captured, removes temp files, and returns true on clean save.
  bool stop(std::string* err = nullptr);

  bool active() const { return active_.load(std::memory_order_acquire); }
  int width() const { return width_; }
  int height() const { return height_; }
  int fps() const { return fps_; }
  uint64_t frames_submitted() const { return frames_submitted_.load(std::memory_order_relaxed); }
  uint64_t frames_dropped() const { return frames_dropped_.load(std::memory_order_relaxed); }
  double recorded_seconds() const {
    return fps_ > 0 ? static_cast<double>(frames_submitted_.load(std::memory_order_relaxed)) / static_cast<double>(fps_) : 0.0;
  }
  const std::string& output_path() const { return output_path_; }
  VideoBackend backend() const { return backend_; }

 private:
  struct QueuedFrame {
    std::vector<uint8_t> rgba;
    bool bottom_up = true;
  };

  void writer_loop();
  void cleanup_temps();

  VideoBackend backend_ = VideoBackend::None;
  int width_ = 0;
  int height_ = 0;
  int fps_ = kDefaultFps;
  bool has_audio_ = false;

  std::string output_path_;
  std::string temp_video_path_;
  std::string temp_audio_path_;

  int video_pipe_fd_ = -1;
  int child_pid_ = -1;

  std::mutex queue_mu_;
  std::condition_variable queue_cv_;
  std::deque<QueuedFrame> queue_;
  bool stopping_ = false;
  std::thread writer_thread_;
  std::atomic<bool> pipe_error_{false};

  std::mutex audio_mu_;
  std::FILE* audio_file_ = nullptr;
  uint64_t audio_bytes_written_ = 0;

  std::atomic<bool> active_{false};
  std::atomic<uint64_t> frames_submitted_{0};
  std::atomic<uint64_t> frames_dropped_{0};
};

}  // namespace thps
