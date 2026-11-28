// 新板（PCB1_2）编码。和 hardware/tools/pcb1_2_player.html（方向 A）逐字节一致，
// 由 core/tests/test_tactile_pcb12.cpp 对照 core/tools/gen_pcb12_vectors.mjs 生成的向量检查。
#include <string>

#include "lingtouch/tactile.h"

namespace lingtouch {
namespace {

// 照抄播放页"位 → 点的换算"：测试页画法里每个模组竖着（2 列 × 3 行），九个摆成 3×3，
// NINE_LAYOUT[mr][mc] = 模组 pos（0..8 = M1..M9），MAP_NINE[bit] = 线圈 A..F 在模组里的 [行, 列]。
constexpr int kNineLayout[3][3] = {{2, 5, 8}, {1, 4, 7}, {0, 3, 6}};
constexpr int kMapNine[6][2] = {{2, 1}, {1, 1}, {0, 1}, {2, 0}, {1, 0}, {0, 0}};
constexpr int kSignalPos = 9;  // pos10 = 信号位 U48
// 超过上限时，主阵每行留点的顺序：从中间往两边（决赛版 COL_ORDER）
constexpr int kColOrder[kGridCols] = {4, 3, 5, 2, 6, 1, 7, 0, 8};

struct DotAddr {
  uint8_t pos = 0;
  uint8_t bit = 0;
};

struct Tables {
  std::array<DotAddr, kGridCells> main{};
  std::array<DotAddr, kSignalDots> signal{};
};

Tables build_tables() {
  Tables t;
  for (int mr = 0; mr < 3; ++mr) {
    for (int mc = 0; mc < 3; ++mc) {
      for (int bit = 0; bit < 6; ++bit) {
        // 测试页画法坐标 (R 0..8, C 0..5) 顺时针转 90° 得方向 A：行 = C，列 = 8 − R
        const int R = mr * 3 + kMapNine[bit][0];
        const int C = mc * 2 + kMapNine[bit][1];
        t.main[cell_index(C, 8 - R)] =
            DotAddr{static_cast<uint8_t>(kNineLayout[mr][mc]), static_cast<uint8_t>(bit)};
      }
    }
  }
  for (int bit = 0; bit < 6; ++bit) {
    // 播放页 MAP_SIG[bit] = [2 − r, 1 − c]，放进 sig[c'][2 − r']：行 = 1 − c，列 = r
    const int r = kMapNine[bit][0];
    const int c = kMapNine[bit][1];
    t.signal[signal_index(1 - c, r)] = DotAddr{static_cast<uint8_t>(kSignalPos), static_cast<uint8_t>(bit)};
  }
  return t;
}

const Tables& tables() {
  static const Tables t = build_tables();
  return t;
}

bool valid_dot(Dot d) { return d == Dot::kFlat || d == Dot::kRaised || d == Dot::kUnknown; }

}  // namespace

Result<Pcb12Encoded> encode_pcb12(const HandleFrame& frame, UnknownCellPolicy policy, int max_raised) {
  if (!is_valid_policy(policy)) {
    return Result<Pcb12Encoded>::failure("状态未知的点凸还是平没有设定（必须显式选择 flat 或 raised）");
  }
  if (max_raised < kSignalDots || max_raised > kHandleDots) {
    return Result<Pcb12Encoded>::failure("同时凸起上限应在 6–60 之间，实际为 " + std::to_string(max_raised));
  }
  for (Dot d : frame.main)
    if (!valid_dot(d)) return Result<Pcb12Encoded>::failure("主阵里有不认识的点状态");
  for (Dot d : frame.signal)
    if (!valid_dot(d)) return Result<Pcb12Encoded>::failure("信号位里有不认识的点状态");

  const bool unknown_up = policy == UnknownCellPolicy::kRaised;
  auto up = [unknown_up](Dot d) { return d == Dot::kRaised || (d == Dot::kUnknown && unknown_up); };
  const Tables& t = tables();
  Pcb12Encoded out;

  for (int i = 0; i < kSignalDots; ++i) {
    if (!up(frame.signal[i])) continue;
    ++out.wanted;
    out.bytes[t.signal[i].pos] |= static_cast<uint8_t>(1u << t.signal[i].bit);
    ++out.kept;  // 信号位全留
  }
  for (int row = kGridRows - 1; row >= 0; --row) {
    for (int col : kColOrder) {
      const int i = cell_index(row, col);
      if (!up(frame.main[i])) continue;
      ++out.wanted;
      if (out.kept >= max_raised) continue;
      out.bytes[t.main[i].pos] |= static_cast<uint8_t>(1u << t.main[i].bit);
      ++out.kept;
    }
  }
  return Result<Pcb12Encoded>::success(out);
}

HandleFrame decode_pcb12(const Pcb12Frame& bytes) {
  const Tables& t = tables();
  HandleFrame f;
  for (int i = 0; i < kGridCells; ++i)
    f.main[i] = ((bytes[t.main[i].pos] >> t.main[i].bit) & 1u) ? Dot::kRaised : Dot::kFlat;
  for (int i = 0; i < kSignalDots; ++i)
    f.signal[i] = ((bytes[t.signal[i].pos] >> t.signal[i].bit) & 1u) ? Dot::kRaised : Dot::kFlat;
  return f;
}

std::array<Dot, kSignalDots> summarize_signal(const std::array<Dot, kGridCells>& main) {
  std::array<Dot, kSignalDots> s{};
  for (int row = 0; row < kGridRows; ++row) {
    for (int col = 0; col < kGridCols; ++col) {
      Dot& out = s[signal_index(row < kGridRows / 2 ? 0 : 1, col / kSignalCols)];
      const Dot d = main[cell_index(row, col)];
      if (d == Dot::kRaised) {
        out = Dot::kRaised;
      } else if (d == Dot::kUnknown && out == Dot::kFlat) {
        out = Dot::kUnknown;
      }
    }
  }
  return s;
}

HandleFrame travel_frame(const std::array<CellState, kGridCells>& cells) {
  HandleFrame f;
  for (int i = 0; i < kGridCells; ++i) {
    switch (cells[i]) {
      case CellState::kFree:
        f.main[i] = Dot::kFlat;
        break;
      case CellState::kOccupied:
        f.main[i] = Dot::kRaised;
        break;
      default:
        f.main[i] = Dot::kUnknown;
        break;
    }
  }
  f.signal = summarize_signal(f.main);
  return f;
}

}  // namespace lingtouch
