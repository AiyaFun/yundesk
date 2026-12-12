#include "updater/delta_patch.h"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>

namespace crossdesk::updater {
namespace {

constexpr char kMagic[8] = {'Y', 'D', 'L', 'T', '1', '\0', '\0', '\0'};
constexpr std::uint8_t kOpCopy = 1;
constexpr std::uint8_t kOpInsert = 2;
constexpr std::uint64_t kMaxTargetSize = 2ULL * 1024 * 1024 * 1024;

std::uint32_t ReadLe32(const unsigned char* p) {
  return static_cast<std::uint32_t>(p[0]) |
         (static_cast<std::uint32_t>(p[1]) << 8) |
         (static_cast<std::uint32_t>(p[2]) << 16) |
         (static_cast<std::uint32_t>(p[3]) << 24);
}

std::uint64_t ReadLe64(const unsigned char* p) {
  return static_cast<std::uint64_t>(ReadLe32(p)) |
         (static_cast<std::uint64_t>(ReadLe32(p + 4)) << 32);
}

class InflateReader {
 public:
  explicit InflateReader(std::ifstream& input) : input_(input) {
    std::memset(&stream_, 0, sizeof(stream_));
    if (inflateInit(&stream_) != Z_OK) {
      throw std::runtime_error("Delta patch: inflateInit failed");
    }
    initialized_ = true;
  }

  ~InflateReader() {
    if (initialized_) {
      inflateEnd(&stream_);
    }
  }

  InflateReader(const InflateReader&) = delete;
  InflateReader& operator=(const InflateReader&) = delete;

  // Returns false on clean EOF (Z_STREAM_END) when 0 bytes remain; throws on
  // truncated or corrupt stream.
  bool ReadByte(std::uint8_t& out) {
    const std::size_t n = ReadSome(&out, 1);
    return n == 1;
  }

  void ReadExact(void* dst, std::size_t len) {
    auto* ptr = static_cast<unsigned char*>(dst);
    std::size_t done = 0;
    while (done < len) {
      const std::size_t n = ReadSome(ptr + done, len - done);
      if (n == 0) {
        throw std::runtime_error("Delta patch: unexpected end of stream");
      }
      done += n;
    }
  }

 private:
  std::size_t ReadSome(unsigned char* dst, std::size_t len) {
    if (len == 0 || eof_) return 0;
    stream_.next_out = dst;
    stream_.avail_out = static_cast<uInt>(std::min<std::size_t>(len, 0x40000000u));
    const uInt initial_avail = stream_.avail_out;
    while (stream_.avail_out == initial_avail) {
      if (stream_.avail_in == 0) {
        input_.read(reinterpret_cast<char*>(in_buf_.data()),
                    static_cast<std::streamsize>(in_buf_.size()));
        const auto got = static_cast<std::size_t>(input_.gcount());
        if (got == 0) {
          throw std::runtime_error("Delta patch: truncated zlib stream");
        }
        stream_.next_in = in_buf_.data();
        stream_.avail_in = static_cast<uInt>(got);
      }
      const int ret = inflate(&stream_, Z_NO_FLUSH);
      if (ret == Z_STREAM_END) {
        eof_ = true;
        break;
      }
      if (ret != Z_OK) {
        throw std::runtime_error("Delta patch: zlib decompression failed");
      }
    }
    return static_cast<std::size_t>(initial_avail - stream_.avail_out);
  }

  std::ifstream& input_;
  z_stream stream_{};
  bool initialized_ = false;
  bool eof_ = false;
  std::array<unsigned char, 65536> in_buf_{};
};

}  // namespace

void ApplyYdlt1Delta(const fs::path& old_file, const fs::path& patch_file,
                     const fs::path& out_file) {
  std::ifstream old_in(old_file, std::ios::binary | std::ios::ate);
  if (!old_in) throw std::runtime_error("Delta patch: cannot open base file");
  const auto old_pos_end = old_in.tellg();
  if (old_pos_end < 0) throw std::runtime_error("Delta patch: cannot stat base file");
  const auto old_size = static_cast<std::uint64_t>(old_pos_end);

  std::ifstream patch_in(patch_file, std::ios::binary);
  if (!patch_in) throw std::runtime_error("Delta patch: cannot open patch file");

  unsigned char header[16]{};
  patch_in.read(reinterpret_cast<char*>(header), sizeof(header));
  if (patch_in.gcount() != sizeof(header) ||
      std::memcmp(header, kMagic, sizeof(kMagic)) != 0) {
    throw std::runtime_error("Delta patch: invalid YDLT1 header");
  }
  const std::uint64_t target_size = ReadLe64(header + 8);
  if (target_size == 0 || target_size > kMaxTargetSize) {
    throw std::runtime_error("Delta patch: invalid target size");
  }

  std::ofstream out(out_file, std::ios::binary | std::ios::trunc);
  if (!out) throw std::runtime_error("Delta patch: cannot create output file");

  InflateReader reader(patch_in);
  std::array<unsigned char, 65536> buf{};
  std::uint64_t written = 0;
  std::uint8_t op = 0;

  while (reader.ReadByte(op)) {
    if (op == kOpCopy) {
      unsigned char args[8]{};
      reader.ReadExact(args, sizeof(args));
      const std::uint64_t old_off = ReadLe32(args);
      std::uint64_t len = ReadLe32(args + 4);
      if (old_off > old_size || len > old_size - old_off ||
          len > target_size - written) {
        throw std::runtime_error("Delta patch: COPY out of bounds");
      }
      old_in.seekg(static_cast<std::streamoff>(old_off), std::ios::beg);
      if (!old_in) throw std::runtime_error("Delta patch: seek failed");
      while (len > 0) {
        const auto chunk = static_cast<std::size_t>(
            std::min<std::uint64_t>(len, buf.size()));
        old_in.read(reinterpret_cast<char*>(buf.data()),
                    static_cast<std::streamsize>(chunk));
        if (static_cast<std::size_t>(old_in.gcount()) != chunk) {
          throw std::runtime_error("Delta patch: base read failed");
        }
        out.write(reinterpret_cast<const char*>(buf.data()),
                  static_cast<std::streamsize>(chunk));
        if (!out) throw std::runtime_error("Delta patch: output write failed");
        written += chunk;
        len -= chunk;
      }
    } else if (op == kOpInsert) {
      unsigned char args[4]{};
      reader.ReadExact(args, sizeof(args));
      std::uint64_t len = ReadLe32(args);
      if (len > target_size - written) {
        throw std::runtime_error("Delta patch: INSERT out of bounds");
      }
      while (len > 0) {
        const auto chunk = static_cast<std::size_t>(
            std::min<std::uint64_t>(len, buf.size()));
        reader.ReadExact(buf.data(), chunk);
        out.write(reinterpret_cast<const char*>(buf.data()),
                  static_cast<std::streamsize>(chunk));
        if (!out) throw std::runtime_error("Delta patch: output write failed");
        written += chunk;
        len -= chunk;
      }
    } else {
      throw std::runtime_error("Delta patch: unknown operation");
    }
  }

  out.close();
  if (!out || written != target_size) {
    throw std::runtime_error("Delta patch: reconstructed size mismatch");
  }
}

}  // namespace crossdesk::updater
