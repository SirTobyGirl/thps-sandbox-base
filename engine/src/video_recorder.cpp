#include "video_recorder.h"

#if defined(_WIN32) || defined(__ANDROID__)

#include <cstdlib>
#include <ctime>
#include <filesystem>

namespace thps {

VideoRecorder::~VideoRecorder() = default;

VideoBackend VideoRecorder::detect_backend() { return VideoBackend::None; }

const char* VideoRecorder::backend_name(VideoBackend b) {
  switch (b) {
    case VideoBackend::Ffmpeg: return "ffmpeg";
    case VideoBackend::GStreamer: return "gstreamer";
    default: return "none";
  }
}

const char* VideoRecorder::default_extension(VideoBackend b) {
  return b == VideoBackend::Ffmpeg ? ".mp4" : ".ogv";
}

std::string VideoRecorder::make_default_path(VideoBackend b) {
  std::filesystem::path dir = std::filesystem::temp_directory_path();
  const std::time_t now = std::time(nullptr);
  std::tm tm_buf{};
#if defined(_WIN32)
  localtime_s(&tm_buf, &now);
#else
  localtime_r(&now, &tm_buf);
#endif
  char stamp[64];
  std::snprintf(stamp, sizeof stamp, "thps_%04d%02d%02d_%02d%02d%02d%s", tm_buf.tm_year + 1900, tm_buf.tm_mon + 1, tm_buf.tm_mday,
                tm_buf.tm_hour, tm_buf.tm_min, tm_buf.tm_sec, default_extension(b));
  return (dir / stamp).string();
}

bool VideoRecorder::start(int /*width*/, int /*height*/, int /*fps*/, bool /*has_audio*/, const std::string& /*output_path*/, std::string* err) {
  if (err) *err = "live video recording is currently Linux-only";
  return false;
}

bool VideoRecorder::push_frame(std::vector<uint8_t> /*rgba*/, bool /*bottom_up*/, bool /*wait_if_full*/) { return false; }
void VideoRecorder::push_audio(const int16_t* /*samples*/, int /*frames*/) {}
bool VideoRecorder::stop(std::string* /*err*/) { return true; }
void VideoRecorder::writer_loop() {}
void VideoRecorder::cleanup_temps() {}

}  // namespace thps

#else  // POSIX desktop (Linux / macOS)

#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <utility>

namespace thps {

namespace {

constexpr size_t kMaxQueuedFrames = 30;

bool executable_on_path(const char* name) {
  const char* path_env = std::getenv("PATH");
  if (!path_env) return false;
  const std::string path_str(path_env);
  size_t start = 0;
  while (start <= path_str.size()) {
    const size_t colon = path_str.find(':', start);
    const std::string dir = (colon == std::string::npos) ? path_str.substr(start) : path_str.substr(start, colon - start);
    if (!dir.empty()) {
      const std::string full = dir + "/" + name;
      if (::access(full.c_str(), X_OK) == 0) return true;
    }
    if (colon == std::string::npos) break;
    start = colon + 1;
  }
  return false;
}

bool write_all(int fd, const uint8_t* data, size_t len) {
  size_t off = 0;
  while (off < len) {
    const ssize_t n = ::write(fd, data + off, len - off);
    if (n > 0) {
      off += static_cast<size_t>(n);
    } else if (n < 0 && errno == EINTR) {
      continue;
    } else {
      return false;
    }
  }
  return true;
}

// Spawns `argv[0]` with `argv`, optionally connecting `stdin_pipe_read_fd` to fd 0. Returns child pid or -1.
pid_t spawn_process(const std::vector<std::string>& args, int stdin_pipe_read_fd, int close_in_child_fd) {
  std::vector<char*> c_argv;
  c_argv.reserve(args.size() + 1);
  for (const std::string& a : args) c_argv.push_back(const_cast<char*>(a.c_str()));
  c_argv.push_back(nullptr);

  const pid_t pid = ::fork();
  if (pid < 0) return -1;
  if (pid == 0) {
    if (close_in_child_fd >= 0) ::close(close_in_child_fd);
    if (stdin_pipe_read_fd >= 0) {
      ::dup2(stdin_pipe_read_fd, STDIN_FILENO);
      ::close(stdin_pipe_read_fd);
    }
    ::execvp(c_argv[0], c_argv.data());
    ::_exit(127);
  }
  return pid;
}

int wait_process(pid_t pid) {
  if (pid <= 0) return -1;
  int status = 0;
  while (::waitpid(pid, &status, 0) < 0) {
    if (errno != EINTR) return -1;
  }
  if (WIFEXITED(status)) return WEXITSTATUS(status);
  return -1;
}

bool run_process_sync(const std::vector<std::string>& args) {
  const pid_t pid = spawn_process(args, -1, -1);
  if (pid < 0) return false;
  return wait_process(pid) == 0;
}

std::string replace_or_append_ext(const std::string& path, const char* ext) {
  const std::filesystem::path p(path);
  if (p.has_extension()) return path;
  return path + ext;
}

}  // namespace

VideoRecorder::~VideoRecorder() {
  if (active()) {
    stop(nullptr);
  }
}

VideoBackend VideoRecorder::detect_backend() {
  if (executable_on_path("ffmpeg")) return VideoBackend::Ffmpeg;
  if (executable_on_path("gst-launch-1.0")) return VideoBackend::GStreamer;
  return VideoBackend::None;
}

const char* VideoRecorder::backend_name(VideoBackend b) {
  switch (b) {
    case VideoBackend::Ffmpeg: return "ffmpeg";
    case VideoBackend::GStreamer: return "gstreamer";
    default: return "none";
  }
}

const char* VideoRecorder::default_extension(VideoBackend b) {
  switch (b) {
    case VideoBackend::Ffmpeg: return ".mp4";
    case VideoBackend::GStreamer: return ".ogv";
    default: return ".ogv";
  }
}

std::string VideoRecorder::make_default_path(VideoBackend b) {
  std::filesystem::path dir;
  if (const char* home = std::getenv("HOME"); home && *home) {
    dir = std::filesystem::path(home) / "Videos";
  } else {
    dir = "/tmp";
  }
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  if (ec) dir = "/tmp";

  const std::time_t now = std::time(nullptr);
  std::tm tm_buf{};
  localtime_r(&now, &tm_buf);
  char stamp[64];
  std::snprintf(stamp, sizeof stamp, "thps_%04d%02d%02d_%02d%02d%02d%s", tm_buf.tm_year + 1900, tm_buf.tm_mon + 1, tm_buf.tm_mday,
                tm_buf.tm_hour, tm_buf.tm_min, tm_buf.tm_sec, default_extension(b));
  return (dir / stamp).string();
}

bool VideoRecorder::start(int width, int height, int fps, bool has_audio, const std::string& output_path, std::string* err) {
  if (active()) {
    if (err) *err = "recording already active";
    return false;
  }

  backend_ = detect_backend();
  if (backend_ == VideoBackend::None) {
    if (err) *err = "no video encoder found (install ffmpeg or gst-launch-1.0)";
    return false;
  }

  // YUV420 codecs require even dimensions.
  width_ = width & ~1;
  height_ = height & ~1;
  fps_ = fps > 0 ? fps : kDefaultFps;
  if (width_ < 2 || height_ < 2) {
    if (err) *err = "invalid video dimensions";
    return false;
  }

  has_audio_ = has_audio;
  output_path_ = output_path.empty() ? make_default_path(backend_) : replace_or_append_ext(output_path, default_extension(backend_));

  std::error_code ec;
  const std::filesystem::path out_p(output_path_);
  if (out_p.has_parent_path()) {
    std::filesystem::create_directories(out_p.parent_path(), ec);
  }

  // When audio will be muxed at the end, encode live video into a sibling temp file first (single pipe = zero A/V deadlock).
  const std::string pid_tag = std::to_string(static_cast<int64_t>(::getpid()));
  temp_video_path_ = has_audio_ ? (output_path_ + ".tmp_v_" + pid_tag + default_extension(backend_)) : output_path_;
  temp_audio_path_ = has_audio_ ? (output_path_ + ".tmp_a_" + pid_tag + ".raw") : std::string();

  if (has_audio_) {
    std::lock_guard<std::mutex> lock(audio_mu_);
    audio_file_ = std::fopen(temp_audio_path_.c_str(), "wb");
    audio_bytes_written_ = 0;
    if (!audio_file_) {
      if (err) *err = "failed to open temp audio file: " + temp_audio_path_;
      return false;
    }
  }

  int pipe_fds[2] = {-1, -1};
  if (::pipe(pipe_fds) != 0) {
    if (err) *err = "pipe() failed";
    cleanup_temps();
    return false;
  }

  // Ignore SIGPIPE so encoder termination surfaces cleanly as EPIPE from write().
  ::signal(SIGPIPE, SIG_IGN);

  std::vector<std::string> args;
  if (backend_ == VideoBackend::Ffmpeg) {
    args = {
        "ffmpeg", "-y", "-loglevel", "error", "-f", "rawvideo", "-pix_fmt", "rgba", "-s",
        std::to_string(width_) + "x" + std::to_string(height_), "-r", std::to_string(fps_), "-i", "pipe:0", "-c:v", "libx264", "-preset",
        "veryfast", "-crf", "20", "-pix_fmt", "yuv420p", temp_video_path_,
    };
  } else {
    args = {
        "gst-launch-1.0",
        "-q",
        "fdsrc",
        "fd=0",
        "!",
        "rawvideoparse",
        "width=" + std::to_string(width_),
        "height=" + std::to_string(height_),
        "format=rgba",
        "framerate=" + std::to_string(fps_) + "/1",
        "!",
        "videoconvert",
        "!",
        "theoraenc",
        "bitrate=4000",
        "speed-level=1",
        "!",
        "oggmux",
        "!",
        "filesink",
        "location=" + temp_video_path_,
    };
  }

  const pid_t pid = spawn_process(args, pipe_fds[0], pipe_fds[1]);
  ::close(pipe_fds[0]);
  if (pid < 0) {
    ::close(pipe_fds[1]);
    if (err) *err = "failed to spawn " + std::string(backend_name(backend_));
    cleanup_temps();
    return false;
  }

  video_pipe_fd_ = pipe_fds[1];
  child_pid_ = static_cast<int>(pid);
  pipe_error_.store(false, std::memory_order_relaxed);
  frames_submitted_.store(0, std::memory_order_relaxed);
  frames_dropped_.store(0, std::memory_order_relaxed);

  {
    std::lock_guard<std::mutex> lock(queue_mu_);
    queue_.clear();
    stopping_ = false;
  }

  active_.store(true, std::memory_order_release);
  writer_thread_ = std::thread(&VideoRecorder::writer_loop, this);
  return true;
}

bool VideoRecorder::push_frame(std::vector<uint8_t> rgba, bool bottom_up, bool wait_if_full) {
  if (!active() || pipe_error_.load(std::memory_order_relaxed)) return false;
  const size_t expected = static_cast<size_t>(width_) * static_cast<size_t>(height_) * 4u;
  if (rgba.size() != expected) return false;

  {
    std::unique_lock<std::mutex> lock(queue_mu_);
    if (wait_if_full) {
      queue_cv_.wait(lock, [&] { return stopping_ || pipe_error_.load(std::memory_order_relaxed) || queue_.size() < kMaxQueuedFrames; });
    }
    if (stopping_ || pipe_error_.load(std::memory_order_relaxed)) return false;
    if (queue_.size() >= kMaxQueuedFrames) {
      frames_dropped_.fetch_add(1, std::memory_order_relaxed);
      return false;
    }
    queue_.push_back(QueuedFrame{std::move(rgba), bottom_up});
  }
  frames_submitted_.fetch_add(1, std::memory_order_relaxed);
  queue_cv_.notify_all();
  return true;
}

void VideoRecorder::push_audio(const int16_t* samples, int frames) {
  if (!active() || !has_audio_ || !samples || frames <= 0) return;
  std::lock_guard<std::mutex> lock(audio_mu_);
  if (!audio_file_) return;
  const size_t bytes = static_cast<size_t>(frames) * 2u * sizeof(int16_t);
  const size_t wrote = std::fwrite(samples, 1, bytes, audio_file_);
  audio_bytes_written_ += wrote;
}

void VideoRecorder::writer_loop() {
  const size_t row_bytes = static_cast<size_t>(width_) * 4u;
  std::vector<uint8_t> flipped(row_bytes * static_cast<size_t>(height_));

  while (true) {
    QueuedFrame item;
    {
      std::unique_lock<std::mutex> lock(queue_mu_);
      queue_cv_.wait(lock, [&] { return stopping_ || !queue_.empty(); });
      if (queue_.empty()) {
        if (stopping_) break;
        continue;
      }
      item = std::move(queue_.front());
      queue_.pop_front();
    }
    queue_cv_.notify_all();

    if (pipe_error_.load(std::memory_order_relaxed) || video_pipe_fd_ < 0) continue;

    const uint8_t* src = item.rgba.data();
    const uint8_t* out = src;
    if (item.bottom_up) {
      for (int y = 0; y < height_; ++y) {
        const uint8_t* src_row = src + static_cast<size_t>(height_ - 1 - y) * row_bytes;
        uint8_t* dst_row = flipped.data() + static_cast<size_t>(y) * row_bytes;
        std::memcpy(dst_row, src_row, row_bytes);
      }
      out = flipped.data();
    }

    if (!write_all(video_pipe_fd_, out, row_bytes * static_cast<size_t>(height_))) {
      pipe_error_.store(true, std::memory_order_relaxed);
      queue_cv_.notify_all();
    }
  }
}

void VideoRecorder::cleanup_temps() {
  {
    std::lock_guard<std::mutex> lock(audio_mu_);
    if (audio_file_) {
      std::fclose(audio_file_);
      audio_file_ = nullptr;
    }
  }
  std::error_code ec;
  if (!temp_audio_path_.empty()) {
    std::filesystem::remove(temp_audio_path_, ec);
    temp_audio_path_.clear();
  }
  if (!temp_video_path_.empty() && temp_video_path_ != output_path_) {
    std::filesystem::remove(temp_video_path_, ec);
  }
  temp_video_path_.clear();
}

bool VideoRecorder::stop(std::string* err) {
  if (!active_.exchange(false, std::memory_order_acq_rel)) return true;

  {
    std::lock_guard<std::mutex> lock(queue_mu_);
    stopping_ = true;
  }
  queue_cv_.notify_all();
  if (writer_thread_.joinable()) writer_thread_.join();

  if (video_pipe_fd_ >= 0) {
    ::close(video_pipe_fd_);
    video_pipe_fd_ = -1;
  }

  const int enc_rc = wait_process(static_cast<pid_t>(child_pid_));
  child_pid_ = -1;

  uint64_t audio_bytes = 0;
  {
    std::lock_guard<std::mutex> lock(audio_mu_);
    if (audio_file_) {
      std::fflush(audio_file_);
      std::fclose(audio_file_);
      audio_file_ = nullptr;
    }
    audio_bytes = audio_bytes_written_;
  }

  bool ok = (enc_rc == 0) && !pipe_error_.load(std::memory_order_relaxed);
  if (!ok) {
    if (err) *err = "video encoder exited with code " + std::to_string(enc_rc);
    cleanup_temps();
    return false;
  }

  // If audio was captured, fast stream-copy mux the encoded video + PCM audio into `output_path_`.
  if (has_audio_ && temp_video_path_ != output_path_) {
    if (audio_bytes > 0) {
      std::vector<std::string> mux_args;
      if (backend_ == VideoBackend::Ffmpeg) {
        mux_args = {
            "ffmpeg", "-y", "-loglevel", "error", "-i", temp_video_path_, "-f", "s16le", "-ar",
            std::to_string(kAudioSampleRate), "-ac", "2", "-i", temp_audio_path_, "-c:v", "copy", "-c:a", "aac", "-b:a", "160k",
            "-shortest", output_path_,
        };
      } else {
        mux_args = {
            "gst-launch-1.0",
            "-q",
            "oggmux",
            "name=mux",
            "!",
            "filesink",
            "location=" + output_path_,
            "filesrc",
            "location=" + temp_video_path_,
            "!",
            "oggdemux",
            "!",
            "queue",
            "!",
            "mux.",
            "filesrc",
            "location=" + temp_audio_path_,
            "!",
            "rawaudioparse",
            "format=pcm",
            "pcm-format=s16le",
            "sample-rate=" + std::to_string(kAudioSampleRate),
            "num-channels=2",
            "!",
            "audioconvert",
            "!",
            "vorbisenc",
            "!",
            "queue",
            "!",
            "mux.",
        };
      }

      if (!run_process_sync(mux_args)) {
        // Fallback: keep the video-only track rather than losing the entire clip.
        std::error_code ec;
        std::filesystem::rename(temp_video_path_, output_path_, ec);
        if (err) *err = "audio mux failed; saved video-only file";
        ok = !ec;
      }
    } else {
      // No audio samples arrived (e.g., muted): rename temp video directly to final path.
      std::error_code ec;
      std::filesystem::rename(temp_video_path_, output_path_, ec);
      if (ec) {
        if (err) *err = "failed to finalize output video: " + ec.message();
        ok = false;
      }
    }
  }

  cleanup_temps();
  return ok;
}

}  // namespace thps

#endif  // !defined(_WIN32) && !defined(__ANDROID__)
