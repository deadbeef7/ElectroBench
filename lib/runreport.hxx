// Per-run results shared between main.cxx and the three scenes: the finished
// scene results, the frame-time series for the results-card graph, the
// --json export and the persistent history that gives "vs last run" deltas.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <string>
#include <vector>

#include <SDL2/SDL.h>

#include "framestats.hxx"
#include "hardware.hxx"

namespace runreport {

struct SceneResult {
  bool ran = false;
  double score = 0.0, fps = 0.0;
  double frameMsAvg = 0.0, lowFps = 0.0, p99Ms = 0.0, p999Ms = 0.0;
  double gpuMs = 0.0;
  long long gpuFrames = 0;
  size_t frames = 0;
};

inline constexpr int kSceneCount = 4;

inline std::array<SceneResult, kSceneCount> &results() {
  static std::array<SceneResult, kSceneCount> r;
  return r;
}

// Frame times in seconds, one entry per frame, as recorded by each scene.
inline std::array<std::vector<float>, kSceneCount> &frameSeries() {
  static std::array<std::vector<float>, kSceneCount> s;
  return s;
}

inline std::string &jsonPath() {
  static std::string p;
  return p;
}
inline int &runWidth() {
  static int w = 0;
  return w;
}
inline int &runHeight() {
  static int h = 0;
  return h;
}

inline bool &compareValid() {
  static bool v = false;
  return v;
}
inline double &comparePrevScore() {
  static double v = 0.0;
  return v;
}
inline double &compareDeltaPct() {
  static double v = 0.0;
  return v;
}
inline std::string &comparePrevTime() {
  static std::string s;
  return s;
}

inline const char *sceneKey(int i) {
  static const char *k[] = {"scene1", "scene2", "scene3", "scene4"};
  return (i >= 0 && i < kSceneCount) ? k[i] : "?";
}
inline const char *sceneName(int i) {
  static const char *k[] = {"Armory of the Abyss", "Dusk Ocean", "Lain", "Cliffhanger"};
  return (i >= 0 && i < kSceneCount) ? k[i] : "?";
}
inline const char *sceneLabel(int i) {
  static const char *k[] = {"Scene 1  Abyss", "Scene 2  Ocean", "Scene 3  Lain",
                           "Scene 4  Cliff"};
  return (i >= 0 && i < kSceneCount) ? k[i] : "?";
}
inline const char *modeLabel(const std::string &mode) {
  if (mode == "all") return "all-scenes";
  if (mode == "scene1") return "scene 1";
  if (mode == "scene2") return "scene 2";
  if (mode == "scene3") return "scene 3";
  if (mode == "scene4") return "scene 4";
  return mode.c_str();
}

// Called by a scene when its benchmark clock completes. Stores the summary
// numbers, copies the raw frame series for the graph and remembers the
// resolution of the first finished scene.
inline void recordSceneResult(int idx, double score, double fps,
                              const framestats::Stats &stats,
                              framestats::GpuTimer &gpu, int width, int height) {
  if (idx < 0 || idx >= kSceneCount) return;
  SceneResult &r = results()[idx];
  r.ran = true;
  r.score = score;
  r.fps = fps;
  r.frames = stats.frames.size();
  r.frameMsAvg = 1000.0 / (fps > 0.0 ? fps : 1.0);
  r.lowFps = stats.LowFps();
  r.p99Ms = stats.PercentileMs(0.99);
  r.p999Ms = stats.PercentileMs(0.999);
  r.gpuFrames = gpu.Samples();
  r.gpuMs = r.gpuFrames > 0 ? gpu.AverageMs() : 0.0;
  frameSeries()[idx] = stats.frames;
  if (runWidth() <= 0) {
    runWidth() = width;
    runHeight() = height;
  }
}

inline std::string sanitizeField(const std::string &s) {
  std::string out = s;
  for (char &c : out) {
    if (c == '\t' || c == '\r' || c == '\n') c = ' ';
  }
  return out;
}

inline std::string formatTime(time_t t) {
  struct tm tmv;
#if defined(_WIN32)
  localtime_s(&tmv, &t);
#else
  localtime_r(&t, &tmv);
#endif
  char buf[32];
  std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &tmv);
  return buf;
}

// Local date and time for generated file names, e.g. "2026-12-25_09-15-30".
inline std::string fileStamp() {
  const time_t t = std::time(nullptr);
  struct tm tmv;
#if defined(_WIN32)
  localtime_s(&tmv, &t);
#else
  localtime_r(&t, &tmv);
#endif
  char buf[32];
  std::strftime(buf, sizeof(buf), "%Y-%m-%d_%H-%M-%S", &tmv);
  return buf;
}

// History lives in the per-user data folder (SDL_GetPrefPath creates it):
//   Linux:   ~/.local/share/deadbeef7/ElectroBench/history.tsv
//   Windows: %APPDATA%\deadbeef7\ElectroBench\history.tsv
//   macOS:   ~/Library/Application Support/deadbeef7/ElectroBench/history.tsv
inline std::string historyDir() {
  char *p = SDL_GetPrefPath("deadbeef7", "ElectroBench");
  if (p) {
    std::string dir(p);
    SDL_free(p);
    return dir;
  }
  return "./";
}

inline std::string historyPath() { return historyDir() + "history.tsv"; }

struct HistoryEntry {
  std::string time, mode, gpu;
  double score = 0.0;
  int width = 0, height = 0;
  double s[4] = {0.0, 0.0, 0.0, 0.0};
  double f[4] = {0.0, 0.0, 0.0, 0.0};
};

// Tab-separated: time, mode, width, height, score, then score/FPS pairs for
// each scene, gpu, then the scene 4 pair (appended so old rows still decode).
inline std::string encodeEntry(const HistoryEntry &e) {
  char buf[640];
  std::snprintf(buf, sizeof(buf),
                "%s\t%s\t%d\t%d\t%.2f\t%.2f\t%.2f\t%.2f\t%.2f\t%.2f\t%.2f\t%s\t%.2f\t%.2f",
                sanitizeField(e.time).c_str(), e.mode.c_str(), e.width, e.height,
                e.score, e.s[0], e.f[0], e.s[1], e.f[1], e.s[2], e.f[2],
                sanitizeField(e.gpu).c_str(), e.s[3], e.f[3]);
  return buf;
}

inline bool decodeEntry(const std::string &line, HistoryEntry &e) {
  std::vector<std::string> f;
  size_t start = 0;
  while (true) {
    const size_t tab = line.find('\t', start);
    if (tab == std::string::npos) {
      f.push_back(line.substr(start));
      break;
    }
    f.push_back(line.substr(start, tab - start));
    start = tab + 1;
  }
  if (f.size() < 12) return false;
  e.time = f[0];
  e.mode = f[1];
  e.width = std::atoi(f[2].c_str());
  e.height = std::atoi(f[3].c_str());
  e.score = std::atof(f[4].c_str());
  e.s[0] = std::atof(f[5].c_str());
  e.f[0] = std::atof(f[6].c_str());
  e.s[1] = std::atof(f[7].c_str());
  e.f[1] = std::atof(f[8].c_str());
  e.s[2] = std::atof(f[9].c_str());
  e.f[2] = std::atof(f[10].c_str());
  e.gpu = f[11];
  if (f.size() >= 14) {
    e.s[3] = std::atof(f[12].c_str());
    e.f[3] = std::atof(f[13].c_str());
  }
  return true;
}

inline bool findPrevious(const HistoryEntry &cur, HistoryEntry &prev) {
  std::ifstream in(historyPath());
  if (!in) return false;
  std::string line;
  bool found = false;
  while (std::getline(in, line)) {
    if (line.empty()) continue;
    HistoryEntry e;
    if (!decodeEntry(line, e)) continue;
    if (e.mode == cur.mode && e.width == cur.width && e.height == cur.height) {
      prev = e;
      found = true;
    }
  }
  return found;
}

inline void appendHistory(const HistoryEntry &e) {
  const std::string path = historyPath();
  std::vector<std::string> lines;
  {
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
      if (!line.empty()) lines.push_back(line);
    }
  }
  lines.push_back(encodeEntry(e));
  const size_t kMaxEntries = 200;
  if (lines.size() > kMaxEntries)
    lines.erase(lines.begin(), lines.end() - (long)kMaxEntries);
  const std::string tmp = path + ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) return;
    for (const std::string &l : lines) out << l << "\n";
  }
  std::remove(path.c_str());
  std::rename(tmp.c_str(), path.c_str());
}

inline std::string jsonEscape(const std::string &s) {
  std::string out;
  out.reserve(s.size() + 8);
  for (unsigned char c : s) {
    switch (c) {
    case '"': out += "\\\""; break;
    case '\\': out += "\\\\"; break;
    case '\b': out += "\\b"; break;
    case '\f': out += "\\f"; break;
    case '\n': out += "\\n"; break;
    case '\r': out += "\\r"; break;
    case '\t': out += "\\t"; break;
    default:
      if (c < 0x20) {
        char buf[8];
        std::snprintf(buf, sizeof(buf), "\\u%04x", c);
        out += buf;
      } else {
        out += (char)c;
      }
    }
  }
  return out;
}

inline void writeJson(const char *path, const HistoryEntry &cur,
                      const HistoryEntry *prev) {
  std::ofstream o(path, std::ios::binary | std::ios::trunc);
  if (!o) {
    std::fprintf(stderr, "ElectroBench: cannot write JSON results %s\n", path);
    return;
  }
  const hardware::GpuInfo &g = hardware::gpu();
  o << "{\n";
  o << "  \"version\": \"0.9\",\n";
  o << "  \"timestamp\": \"" << jsonEscape(cur.time) << "\",\n";
  o << "  \"mode\": \"" << jsonEscape(cur.mode) << "\",\n";
  o << "  \"averageScore\": " << cur.score << ",\n";
  o << "  \"resolution\": {\"width\": " << cur.width
    << ", \"height\": " << cur.height << "},\n";
  o << "  \"hardware\": {\n";
  o << "    \"cpu\": \"" << jsonEscape(hardware::cpuName()) << "\",\n";
  o << "    \"cpuThreads\": " << hardware::cpuThreads() << ",\n";
  o << "    \"ramBytes\": " << hardware::ramBytes() << ",\n";
  o << "    \"os\": \"" << jsonEscape(hardware::osName()) << "\",\n";
  o << "    \"gpuRenderer\": \"" << jsonEscape(g.known ? g.renderer : "") << "\",\n";
  o << "    \"gpuVendor\": \"" << jsonEscape(g.known ? g.vendor : "") << "\",\n";
  o << "    \"gpuVersion\": \"" << jsonEscape(g.known ? g.version : "") << "\"\n";
  o << "  },\n";
  o << "  \"scenes\": {\n";
  for (int i = 0; i < kSceneCount; i++) {
    const SceneResult &r = results()[i];
    o << "    \"" << sceneKey(i) << "\": {\"name\": \"" << sceneName(i)
      << "\", \"ran\": " << (r.ran ? "true" : "false")
      << ", \"score\": " << r.score << ", \"fps\": " << r.fps
      << ", \"frames\": " << r.frames
      << ", \"averageFrameMs\": " << r.frameMsAvg
      << ", \"low1Fps\": " << r.lowFps << ", \"p99Ms\": " << r.p99Ms
      << ", \"p99_9Ms\": " << r.p999Ms << ", \"gpuMs\": " << r.gpuMs
      << ", \"gpuFrames\": " << r.gpuFrames << "}"
      << (i < kSceneCount - 1 ? "," : "") << "\n";
  }
  o << "  },\n";
  if (prev) {
    o << "  \"previous\": {\"score\": " << prev->score << ", \"timestamp\": \""
      << jsonEscape(prev->time) << "\", \"deltaPercent\": "
      << (prev->score > 0.0 ? (cur.score - prev->score) / prev->score * 100.0 : 0.0)
      << "},\n";
  } else {
    o << "  \"previous\": null,\n";
  }
  o << "  \"historyFile\": \"" << jsonEscape(historyPath()) << "\"\n";
  o << "}\n";
  o.close();
  if (o) std::printf("Results JSON written: %s\n", path);
}

// Comparison line for the results cards, e.g.
// "vs last run: +5.2%  (previous 1170, 2026-12-24 18:00)".
inline void formatCompare(char *buf, size_t n) {
  if (!buf || n == 0) return;
  if (!compareValid()) {
    buf[0] = '\0';
    return;
  }
  std::snprintf(buf, n, "vs last run: %+.1f%%  (previous %.0f, %s)", compareDeltaPct(),
                comparePrevScore(), comparePrevTime().c_str());
}

// Saves the finished run to the history file, compares it with the last run of
// the same mode and resolution, and writes the JSON export when --json was set.
inline void finalizeRun(const char *mode, double headlineScore) {
  HistoryEntry cur;
  cur.time = formatTime(std::time(nullptr));
  cur.mode = mode;
  cur.width = runWidth();
  cur.height = runHeight();
  cur.score = headlineScore;
  const hardware::GpuInfo &g = hardware::gpu();
  cur.gpu = g.known ? (g.renderer + " | " + g.version) : "";
  for (int i = 0; i < kSceneCount; i++) {
    if (!results()[i].ran) continue;
    cur.s[i] = results()[i].score;
    cur.f[i] = results()[i].fps;
  }

  HistoryEntry prev;
  const bool hasPrev = cur.score > 0.0 && findPrevious(cur, prev) && prev.score > 0.0;
  compareValid() = false;
  if (hasPrev) {
    compareValid() = true;
    comparePrevScore() = prev.score;
    comparePrevTime() = prev.time;
    compareDeltaPct() = (cur.score - prev.score) / prev.score * 100.0;
    std::printf("History: previous %s run %.0f on %s -> now %.0f (%+.1f%%)\n",
                modeLabel(cur.mode), prev.score, prev.time.c_str(), cur.score,
                compareDeltaPct());
  } else {
    std::printf("History: no previous %s run at %dx%d to compare with\n",
                modeLabel(cur.mode), cur.width, cur.height);
  }

  appendHistory(cur);
  std::printf("History: saved to %s\n", historyPath().c_str());

  if (!jsonPath().empty()) writeJson(jsonPath().c_str(), cur, hasPrev ? &prev : nullptr);
  std::fflush(stdout);
}

// --history: prints the saved runs with the best run per mode and resolution
// and the most recent runs, newest first.
inline void printHistory(FILE *out) {
  const std::string path = historyPath();
  std::ifstream in(path);
  if (!in) {
    std::fprintf(out, "History: no runs recorded yet (%s)\n", path.c_str());
    return;
  }
  std::vector<HistoryEntry> entries;
  std::string line;
  while (std::getline(in, line)) {
    if (line.empty()) continue;
    HistoryEntry e;
    if (decodeEntry(line, e)) entries.push_back(e);
  }
  std::fprintf(out, "History file: %s (%zu runs)\n", path.c_str(),
               entries.size());
  if (entries.empty()) return;

  struct Best {
    std::string mode;
    int w = 0, h = 0;
    double score = 0.0;
    std::string time;
  };
  std::vector<Best> bests;
  for (const HistoryEntry &e : entries) {
    Best *b = nullptr;
    for (Best &c : bests) {
      if (c.mode == e.mode && c.w == e.width && c.h == e.height) {
        b = &c;
        break;
      }
    }
    if (b == nullptr) {
      bests.push_back({e.mode, e.width, e.height, e.score, e.time});
    } else if (e.score > b->score) {
      b->score = e.score;
      b->time = e.time;
    }
  }
  std::fprintf(out, "\nBest runs:\n");
  for (const Best &b : bests)
    std::fprintf(out, "  %-12s %4dx%-4d  %8.0f  (%s)\n", modeLabel(b.mode),
                 b.w, b.h, b.score, b.time.c_str());

  std::fprintf(out, "\nLast runs (newest first):\n");
  const size_t kShown = 20;
  size_t shown = 0;
  for (size_t i = entries.size(); i > 0 && shown < kShown; shown++) {
    --i;
    const HistoryEntry &e = entries[i];
    std::fprintf(out,
                 "  %s  %-12s %4dx%-4d  %8.0f  [scene 1 %.0f, scene 2 %.0f, "
                 "scene 3 %.0f, scene 4 %.0f]\n",
                 e.time.c_str(), modeLabel(e.mode), e.width, e.height, e.score,
                 e.s[0], e.s[1], e.s[2], e.s[3]);
  }
  if (entries.size() > kShown)
    std::fprintf(out, "  ... %zu older run(s) not shown\n", entries.size() - kShown);
}

// Fixed sample data for --results-only: exercises the results-card layout
// (comparison line and frame-time graphs) without running the scenes.
inline void seedSampleForLayout() {
  const double scores[4] = {1234.0, 421.0, 907.0, 688.0};
  const double fps[4] = {61.2, 9.6, 24.3, 18.5};
  for (int i = 0; i < kSceneCount; i++) {
    SceneResult &r = results()[i];
    r.ran = true;
    r.score = scores[i];
    r.fps = fps[i];
    r.frames = 600;
    r.frameMsAvg = 1000.0 / fps[i];
    r.gpuMs = r.frameMsAvg * 0.4;
    std::vector<float> &series = frameSeries()[i];
    series.clear();
    const double base = 1.0 / fps[i];
    for (int k = 0; k < 600; k++) {
      const double wobble =
          1.0 + 0.08 * std::sin(k * 0.05 + i * 1.3) + 0.04 * std::sin(k * 0.21 + i);
      const double spike = (k % 113 == 41 || k % 97 == 17) ? 1.9 : 1.0;
      series.push_back((float)(base * wobble * spike));
    }
  }
  runWidth() = 1280;
  runHeight() = 720;
  compareValid() = true;
  comparePrevScore() = 1170.0;
  compareDeltaPct() = (1234.0 - 1170.0) / 1170.0 * 100.0;
  comparePrevTime() = "2026-12-24 18:00";
}

} // namespace runreport
