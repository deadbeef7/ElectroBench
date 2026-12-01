#pragma once

// Shared per-scene frame-time statistics and GPU timers for the ports.
//
// Average FPS alone hides the stutter old hardware is prone to, and it cannot
// tell a CPU-bound scene from a GPU-bound one. Both port scenes therefore
// record their frame times and, when the driver supports it, the time the GPU
// actually spent executing the frame. A per-second log line reports the
// average, the 1% low (what a slow frame delivers) and the p99/p99.9 frame
// times; the results line repeats them once for the whole run.
//
// This is the ports' counterpart of lib/framestats.hxx on the PC build. It
// differs where the hardware does: vitaGL's GXM backend has no query objects,
// so the timer reports itself unavailable there instead of inventing a number.
// On Android GL_TIME_ELAPSED is core GL ES 3.0, which is the context the port
// creates (see android/include/GL/glew.h).

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <vector>

#include <GL/glew.h>

// GL ES 3.0 has the timer-query entry points but the NDK headers leave
// GL_TIME_ELAPSED to the extension headers, so spell the value out.
#ifndef GL_TIME_ELAPSED
#define GL_TIME_ELAPSED 0x88BF
#endif

namespace framestats {

struct Stats {
  std::vector<float> frames; // seconds per frame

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

  void Format(char *buf, size_t len, const char *scene) const {
    if (frames.empty()) {
      std::snprintf(buf, len, "frame timing (%s): no frames recorded", scene);
      return;
    }
    double avg = AverageFps();
    std::snprintf(buf, len,
                  "frame timing (%s): %zu frames | average %.1f FPS (%.2f ms) | "
                  "1%% low %.1f FPS | p99 %.2f ms | p99.9 %.2f ms",
                  scene, frames.size(), avg,
                  1000.0 / (avg > 0.0 ? avg : 1.0), LowFps(),
                  PercentileMs(0.99), PercentileMs(0.999));
  }

  void Print(const char *scene) const {
    char line[256];
    Format(line, sizeof(line), scene);
    std::printf("%s\n", line);
    std::fflush(stdout);
  }
};

// GL_TIME_ELAPSED timer with a small query ring, so reading a result never
// stalls the frame being submitted: results are collected a few frames later,
// once the driver reports them available. On the Vita there are no query
// objects to begin with, so Init() leaves the timer unavailable and every
// method is a no-op.
class GpuTimer {
 public:
  static const int kRing = 8;

  bool ready = false;
  bool active = false;
#if !defined(ELECTROBENCH_VITA)
  GLuint queries[kRing] = {0};
#endif
  int head = 0;
  int pending = 0;
  double lastMs = 0.0;
  double totalMs = 0.0;
  long long samples = 0;

  void Init() {
#if defined(ELECTROBENCH_VITA)
    // vitaGL reports GL 3.3 through the shim header but its GXM backend has no
    // query objects; saying so here keeps the scenes from calling into it.
    ready = false;
#else
    if (ready) return;
    glGenQueries(kRing, queries);
    ready = true;
#endif
  }

  bool Available() const { return ready; }

  void Begin() {
#if !defined(ELECTROBENCH_VITA)
    if (!ready || active) return;
    if (pending >= kRing) Collect();
    if (pending >= kRing) return;
    glBeginQuery(GL_TIME_ELAPSED, queries[(head + pending) % kRing]);
    active = true;
#endif
  }

  void End() {
#if !defined(ELECTROBENCH_VITA)
    if (!ready || !active) return;
    glEndQuery(GL_TIME_ELAPSED);
    active = false;
    pending++;
#endif
  }

  void Collect() {
#if !defined(ELECTROBENCH_VITA)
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
#endif
  }

  double LastMs() {
    Collect();
    return lastMs;
  }

  double AverageMs() {
    Collect();
    return samples > 0 ? totalMs / (double)samples : 0.0;
  }

  long long Samples() {
    Collect();
    return samples;
  }
};

}  // namespace framestats
