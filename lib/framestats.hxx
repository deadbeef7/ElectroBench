#pragma once

// Per-frame statistics for the desktop build's benchmark run.
//
// Average FPS alone hides the stutter a heavy scene is prone to, and it cannot
// tell a CPU-bound scene from a GPU-bound one. Each scene therefore records its
// own frame times and, when the driver has GL 3.3 timer queries, the time the
// GPU actually spent executing the frame; the combined results screen reports
// the average, the 1% low (what a slow frame delivers) and the p99 frame time
// next to the GPU's own average.
//
// This is the desktop counterpart of ports/vita/src/frame_stats.hxx; the ports
// carry the same three numbers into their results screens.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <vector>

#include <GL/glew.h>

namespace framestats {

struct Stats {
  std::vector<float> frames;  // seconds per frame

  Stats() { frames.reserve(8192); }

  void Reset() { frames.clear(); }

  void Add(double seconds) {
    if (seconds > 0.0 && seconds < 60.0) frames.push_back((float)seconds);
  }

  bool Empty() const { return frames.empty(); }

  double AverageFps() const {
    double sum = 0.0;
    for (float f : frames) sum += f;
    return sum > 0.0 && !frames.empty() ? (double)frames.size() / sum : 0.0;
  }

  // Frame time at a percentile of the sorted frame times, in milliseconds.
  double PercentileMs(double p) const {
    if (frames.empty()) return 0.0;
    std::vector<float> sorted = frames;
    std::sort(sorted.begin(), sorted.end());
    double idx = p * (double)(sorted.size() - 1);
    size_t i = (size_t)std::floor(idx);
    double a = sorted[i];
    double b = i + 1 < sorted.size() ? sorted[i + 1] : a;
    return (a + (b - a) * (idx - (double)i)) * 1000.0;
  }

  // The FPS implied by the slowest `fraction` of frames (the usual "1% low":
  // the mean frame time of the worst 1% of the run, inverted).
  double LowFps(double fraction = 0.01) const {
    if (frames.empty()) return 0.0;
    std::vector<float> sorted = frames;
    std::sort(sorted.begin(), sorted.end(), std::greater<float>());
    size_t n = (size_t)std::lround((double)sorted.size() * fraction);
    if (n < 1) n = 1;
    if (n > sorted.size()) n = sorted.size();
    double sum = 0.0;
    for (size_t i = 0; i < n; i++) sum += sorted[i];
    return sum > 0.0 ? (double)n / sum : 0.0;
  }
};

// GL_TIME_ELAPSED timer with a small query ring, so reading a result never
// stalls the frame being submitted: results are collected a few frames later,
// once the driver reports them available.
class GpuTimer {
 public:
  static const int kRing = 8;

  bool ready = false;
  bool active = false;
  GLuint queries[kRing] = {0};
  int head = 0;
  int pending = 0;
  double lastMs = 0.0;
  double totalMs = 0.0;
  long long samples = 0;

  void Init() {
    if (ready) return;
    glGenQueries(kRing, queries);
    ready = true;
  }

  bool Available() const { return ready; }

  void Begin() {
    if (!ready) Init();
    if (active) return;
    if (pending >= kRing) Collect();
    if (pending >= kRing) return;
    glBeginQuery(GL_TIME_ELAPSED, queries[(head + pending) % kRing]);
    active = true;
  }

  void End() {
    if (!ready || !active) return;
    glEndQuery(GL_TIME_ELAPSED);
    active = false;
    pending++;
  }

  void Collect() {
    if (!ready) return;
    while (pending > 0) {
      GLuint id = queries[head % kRing];
      GLuint available = 0;
      glGetQueryObjectuiv(id, GL_QUERY_RESULT_AVAILABLE, &available);
      if (!available) break;
      GLuint ns = 0;
      glGetQueryObjectuiv(id, GL_QUERY_RESULT, &ns);
      head = (head + 1) % kRing;
      pending--;
      double ms = (double)ns / 1.0e6;
      // Some drivers hand back a clock reading instead of an elapsed interval
      // for the first query of a context. No frame of this benchmark can take
      // ten seconds, so drop such a sample rather than let it poison the mean.
      if (ms < 0.0 || ms > 10000.0) continue;
      lastMs = ms;
      totalMs += lastMs;
      samples++;
    }
  }

  double LastMs() {
    Collect();
    return lastMs;
  }

  double AverageMs() {
    Collect();
    return samples > 0 ? totalMs / (double)samples : 0.0;
  }

  long long SampleCount() {
    Collect();
    return samples;
  }
};

// One scene's contribution to the combined results card.
struct Summary {
  bool ran = false;
  long long frames = 0;
  double avgMs = 0.0;   // mean frame time
  double lowFps = 0.0;  // 1% low
  double p99Ms = 0.0;
  double gpuMs = 0.0;
  long long gpuSamples = 0;
  bool gpuAvailable = false;
};

inline void Reset(Summary &s) { s = Summary(); }

inline void Fill(Summary &s, const Stats &stats, GpuTimer &gpu) {
  s.ran = !stats.Empty();
  s.frames = (long long)stats.frames.size();
  const double fps = stats.AverageFps();
  s.avgMs = fps > 0.0 ? 1000.0 / fps : 0.0;
  s.lowFps = stats.LowFps();
  s.p99Ms = stats.PercentileMs(0.99);
  s.gpuAvailable = gpu.Available();
  s.gpuSamples = gpu.SampleCount();
  s.gpuMs = gpu.AverageMs();
}

// Folds one scene into an accumulator, so the card can report the whole run:
// frames are added, the worst p99 and the worst 1% low survive, and the GPU
// times are averaged by their own sample count.
inline void Accumulate(Summary &acc, const Summary &s) {
  if (!s.ran) return;
  const double accMs = acc.avgMs * (double)acc.frames;
  acc.frames += s.frames;
  if (acc.frames > 0)
    acc.avgMs = (accMs + s.avgMs * (double)s.frames) / (double)acc.frames;
  acc.p99Ms = std::max(acc.p99Ms, s.p99Ms);
  acc.lowFps = acc.lowFps > 0.0 ? std::min(acc.lowFps, s.lowFps) : s.lowFps;
  if (s.gpuSamples > 0) {
    const double total = acc.gpuMs * (double)acc.gpuSamples +
                         s.gpuMs * (double)s.gpuSamples;
    acc.gpuSamples += s.gpuSamples;
    acc.gpuMs = total / (double)acc.gpuSamples;
  }
  acc.gpuAvailable = acc.gpuAvailable || s.gpuAvailable;
  acc.ran = true;
}

// "Frame times : 16.7 ms avg | 1% low 41.2 FPS | p99 24.9 ms"
inline void FormatFrame(const Summary &s, char *buf, size_t len) {
  std::snprintf(buf, len, "Frame times : %.1f ms avg | 1%% low %.1f FPS | p99 %.1f ms",
                s.avgMs, s.lowFps, s.p99Ms);
}

// "GPU time    : 12.4 ms average over 2710 frames"
inline void FormatGpu(const Summary &s, char *buf, size_t len) {
  if (s.gpuSamples > 0)
    std::snprintf(buf, len, "GPU time    : %.1f ms average over %lld frames",
                  s.gpuMs, s.gpuSamples);
  else
    std::snprintf(buf, len, "GPU time    : timer queries unavailable");
}

inline void Print(const Summary &s, const char *scene) {
  if (!s.ran) {
    std::printf("frame timing (%s): no frames recorded\n", scene);
    std::fflush(stdout);
    return;
  }
  char frame[192], gpu[160];
  FormatFrame(s, frame, sizeof(frame));
  FormatGpu(s, gpu, sizeof(gpu));
  std::printf("frame timing (%s): %lld frames | %.2f ms avg | 1%% low %.1f FPS | "
              "p99 %.2f ms | GPU %s\n",
              scene, s.frames, s.avgMs, s.lowFps, s.p99Ms,
              s.gpuSamples > 0 ? "measured" : "unavailable");
  std::printf("%s | %s\n", frame, gpu);
  std::fflush(stdout);
}

}  // namespace framestats
