/*
 * Lightweight zero-dependency ISO/IEC 18004 QR Code encoder (Byte mode, ECC-L,
 * Versions 1..6, up to 134 UTF-8 bytes) for YunDesk LAN scan-to-connect.
 */

#ifndef _YUNDESK_LAN_QR_CODE_H_
#define _YUNDESK_LAN_QR_CODE_H_

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace crossdesk::lan {

struct QrMatrix {
  int size = 0;  // modules per side (21..41)
  std::vector<uint8_t> modules;  // 1 = dark, 0 = light

  bool empty() const { return size <= 0 || modules.empty(); }
  bool at(int x, int y) const {
    return x >= 0 && y >= 0 && x < size && y < size &&
           modules[static_cast<size_t>(y * size + x)] != 0;
  }
};

namespace qr_detail {

// Version 1..6, ECC Level L (single block for V1..V2, 1/1/1/2 blocks for V3..V6)
struct VersionSpec {
  int version;
  int size;
  int total_data_codewords;
  int ec_per_block;
  int num_blocks;
  int align_pos;  // 0 for V1, single alignment center for V2..V6
};

constexpr VersionSpec kVersions[] = {
    {1, 21, 19, 7, 1, 0},
    {2, 25, 34, 10, 1, 18},
    {3, 29, 55, 15, 1, 22},
    {4, 33, 80, 20, 1, 26},
    {5, 37, 108, 26, 1, 30},
    {6, 41, 136, 18, 2, 34},
};

inline uint8_t GfMul(uint8_t a, uint8_t b) {
  uint8_t r = 0;
  for (int i = 0; i < 8; ++i) {
    if (b & 1) r ^= a;
    const bool hi = (a & 0x80) != 0;
    a <<= 1;
    if (hi) a ^= 0x1D;  // x^8 + x^4 + x^3 + x^2 + 1
    b >>= 1;
  }
  return r;
}

inline std::vector<uint8_t> RsGenerator(int degree) {
  std::vector<uint8_t> poly(static_cast<size_t>(degree), 0);
  poly.back() = 1;
  uint8_t root = 1;
  for (int i = 0; i < degree; ++i) {
    for (int j = 0; j < degree; ++j) {
      poly[static_cast<size_t>(j)] =
          GfMul(poly[static_cast<size_t>(j)], root);
      if (j + 1 < degree) {
        poly[static_cast<size_t>(j)] ^= poly[static_cast<size_t>(j + 1)];
      }
    }
    root = GfMul(root, 0x02);
  }
  return poly;
}

inline std::vector<uint8_t> RsRemainder(const uint8_t* data, size_t len,
                                        int ec_len) {
  const auto gen = RsGenerator(ec_len);
  std::vector<uint8_t> rem(static_cast<size_t>(ec_len), 0);
  for (size_t i = 0; i < len; ++i) {
    const uint8_t factor = data[i] ^ rem[0];
    for (int j = 0; j + 1 < ec_len; ++j) {
      rem[static_cast<size_t>(j)] = rem[static_cast<size_t>(j + 1)];
    }
    rem.back() = 0;
    for (int j = 0; j < ec_len; ++j) {
      rem[static_cast<size_t>(j)] ^=
          GfMul(gen[static_cast<size_t>(j)], factor);
    }
  }
  return rem;
}

inline void SetFunction(std::vector<uint8_t>& mod,
                        std::vector<uint8_t>& is_func, int size, int x, int y,
                        bool dark) {
  if (x < 0 || y < 0 || x >= size || y >= size) return;
  const size_t idx = static_cast<size_t>(y * size + x);
  mod[idx] = dark ? 1 : 0;
  is_func[idx] = 1;
}

inline void DrawFinder(std::vector<uint8_t>& mod,
                       std::vector<uint8_t>& is_func, int size, int cx,
                       int cy) {
  for (int dy = -4; dy <= 4; ++dy) {
    for (int dx = -4; dx <= 4; ++dx) {
      const int dist =
          (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy)
              ? (dx < 0 ? -dx : dx)
              : (dy < 0 ? -dy : dy);
      const bool dark = (dist != 2 && dist != 4);
      SetFunction(mod, is_func, size, cx + dx, cy + dy, dark);
    }
  }
}

inline void DrawAlignment(std::vector<uint8_t>& mod,
                          std::vector<uint8_t>& is_func, int size, int cx,
                          int cy) {
  for (int dy = -2; dy <= 2; ++dy) {
    for (int dx = -2; dx <= 2; ++dx) {
      const int dist =
          (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy)
              ? (dx < 0 ? -dx : dx)
              : (dy < 0 ? -dy : dy);
      SetFunction(mod, is_func, size, cx + dx, cy + dy, dist != 1);
    }
  }
}

inline void DrawFormatBits(std::vector<uint8_t>& mod,
                           std::vector<uint8_t>& is_func, int size,
                           int mask_id) {
  // ECC Level L = 01
  const int data = (1 << 3) | (mask_id & 7);
  int rem = data;
  for (int i = 0; i < 10; ++i) {
    rem = (rem << 1) ^ ((rem >> 9) * 0x537);
  }
  const int bits = ((data << 10) | rem) ^ 0x5412;

  for (int i = 0; i <= 5; ++i)
    SetFunction(mod, is_func, size, 8, i, ((bits >> i) & 1) != 0);
  SetFunction(mod, is_func, size, 8, 7, ((bits >> 6) & 1) != 0);
  SetFunction(mod, is_func, size, 8, 8, ((bits >> 7) & 1) != 0);
  SetFunction(mod, is_func, size, 7, 8, ((bits >> 8) & 1) != 0);
  for (int i = 9; i < 15; ++i)
    SetFunction(mod, is_func, size, 14 - i, 8, ((bits >> i) & 1) != 0);

  for (int i = 0; i < 8; ++i)
    SetFunction(mod, is_func, size, size - 1 - i, 8, ((bits >> i) & 1) != 0);
  for (int i = 8; i < 15; ++i)
    SetFunction(mod, is_func, size, 8, size - 15 + i, ((bits >> i) & 1) != 0);
  SetFunction(mod, is_func, size, 8, size - 8, true);
}

inline bool MaskBit(int mask_id, int x, int y) {
  switch (mask_id) {
    case 0: return ((x + y) % 2) == 0;
    case 1: return (y % 2) == 0;
    case 2: return (x % 3) == 0;
    case 3: return ((x + y) % 3) == 0;
    case 4: return ((y / 2 + x / 3) % 2) == 0;
    case 5: return ((x * y) % 2 + (x * y) % 3) == 0;
    case 6: return (((x * y) % 2 + (x * y) % 3) % 2) == 0;
    default: return (((x + y) % 2 + (x * y) % 3) % 2) == 0;
  }
}

inline int PenaltyScore(const std::vector<uint8_t>& mod, int size) {
  int penalty = 0;
  // Rule 1: adjacent modules in row/col with same color
  for (int y = 0; y < size; ++y) {
    int run = 1;
    for (int x = 1; x < size; ++x) {
      if (mod[static_cast<size_t>(y * size + x)] ==
          mod[static_cast<size_t>(y * size + x - 1)]) {
        ++run;
      } else {
        if (run >= 5) penalty += 3 + (run - 5);
        run = 1;
      }
    }
    if (run >= 5) penalty += 3 + (run - 5);
  }
  for (int x = 0; x < size; ++x) {
    int run = 1;
    for (int y = 1; y < size; ++y) {
      if (mod[static_cast<size_t>(y * size + x)] ==
          mod[static_cast<size_t>((y - 1) * size + x)]) {
        ++run;
      } else {
        if (run >= 5) penalty += 3 + (run - 5);
        run = 1;
      }
    }
    if (run >= 5) penalty += 3 + (run - 5);
  }
  // Rule 2: 2x2 blocks
  for (int y = 0; y + 1 < size; ++y) {
    for (int x = 0; x + 1 < size; ++x) {
      const uint8_t c = mod[static_cast<size_t>(y * size + x)];
      if (c == mod[static_cast<size_t>(y * size + x + 1)] &&
          c == mod[static_cast<size_t>((y + 1) * size + x)] &&
          c == mod[static_cast<size_t>((y + 1) * size + x + 1)]) {
        penalty += 3;
      }
    }
  }
  return penalty;
}

}  // namespace qr_detail

inline QrMatrix EncodeQrCode(const std::string& text) {
  QrMatrix out;
  if (text.empty() || text.size() > 134) {
    return out;
  }

  // Pick smallest version that fits 4-bit mode + 8-bit length + payload bytes.
  const qr_detail::VersionSpec* spec = nullptr;
  for (const auto& candidate : qr_detail::kVersions) {
    const size_t capacity_bits =
        static_cast<size_t>(candidate.total_data_codewords) * 8;
    const size_t needed_bits = 4 + 8 + text.size() * 8;
    if (needed_bits <= capacity_bits) {
      spec = &candidate;
      break;
    }
  }
  if (!spec) {
    return out;
  }

  // Build bit buffer
  std::vector<uint8_t> bits;
  auto push_bits = [&](uint32_t value, int count) {
    for (int i = count - 1; i >= 0; --i) {
      bits.push_back(static_cast<uint8_t>((value >> i) & 1));
    }
  };
  push_bits(0x4, 4);  // Byte mode
  push_bits(static_cast<uint32_t>(text.size()), 8);
  for (unsigned char ch : text) {
    push_bits(ch, 8);
  }
  const size_t data_bits =
      static_cast<size_t>(spec->total_data_codewords) * 8;
  for (int i = 0; i < 4 && bits.size() < data_bits; ++i) {
    bits.push_back(0);
  }
  while (bits.size() % 8 != 0) {
    bits.push_back(0);
  }

  std::vector<uint8_t> data_cw;
  data_cw.reserve(static_cast<size_t>(spec->total_data_codewords));
  for (size_t i = 0; i < bits.size(); i += 8) {
    uint8_t byte = 0;
    for (int b = 0; b < 8; ++b) {
      byte = static_cast<uint8_t>((byte << 1) | bits[i + static_cast<size_t>(b)]);
    }
    data_cw.push_back(byte);
  }
  const uint8_t pad_bytes[2] = {0xEC, 0x11};
  int pad_idx = 0;
  while (static_cast<int>(data_cw.size()) < spec->total_data_codewords) {
    data_cw.push_back(pad_bytes[pad_idx++ & 1]);
  }

  // Split into RS blocks & interleave (for V1..V6 ECC-L all blocks are equal size)
  const int block_data_len = spec->total_data_codewords / spec->num_blocks;
  std::vector<std::vector<uint8_t>> data_blocks(
      static_cast<size_t>(spec->num_blocks));
  std::vector<std::vector<uint8_t>> ec_blocks(
      static_cast<size_t>(spec->num_blocks));
  for (int b = 0; b < spec->num_blocks; ++b) {
    const size_t off = static_cast<size_t>(b * block_data_len);
    data_blocks[static_cast<size_t>(b)].assign(
        data_cw.begin() + static_cast<ptrdiff_t>(off),
        data_cw.begin() + static_cast<ptrdiff_t>(off + block_data_len));
    ec_blocks[static_cast<size_t>(b)] = qr_detail::RsRemainder(
        data_blocks[static_cast<size_t>(b)].data(),
        data_blocks[static_cast<size_t>(b)].size(), spec->ec_per_block);
  }

  std::vector<uint8_t> codewords;
  codewords.reserve(static_cast<size_t>(
      spec->total_data_codewords + spec->num_blocks * spec->ec_per_block));
  for (int i = 0; i < block_data_len; ++i) {
    for (int b = 0; b < spec->num_blocks; ++b) {
      codewords.push_back(
          data_blocks[static_cast<size_t>(b)][static_cast<size_t>(i)]);
    }
  }
  for (int i = 0; i < spec->ec_per_block; ++i) {
    for (int b = 0; b < spec->num_blocks; ++b) {
      codewords.push_back(
          ec_blocks[static_cast<size_t>(b)][static_cast<size_t>(i)]);
    }
  }

  const int size = spec->size;
  std::vector<uint8_t> base(static_cast<size_t>(size * size), 0);
  std::vector<uint8_t> is_func(static_cast<size_t>(size * size), 0);

  // Timing patterns
  for (int i = 0; i < size; ++i) {
    qr_detail::SetFunction(base, is_func, size, 6, i, (i % 2) == 0);
    qr_detail::SetFunction(base, is_func, size, i, 6, (i % 2) == 0);
  }
  // Finder patterns
  qr_detail::DrawFinder(base, is_func, size, 3, 3);
  qr_detail::DrawFinder(base, is_func, size, size - 4, 3);
  qr_detail::DrawFinder(base, is_func, size, 3, size - 4);
  // Alignment pattern (V2..V6)
  if (spec->align_pos > 0) {
    qr_detail::DrawAlignment(base, is_func, size, spec->align_pos,
                             spec->align_pos);
  }
  // Reserve format info cells
  qr_detail::DrawFormatBits(base, is_func, size, 0);

  // Place data bits in zig-zag columns
  size_t bit_index = 0;
  const size_t total_bits = codewords.size() * 8;
  for (int right = size - 1; right >= 1; right -= 2) {
    if (right == 6) right = 5;
    for (int vert = 0; vert < size; ++vert) {
      for (int j = 0; j < 2; ++j) {
        const int x = right - j;
        const bool upward = (((right + 1) & 2) == 0);
        const int y = upward ? (size - 1 - vert) : vert;
        const size_t idx = static_cast<size_t>(y * size + x);
        if (!is_func[idx] && bit_index < total_bits) {
          const bool dark =
              ((codewords[bit_index >> 3] >> (7 - (bit_index & 7))) & 1) != 0;
          base[idx] = dark ? 1 : 0;
          ++bit_index;
        }
      }
    }
  }

  // Pick best mask 0..7
  int best_mask = 0;
  int best_penalty = 1 << 30;
  std::vector<uint8_t> best_mod;
  for (int m = 0; m < 8; ++m) {
    std::vector<uint8_t> candidate = base;
    for (int y = 0; y < size; ++y) {
      for (int x = 0; x < size; ++x) {
        const size_t idx = static_cast<size_t>(y * size + x);
        if (!is_func[idx] && qr_detail::MaskBit(m, x, y)) {
          candidate[idx] ^= 1;
        }
      }
    }
    qr_detail::DrawFormatBits(candidate, is_func, size, m);
    const int p = qr_detail::PenaltyScore(candidate, size);
    if (p < best_penalty) {
      best_penalty = p;
      best_mask = m;
      best_mod = std::move(candidate);
    }
  }
  (void)best_mask;

  out.size = size;
  out.modules = std::move(best_mod);
  return out;
}

}  // namespace crossdesk::lan

#endif  // _YUNDESK_LAN_QR_CODE_H_
