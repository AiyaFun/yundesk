#include "updater/delta_patch.h"
#include "updater/update_core.h"

#include <zlib.h>

#include <cassert>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {
namespace fs = std::filesystem;

void AppendLe32(std::vector<unsigned char>& dst, std::uint32_t v) {
  dst.push_back(static_cast<unsigned char>(v & 0xff));
  dst.push_back(static_cast<unsigned char>((v >> 8) & 0xff));
  dst.push_back(static_cast<unsigned char>((v >> 16) & 0xff));
  dst.push_back(static_cast<unsigned char>((v >> 24) & 0xff));
}

void AppendLe64(std::vector<unsigned char>& dst, std::uint64_t v) {
  AppendLe32(dst, static_cast<std::uint32_t>(v & 0xffffffffu));
  AppendLe32(dst, static_cast<std::uint32_t>(v >> 32));
}

std::vector<unsigned char> MakeYdlt1(std::uint64_t target_size,
                                     const std::vector<unsigned char>& ops) {
  uLongf bound = compressBound(static_cast<uLong>(ops.size()));
  std::vector<unsigned char> comp(bound);
  const int rc = compress2(comp.data(), &bound, ops.data(),
                           static_cast<uLong>(ops.size()), Z_DEFAULT_COMPRESSION);
  assert(rc == Z_OK);
  comp.resize(bound);

  std::vector<unsigned char> out = {'Y', 'D', 'L', 'T', '1', 0, 0, 0};
  AppendLe64(out, target_size);
  out.insert(out.end(), comp.begin(), comp.end());
  return out;
}

void WriteBytes(const fs::path& p, const std::vector<unsigned char>& data) {
  std::ofstream f(p, std::ios::binary | std::ios::trunc);
  assert(f.good());
  f.write(reinterpret_cast<const char*>(data.data()),
          static_cast<std::streamsize>(data.size()));
  f.close();
  assert(f.good());
}

}  // namespace

int main(int argc, char** argv) {
  using namespace crossdesk::updater;

  // Optional CLI mode for cross-language roundtrip test with scripts/ydlt.py:
  // delta_patch_test <old_file> <patch_file> <out_file>
  if (argc == 4) {
    ApplyYdlt1Delta(argv[1], argv[2], argv[3]);
    std::cout << Sha256File(argv[3]) << "\n";
    return 0;
  }

  const fs::path dir = fs::temp_directory_path() / "yundesk_delta_patch_test";
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir);

  // Build synthetic 200 KiB old file.
  std::vector<unsigned char> old_data(200 * 1024);
  for (std::size_t i = 0; i < old_data.size(); ++i) {
    old_data[i] = static_cast<unsigned char>((i * 31 + 17) & 0xff);
  }
  const fs::path old_path = dir / "old.bin";
  WriteBytes(old_path, old_data);

  // Expected new file: COPY [0..80000) + INSERT "YUNDESK_DELTA_OK" + COPY [100000..200000)
  const std::string inserted = "YUNDESK_DELTA_OK_2.4.1";
  std::vector<unsigned char> expected;
  expected.insert(expected.end(), old_data.begin(), old_data.begin() + 80000);
  expected.insert(expected.end(), inserted.begin(), inserted.end());
  expected.insert(expected.end(), old_data.begin() + 100000, old_data.begin() + 200000);

  std::vector<unsigned char> ops;
  ops.push_back(1);
  AppendLe32(ops, 0);
  AppendLe32(ops, 80000);
  ops.push_back(2);
  AppendLe32(ops, static_cast<std::uint32_t>(inserted.size()));
  ops.insert(ops.end(), inserted.begin(), inserted.end());
  ops.push_back(1);
  AppendLe32(ops, 100000);
  AppendLe32(ops, 100000);

  const fs::path patch_path = dir / "patch.ydlt";
  const fs::path out_path = dir / "out.bin";
  const fs::path expected_path = dir / "expected.bin";
  WriteBytes(patch_path, MakeYdlt1(expected.size(), ops));
  WriteBytes(expected_path, expected);

  ApplyYdlt1Delta(old_path, patch_path, out_path);
  assert(Sha256File(out_path) == Sha256File(expected_path));

  // Corrupt magic must throw.
  bool threw = false;
  try {
    WriteBytes(patch_path, {'B', 'A', 'D', '!', 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0});
    ApplyYdlt1Delta(old_path, patch_path, out_path);
  } catch (const std::runtime_error&) {
    threw = true;
  }
  assert(threw);

  // Out-of-bounds COPY must throw.
  threw = false;
  try {
    std::vector<unsigned char> bad_ops;
    bad_ops.push_back(1);
    AppendLe32(bad_ops, 190000);
    AppendLe32(bad_ops, 50000);
    WriteBytes(patch_path, MakeYdlt1(50000, bad_ops));
    ApplyYdlt1Delta(old_path, patch_path, out_path);
  } catch (const std::runtime_error&) {
    threw = true;
  }
  assert(threw);

  fs::remove_all(dir, ec);
  std::cout << "delta_patch_test PASSED\n";
  return 0;
}
