// 新板编码器与 hardware/tools/pcb1_2_player.html（方向 A）逐字节对比。
// 向量由 core/tools/gen_pcb12_vectors.mjs 从播放页生成（core/tests/data/pcb12_vectors.txt）；
// 其中 travel 那组和 C4-AI 决赛版 NewBoardFrame.ets 的 encodeNewBoard 输出一致。
#include <cstdio>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <utility>

#include "lingtouch/config.h"
#include "lingtouch/engine.h"
#include "lingtouch/tactile.h"
#include "test_harness.h"

using namespace lingtouch;

namespace {

std::string hex(const Pcb12Frame& f) {
  std::string s;
  char buf[3];
  for (uint8_t b : f) {
    std::snprintf(buf, sizeof(buf), "%02x", b);
    s += buf;
  }
  return s;
}

template <size_t N>
std::array<Dot, N> parse_dots(const std::string& s) {
  std::array<Dot, N> d{};
  for (size_t i = 0; i < N; ++i) d[i] = static_cast<Dot>(s[i] - '0');
  return d;
}

std::array<CellState, kGridCells> parse_cells(const std::string& s) {
  std::array<CellState, kGridCells> c{};
  for (int i = 0; i < kGridCells; ++i) c[i] = static_cast<CellState>(s[i] - '0');
  return c;
}

UnknownCellPolicy parse_policy(const std::string& s) {
  return s == "raised" ? UnknownCellPolicy::kRaised : UnknownCellPolicy::kFlat;
}

int count_raised(const HandleFrame& f) {
  int n = 0;
  for (Dot d : f.main) n += d == Dot::kRaised;
  for (Dot d : f.signal) n += d == Dot::kRaised;
  return n;
}

}  // namespace

LT_TEST(vectors_match_player_page) {
  std::ifstream in(LINGTOUCH_SOURCE_ROOT "/core/tests/data/pcb12_vectors.txt");
  LT_CHECK_MSG(in.good(), "缺少 core/tests/data/pcb12_vectors.txt");
  std::string line;
  int frames = 0, travels = 0;
  while (std::getline(in, line)) {
    if (line.empty() || line[0] == '#') continue;
    std::istringstream is(line);
    std::string kind, policy, main, signal, want_hex;
    int cap = 0, want_kept = 0;
    is >> kind >> policy >> cap >> main;
    Result<Pcb12Encoded> got = Result<Pcb12Encoded>::failure("未知行");
    if (kind == "frame") {
      is >> signal >> want_hex >> want_kept;
      HandleFrame f;
      f.main = parse_dots<kGridCells>(main);
      f.signal = parse_dots<kSignalDots>(signal);
      got = encode_pcb12(f, parse_policy(policy), cap);
      ++frames;
    } else if (kind == "travel") {
      is >> want_hex >> want_kept;
      got = encode_pcb12(travel_frame(parse_cells(main)), parse_policy(policy), cap);
      ++travels;
    }
    LT_CHECK_MSG(got, line);
    if (!got) continue;
    LT_CHECK_MSG(hex(got.value().bytes) == want_hex, line + " → " + hex(got.value().bytes));
    LT_CHECK_MSG(got.value().kept == want_kept, line);
  }
  LT_CHECK(frames > 300);
  LT_CHECK(travels > 300);
}

LT_TEST(every_dot_has_its_own_bit) {
  std::set<std::pair<int, int>> seen;
  for (int i = 0; i < kHandleDots; ++i) {
    HandleFrame f;
    if (i < kGridCells) f.main[i] = Dot::kRaised;
    else f.signal[i - kGridCells] = Dot::kRaised;
    Result<Pcb12Encoded> e = encode_pcb12(f, UnknownCellPolicy::kFlat, kHandleDots);
    LT_CHECK(e);
    int bits = 0;
    for (int p = 0; p < kPcb12Modules; ++p) {
      LT_CHECK((e.value().bytes[p] & 0xC0) == 0);  // 只用低 6 位
      for (int b = 0; b < 6; ++b) {
        if (e.value().bytes[p] & (1 << b)) {
          ++bits;
          seen.insert({p, b});
          if (i >= kGridCells) LT_CHECK(p == 9);  // 信号位都在 pos10（U48）
          else LT_CHECK(p < 9);
        }
      }
    }
    LT_CHECK(bits == 1);
  }
  LT_CHECK(seen.size() == static_cast<size_t>(kHandleDots));
}

LT_TEST(decode_inverts_encode_below_cap) {
  uint32_t s = 12345;
  auto next = [&s]() {
    s = s * 1664525u + 1013904223u;
    return s >> 8;
  };
  for (int k = 0; k < 500; ++k) {
    HandleFrame f;
    for (Dot& d : f.main) d = (next() % 4 == 0) ? Dot::kRaised : Dot::kFlat;
    for (Dot& d : f.signal) d = (next() % 3 == 0) ? Dot::kRaised : Dot::kFlat;
    Result<Pcb12Encoded> e = encode_pcb12(f, UnknownCellPolicy::kFlat, kHandleDots);
    LT_CHECK(e);
    LT_CHECK(e.value().kept == count_raised(f));
    HandleFrame back = decode_pcb12(e.value().bytes);
    LT_CHECK(back.main == f.main);
    LT_CHECK(back.signal == f.signal);
  }
}

LT_TEST(cap_keeps_signal_then_nearest_rows_center_out) {
  HandleFrame f;
  f.main.fill(Dot::kRaised);
  f.signal.fill(Dot::kRaised);
  Result<Pcb12Encoded> e = encode_pcb12(f, UnknownCellPolicy::kFlat, 20);
  LT_CHECK(e);
  LT_CHECK(e.value().wanted == kHandleDots);
  LT_CHECK(e.value().kept == 20);
  HandleFrame shown = decode_pcb12(e.value().bytes);
  for (Dot d : shown.signal) LT_CHECK(d == Dot::kRaised);
  // 剩 14 点：最近一行 9 点全留，倒数第二行留中间 5 点（列 2–6）
  for (int c = 0; c < kGridCols; ++c) LT_CHECK(shown.main[cell_index(5, c)] == Dot::kRaised);
  for (int c = 0; c < kGridCols; ++c)
    LT_CHECK(shown.main[cell_index(4, c)] == ((c >= 2 && c <= 6) ? Dot::kRaised : Dot::kFlat));
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < kGridCols; ++c) LT_CHECK(shown.main[cell_index(r, c)] == Dot::kFlat);
}

LT_TEST(policy_and_cap_must_be_valid) {
  HandleFrame f;
  f.main.fill(Dot::kUnknown);
  const UnknownCellPolicy unset = static_cast<UnknownCellPolicy>(0);
  LT_CHECK(!encode_pcb12(f, unset, 20));
  LT_CHECK(!encode_pcb12(f, UnknownCellPolicy::kFlat, 5));
  LT_CHECK(!encode_pcb12(f, UnknownCellPolicy::kFlat, 61));
  Result<Pcb12Encoded> flat = encode_pcb12(f, UnknownCellPolicy::kFlat, 60);
  Result<Pcb12Encoded> raised = encode_pcb12(f, UnknownCellPolicy::kRaised, 60);
  LT_CHECK(flat && flat.value().kept == 0);
  LT_CHECK(raised && raised.value().kept == kGridCells);
  HandleFrame bad;
  bad.main[0] = static_cast<Dot>(7);
  LT_CHECK(!encode_pcb12(bad, UnknownCellPolicy::kFlat, 20));
}

LT_TEST(signal_summary_regions) {
  std::array<Dot, kGridCells> main{};
  LT_CHECK(summarize_signal(main) == (std::array<Dot, kSignalDots>{}));
  main[cell_index(2, 8)] = Dot::kRaised;   // 远、右
  main[cell_index(3, 0)] = Dot::kUnknown;  // 近、左：只有未知
  main[cell_index(5, 4)] = Dot::kUnknown;  // 近、中：未知 + 凸 → 凸
  main[cell_index(4, 5)] = Dot::kRaised;
  const std::array<Dot, kSignalDots> s = summarize_signal(main);
  LT_CHECK(s[signal_index(0, 0)] == Dot::kFlat);
  LT_CHECK(s[signal_index(0, 1)] == Dot::kFlat);
  LT_CHECK(s[signal_index(0, 2)] == Dot::kRaised);
  LT_CHECK(s[signal_index(1, 0)] == Dot::kUnknown);
  LT_CHECK(s[signal_index(1, 1)] == Dot::kRaised);
  LT_CHECK(s[signal_index(1, 2)] == Dot::kFlat);
}

LT_TEST(engine_uses_configured_cap) {
  Result<Config> cfg = default_config();
  LT_CHECK(cfg);
  if (!cfg) return;
  LT_CHECK(cfg.value().tactile.max_raised_dots == 20);
  LT_CHECK(cfg.value().height_view.max_forward_m == 2.0);
  Engine engine(cfg.value());
  HandleFrame f;
  f.main.fill(Dot::kRaised);
  Result<Pcb12Encoded> e = engine.encode_handle(f, UnknownCellPolicy::kFlat);
  LT_CHECK(e && e.value().kept == 20);
  // 还没有帧：出行图不发
  LT_CHECK(!engine.encode_travel(engine.latest_grid(), UnknownCellPolicy::kFlat));
}

LT_TEST_MAIN()
