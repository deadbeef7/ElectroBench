// Build-time tool: packs every file under shaders/ and assets/ into one binary
// blob plus a lookup table, so ElectroBench runs without the folders on disk.
//
// Output directory (default build/embedded_assets):
//   embedded_assets.bin        concatenated file bytes
//   embedded_assets_table.inc  C++ table: {logical path, offset, size}
//   embedded_assets.S          assembly stub that .incbin's the blob as symbol
//                              electrobench_embedded_blob (macOS adds the
//                              leading underscore and uses __DATA,__const)
//
// Usage: embed_assets [outdir] [linux|windows|macos]

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

namespace fs = std::filesystem;

struct PackedEntry {
  std::string path;
  unsigned long long offset;
  unsigned long long size;
};

struct MissingAsset {
  std::string path;
  std::string where;
};

static bool hasAssetExtension(const std::string &p) {
  static const char *kExt[] = {".glsl", ".obj", ".png", ".mtl"};
  for (const char *ext : kExt) {
    const size_t n = std::strlen(ext);
    if (p.size() > n && p.compare(p.size() - n, n, ext) == 0) return true;
  }
  return false;
}

// Cross-check: every shaders/... or assets/... path that the source code names
// as a string literal must be in the packed set. Without this check a missing
// shader is skipped silently: the exe builds fine and then fails at runtime on
// a PC that has no shaders/ folder.
static std::vector<MissingAsset> findMissingReferences(
    const std::vector<PackedEntry> &entries) {
  std::set<std::string> packed;
  for (const PackedEntry &e : entries) packed.insert(e.path);
  std::vector<std::string> sources;
  for (const char *dir : {"src", "lib"}) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) continue;
    for (const auto &entry : fs::recursive_directory_iterator(dir, ec)) {
      if (!entry.is_regular_file()) continue;
      const std::string ext = entry.path().extension().string();
      if (ext == ".cxx" || ext == ".cpp" || ext == ".hxx" || ext == ".h")
        sources.push_back(entry.path().generic_string());
    }
  }
  std::sort(sources.begin(), sources.end());
  std::vector<MissingAsset> missing;
  std::set<std::string> seen;
  for (const std::string &file : sources) {
    std::ifstream in(file);
    if (!in) continue;
    std::string line;
    int lineNo = 0;
    while (std::getline(in, line)) {
      lineNo++;
      size_t pos = 0;
      while ((pos = line.find('"', pos)) != std::string::npos) {
        const size_t end = line.find('"', pos + 1);
        if (end == std::string::npos) break;
        const std::string lit = line.substr(pos + 1, end - pos - 1);
        pos = end + 1;
        const bool assetRoot =
            lit.rfind("shaders/", 0) == 0 || lit.rfind("assets/", 0) == 0;
        if (!assetRoot || !hasAssetExtension(lit)) continue;
        if (lit.find_first_of(" \t%") != std::string::npos) continue;
        if (packed.count(lit) || !seen.insert(lit).second) continue;
        missing.push_back({lit, file + ":" + std::to_string(lineNo)});
      }
    }
  }
  return missing;
}

int main(int argc, char **argv) {
  const std::string outDir = argc > 1 ? argv[1] : "build/embedded_assets";
  const std::string platform = argc > 2 ? argv[2] : "linux";
  std::error_code ec;
  fs::create_directories(outDir, ec);
  if (ec) {
    std::fprintf(stderr, "embed_assets: cannot create %s: %s\n", outDir.c_str(),
                 ec.message().c_str());
    return 1;
  }

  typedef PackedEntry Entry;
  std::vector<Entry> entries;
  const std::string binPath = outDir + "/embedded_assets.bin";
  std::ofstream blob(binPath, std::ios::binary);
  if (!blob) {
    std::fprintf(stderr, "embed_assets: cannot write %s\n", binPath.c_str());
    return 1;
  }

  unsigned long long offset = 0;
  for (const char *root : {"shaders", "assets"}) {
    if (!fs::exists(root)) {
      std::fprintf(stderr, "embed_assets: missing folder %s (run from the repo root)\n",
                   root);
      return 1;
    }
    std::vector<fs::path> files;
    for (const auto &entry : fs::recursive_directory_iterator(root)) {
      if (entry.is_regular_file()) files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end());
    if (files.empty()) {
      std::fprintf(stderr, "embed_assets: folder %s has no files\n", root);
      return 1;
    }
    for (const fs::path &file : files) {
      std::ifstream in(file, std::ios::binary);
      if (!in) {
        std::fprintf(stderr, "embed_assets: cannot read %s\n", file.string().c_str());
        return 1;
      }
      const std::string data((std::istreambuf_iterator<char>(in)),
                             std::istreambuf_iterator<char>());
      const std::string logical = file.generic_string();
      blob.write(data.data(), (std::streamsize)data.size());
      entries.push_back({logical, offset, (unsigned long long)data.size()});
      offset += (unsigned long long)data.size();
    }
  }
  blob.close();
  if (!blob) {
    std::fprintf(stderr, "embed_assets: write failed for %s\n", binPath.c_str());
    return 1;
  }

  const std::vector<MissingAsset> missing = findMissingReferences(entries);
  if (!missing.empty()) {
    std::fprintf(stderr,
                 "embed_assets: %zu file(s) named by the source are missing from "
                 "shaders/ or assets/:\n",
                 missing.size());
    for (const MissingAsset &m : missing) {
      std::fprintf(stderr, "  %s  (named in %s)\n", m.path.c_str(),
                   m.where.c_str());
      const size_t slash = m.path.find_last_of('/');
      const std::string folder = slash == std::string::npos ? "." : m.path.substr(0, slash);
      std::string present;
      std::error_code ec;
      if (fs::is_directory(folder, ec)) {
        for (const auto &entry : fs::directory_iterator(folder, ec)) {
          if (!entry.is_regular_file()) continue;
          if (!present.empty()) present += ", ";
          present += entry.path().filename().generic_string();
        }
      }
      std::fprintf(stderr, "    %s/ has: %s\n", folder.c_str(),
                   present.empty() ? "(nothing)" : present.c_str());
    }
    std::fprintf(stderr,
                 "embed_assets: put the missing file(s) in the tree (check "
                 "`git status` / `git ls-files --missing`), then rebuild.\n");
    return 1;
  }

  const std::string tablePath = outDir + "/embedded_assets_table.inc";
  std::ofstream table(tablePath, std::ios::binary);
  if (!table) {
    std::fprintf(stderr, "embed_assets: cannot write %s\n", tablePath.c_str());
    return 1;
  }
  table << "// Generated by tools/embed_assets.cxx from shaders/ and assets/. Do not edit.\n";
  table << "static const EmbeddedAsset kEmbeddedAssets[] = {\n";
  for (const Entry &e : entries) {
    table << "  {\"" << e.path << "\", " << e.offset << "ULL, " << e.size << "ULL},\n";
  }
  table << "};\n";
  table << "static const size_t kEmbeddedAssetCount = sizeof(kEmbeddedAssets) / "
           "sizeof(kEmbeddedAssets[0]);\n";
  table.close();

  const std::string asmPath = outDir + "/embedded_assets.S";
  std::ofstream asmFile(asmPath, std::ios::binary);
  if (!asmFile) {
    std::fprintf(stderr, "embed_assets: cannot write %s\n", asmPath.c_str());
    return 1;
  }
  const bool mac = platform == "macos";
  const bool win = platform == "windows";
  const char *symbol = mac ? "_electrobench_embedded_blob" : "electrobench_embedded_blob";
  if (mac) {
    asmFile << ".section __DATA,__const\n";
  } else if (win) {
    // MinGW targets PE/COFF: read-only data lives in .rdata, and there is no
    // .note.GNU-stack section on that format.
    asmFile << ".section .rdata,\"dr\"\n";
  } else {
    asmFile << ".section .rodata\n";
  }
  if (win) {
    // PE/COFF decorates C symbols with a leading underscore on 32-bit x86
    // only, so define both names at the same address for i686 and x86-64.
    asmFile << ".globl electrobench_embedded_blob\n";
    asmFile << ".globl _electrobench_embedded_blob\n";
    asmFile << ".p2align 4\n";
    asmFile << "electrobench_embedded_blob:\n";
    asmFile << "_electrobench_embedded_blob:\n";
  } else {
    asmFile << ".globl " << symbol << "\n";
    if (mac) asmFile << ".private_extern " << symbol << "\n";
    asmFile << ".p2align 4\n";
    asmFile << symbol << ":\n";
  }
  asmFile << ".incbin \"" << binPath << "\"\n";
  if (!mac && !win) asmFile << ".section .note.GNU-stack,\"\",@progbits\n";
  asmFile.close();

  std::printf("embed_assets: %zu files, %llu bytes -> %s\n", entries.size(), offset,
              outDir.c_str());
  return 0;
}
