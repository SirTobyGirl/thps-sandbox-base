// Headless end-to-end test for VideoRecorder: encodes synthetic RGBA frames + 44.1 kHz stereo PCM audio
// using the detected system encoder (ffmpeg or gst-launch-1.0), verifies the output file magic & size,
// and ensures temporary files are cleaned up. Exits 0 with SKIP if no encoder is installed.
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include "video_recorder.h"

int main() {
  const thps::VideoBackend backend = thps::VideoRecorder::detect_backend();
  if (backend == thps::VideoBackend::None) {
    std::puts("SKIP: no video encoder (ffmpeg or gst-launch-1.0) on PATH");
    return 0;
  }

  const std::filesystem::path tmp_dir = std::filesystem::temp_directory_path();
  const std::string ext = thps::VideoRecorder::default_extension(backend);
  const std::string out_av = (tmp_dir / ("thps_video_recorder_av_test" + ext)).string();
  const std::string out_v = (tmp_dir / ("thps_video_recorder_v_test" + ext)).string();
  std::error_code ec;
  std::filesystem::remove(out_av, ec);
  std::filesystem::remove(out_v, ec);

  // 1) Video + Audio mux test (1 second @ 30 fps, 64x64)
  {
    thps::VideoRecorder rec;
    std::string err;
    if (!rec.start(64, 64, 30, true, out_av, &err)) {
      std::fprintf(stderr, "VideoRecorder::start (A/V) failed: %s\n", err.c_str());
      return 1;
    }

    std::vector<int16_t> pcm(1470 * 2);  // 44100 / 30 = 1470 stereo frames per video frame
    for (int f = 0; f < 30; ++f) {
      std::vector<uint8_t> frame(64u * 64u * 4u);
      for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
          const size_t idx = (static_cast<size_t>(y) * 64u + static_cast<size_t>(x)) * 4u;
          frame[idx + 0] = static_cast<uint8_t>((x * 4 + f * 8) & 0xFF);
          frame[idx + 1] = static_cast<uint8_t>((y * 4) & 0xFF);
          frame[idx + 2] = 200;
          frame[idx + 3] = 255;
        }
      }
      if (!rec.push_frame(std::move(frame), true, true)) {
        std::fprintf(stderr, "push_frame failed at frame %d\n", f);
        return 1;
      }
      for (int i = 0; i < 1470; ++i) {
        const double t = static_cast<double>(f * 1470 + i) / 44100.0;
        const int16_t s = static_cast<int16_t>(std::sin(t * 2.0 * 3.14159265358979 * 440.0) * 8000.0);
        pcm[static_cast<size_t>(i) * 2u] = s;
        pcm[static_cast<size_t>(i) * 2u + 1u] = s;
      }
      rec.push_audio(pcm.data(), 1470);
    }

    if (!rec.stop(&err)) {
      std::fprintf(stderr, "VideoRecorder::stop (A/V) failed: %s\n", err.c_str());
      return 1;
    }
    if (rec.frames_submitted() != 30) {
      std::fprintf(stderr, "expected 30 submitted frames, got %llu\n", static_cast<unsigned long long>(rec.frames_submitted()));
      return 1;
    }
  }

  // Verify output exists, is non-empty, and has expected container header magic.
  const uintmax_t av_size = std::filesystem::file_size(out_av, ec);
  if (ec || av_size < 1000) {
    std::fprintf(stderr, "A/V output missing or too small (%ju bytes)\n", av_size);
    return 1;
  }
  {
    std::FILE* fp = std::fopen(out_av.c_str(), "rb");
    if (!fp) { std::fprintf(stderr, "cannot open %s\n", out_av.c_str()); return 1; }
    uint8_t hdr[12] = {};
    const size_t n = std::fread(hdr, 1, sizeof hdr, fp);
    std::fclose(fp);
    if (n < 8) { std::fprintf(stderr, "short header in %s\n", out_av.c_str()); return 1; }
    if (backend == thps::VideoBackend::GStreamer) {
      if (hdr[0] != 'O' || hdr[1] != 'g' || hdr[2] != 'g' || hdr[3] != 'S') {
        std::fprintf(stderr, "expected OggS magic in %s\n", out_av.c_str());
        return 1;
      }
    } else if (backend == thps::VideoBackend::Ffmpeg) {
      if (hdr[4] != 'f' || hdr[5] != 't' || hdr[6] != 'y' || hdr[7] != 'p') {
        std::fprintf(stderr, "expected MP4 ftyp magic in %s\n", out_av.c_str());
        return 1;
      }
    }
  }

  // 2) Video-only test (has_audio = false)
  {
    thps::VideoRecorder rec;
    std::string err;
    if (!rec.start(64, 64, 30, false, out_v, &err)) {
      std::fprintf(stderr, "VideoRecorder::start (video-only) failed: %s\n", err.c_str());
      return 1;
    }
    for (int f = 0; f < 10; ++f) {
      std::vector<uint8_t> frame(64u * 64u * 4u, static_cast<uint8_t>(f * 20));
      rec.push_frame(std::move(frame), false, true);
    }
    if (!rec.stop(&err)) {
      std::fprintf(stderr, "VideoRecorder::stop (video-only) failed: %s\n", err.c_str());
      return 1;
    }
  }
  const uintmax_t v_size = std::filesystem::file_size(out_v, ec);
  if (ec || v_size < 200) {
    std::fprintf(stderr, "video-only output missing or too small (%ju bytes)\n", v_size);
    return 1;
  }

  std::filesystem::remove(out_av, ec);
  std::filesystem::remove(out_v, ec);

  std::printf("video_recorder_headless OK (%s): A/V %ju bytes, video-only %ju bytes\n", thps::VideoRecorder::backend_name(backend), av_size, v_size);
  return 0;
}
