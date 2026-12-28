/// @file
/// @brief Standalone deterministic replay driver for `.tul` parser fuzz targets.
///
/// Runs `LLVMFuzzerInitialize` and feeds `LLVMFuzzerTestOneInput`:
/// 1. Every file in any corpus directories passed on the command line.
/// 2. All 0-byte, 1-byte (256), and 2-byte (65,536) inputs.
/// 3. 10,000 fixed-seed pseudo-random mutations (up to 4 KiB each).

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

extern "C" {
int LLVMFuzzerInitialize(int* argc, char*** argv); // NOLINT(readability-identifier-naming)
int LLVMFuzzerTestOneInput(const std::uint8_t* data,
                           std::size_t size); // NOLINT(readability-identifier-naming)
}

namespace {

constexpr std::size_t kMaxInputBytes = 65536;
constexpr std::size_t kRandomMutations = 10000;

/// @brief Reads a corpus file (capped at `kMaxInputBytes`) and invokes the fuzz target.
/// @param path Path to the seed file.
/// @param corpus Appends the loaded seed bytes for later mutation.
void run_file(const std::filesystem::path& path, std::vector<std::vector<std::uint8_t>>& corpus) {
  std::ifstream in(path, std::ios::binary);
  if (!in)
    return;
  std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)),
                                  std::istreambuf_iterator<char>());
  if (bytes.size() > kMaxInputBytes)
    bytes.resize(kMaxInputBytes);
  LLVMFuzzerTestOneInput(bytes.data(), bytes.size());
  corpus.push_back(std::move(bytes));
}

} // namespace

int main(int argc, char** argv) {
  LLVMFuzzerInitialize(&argc, &argv);

  std::vector<std::vector<std::uint8_t>> corpus;
  for (int i = 1; i < argc; ++i) {
    const std::filesystem::path p(argv[i]);
    if (std::filesystem::is_directory(p)) {
      for (const auto& entry : std::filesystem::directory_iterator(p)) {
        if (entry.is_regular_file())
          run_file(entry.path(), corpus);
      }
    } else if (std::filesystem::is_regular_file(p)) {
      run_file(p, corpus);
    }
  }

  // 0-byte, 1-byte (256), and 2-byte (65,536) exhaustive inputs.
  LLVMFuzzerTestOneInput(nullptr, 0);
  std::uint8_t one = 0;
  for (unsigned a = 0; a < 256; ++a) {
    one = static_cast<std::uint8_t>(a);
    LLVMFuzzerTestOneInput(&one, 1);
  }
  std::uint8_t two[2] = {0, 0};
  for (unsigned a = 0; a < 256; ++a) {
    two[0] = static_cast<std::uint8_t>(a);
    for (unsigned b = 0; b < 256; ++b) {
      two[1] = static_cast<std::uint8_t>(b);
      LLVMFuzzerTestOneInput(two, 2);
    }
  }

  // 10,000 deterministic mutations over corpus seeds (or fresh random bytes).
  std::mt19937_64 rng(0x54554C494146555AULL);
  std::vector<std::uint8_t> buf;
  for (std::size_t iter = 0; iter < kRandomMutations; ++iter) {
    if (!corpus.empty() && (rng() & 1U) == 0U) {
      buf = corpus[rng() % corpus.size()];
      const std::size_t ops = 1 + (rng() % 4);
      for (std::size_t op = 0; op < ops; ++op) {
        const std::uint64_t kind = rng() % 4;
        if (kind == 0 && !buf.empty()) {
          buf[rng() % buf.size()] ^= static_cast<std::uint8_t>(1U << (rng() % 8));
        } else if (kind == 1 && buf.size() < 4096) {
          buf.insert(buf.begin() + static_cast<std::ptrdiff_t>(rng() % (buf.size() + 1)),
                     static_cast<std::uint8_t>(rng() & 0xFFU));
        } else if (kind == 2 && !buf.empty()) {
          buf.erase(buf.begin() + static_cast<std::ptrdiff_t>(rng() % buf.size()));
        } else if (!buf.empty()) {
          buf[rng() % buf.size()] = static_cast<std::uint8_t>(rng() & 0xFFU);
        }
      }
    } else {
      const std::size_t len = rng() % 256;
      buf.resize(len);
      for (std::uint8_t& byte : buf)
        byte = static_cast<std::uint8_t>(rng() & 0xFFU);
    }
    LLVMFuzzerTestOneInput(buf.data(), buf.size());
  }
  return 0;
}
