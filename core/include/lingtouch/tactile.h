// 点阵编码。
//
// 新板（PCB1_2，3×3+1 个模组，固件 hardware/firmware/pcb1_2_drive）：文件后半段。
//   各功能（出行、高度图、寻物、预警）最后都交成一帧 HandleFrame，再由 encode_pcb12 编成 10 字节。
// 旧板（V2.8 固件）：BLE 服务 FFE0，写 FFE1 下发 15 字节，每字节低 6 位对应一个六点模组；
//   FFE3 通知 0x01 = 刷新完成，0x04 = 按键扫描请求。逻辑栅格 10 行 × 9 列，
//   位映射以 experiments/chi2027/visionss/frame_converter.py（硬件验证过）为准。
#pragma once

#include <array>
#include <cstdint>

#include "lingtouch/result.h"
#include "lingtouch/types.h"

namespace lingtouch {

constexpr int kLegacyRows = 10;
constexpr int kLegacyCols = 9;
constexpr int kLegacyDots = kLegacyRows * kLegacyCols;
constexpr int kLegacyModules = 15;
constexpr int kLegacyFrameBytes = 15;

// 旧板 BLE 协议常量（hardware/firmware/braille_15module_prod）
constexpr const char* kLegacyServiceUuid = "0000FFE0-0000-1000-8000-00805F9B34FB";
constexpr const char* kLegacyFrameCharUuid = "0000FFE1-0000-1000-8000-00805F9B34FB";
constexpr const char* kLegacyStatusCharUuid = "0000FFE3-0000-1000-8000-00805F9B34FB";
constexpr uint8_t kLegacyEventRefreshDone = 0x01;
constexpr uint8_t kLegacyEventScanRequest = 0x04;

// 状态 2（未知）在触点上表示为平还是凸：现在定为平（配置 tactile.unknown_cell_policy）。
// 编码函数必须显式传入，没有默认值；数值 0 不合法，防止被零初始化"悄悄"选中一种。
enum class UnknownCellPolicy : uint8_t { kFlat = 1, kRaised = 2 };

const char* unknown_policy_name(UnknownCellPolicy policy);
bool is_valid_policy(UnknownCellPolicy policy);

// 旧板逻辑栅格，row 0 最远，1 = 凸起。
using LegacyDotGrid = std::array<uint8_t, kLegacyDots>;
using LegacyFrame = std::array<uint8_t, kLegacyFrameBytes>;

// 与 frame_converter.grid_to_bytes 逐字节一致（不做镜像）。
// module_rot180 对应 frame_converter.MODULE_ROT180（真机为 true）。
LegacyFrame legacy_grid_to_bytes(const LegacyDotGrid& grid, bool module_rot180);
LegacyDotGrid legacy_bytes_to_grid(const LegacyFrame& frame, bool module_rot180);

// 与 frame_converter.mirror_grid_horizontal 一致：每行左右翻转。
LegacyDotGrid mirror_legacy_grid(const LegacyDotGrid& grid);

// 9×6 放进旧板 10×9 的最近 6 行（两者都从 1.0 m 起、每格 40 cm）：
// 新 row r → 旧 row r+4；旧 row 0–3 全平。1 → 凸，0 → 平，2 → 按 policy。
Result<LegacyDotGrid> place_on_legacy_board(const std::array<CellState, kGridCells>& cells,
                                            UnknownCellPolicy policy);

// 两个装配相关的开关都必须显式给出（配置 tactile.mirror_left_right / tactile.module_rot180）。
struct LegacyBoardLayout {
  bool mirror_left_right;
  bool module_rot180;
};

// 9×6 → 15 字节：放进旧板栅格 → （可选）左右镜像 → grid_to_bytes。
Result<LegacyFrame> encode_legacy_frame(const std::array<CellState, kGridCells>& cells,
                                        UnknownCellPolicy policy, const LegacyBoardLayout& layout);

// ═══════════════════════════════════════════════════════════════════════════
// 新板（PCB1_2）
// ═══════════════════════════════════════════════════════════════════════════

// ---- 手柄一帧：主阵 9 列 × 6 行 + 信号位 3 列 × 2 行，共 60 点 ----------------------
// 主阵 main[cell_index(row, col)]：row 0 是最远的一行（出行图里 3.0–3.4 m 那行），col 0 最左（使用者的左）。
// 信号位 signal[signal_index(row, col)]：row 0 远、row 1 近；col 0/1/2 = 左/中/右。
// 实物上信号位是主阵正下方居中的单独一个模组（U48）。
// 每个点三种状态：平、凸、未知。未知只出现在由深度图算出来的画面里（看不见的格子），
// 编码时按 UnknownCellPolicy 当凸或平，调用方必须显式给出（App 从配置取，默认平）。
enum class Dot : uint8_t { kFlat = 0, kRaised = 1, kUnknown = 2 };

constexpr int kSignalCols = 3;
constexpr int kSignalRows = 2;
constexpr int kSignalDots = kSignalCols * kSignalRows;
constexpr int kHandleDots = kGridCells + kSignalDots;  // 60

inline int signal_index(int row, int col) { return row * kSignalCols + col; }

struct HandleFrame {
  std::array<Dot, kGridCells> main{};     // 默认全平
  std::array<Dot, kSignalDots> signal{};  // 默认全平
};

// ---- 新板 BLE 协议（固件 pcb1_2_drive.ino 头注释是原文）--------------------------------
// 服务 FFE0，广播名 LingTouch-PCB12。
//   FFE1 写：10 字节 pos1..pos10（pos1..pos9 = 主阵 M1..M9，pos10 = 信号位 U48），低 6 位 = 线圈 A..F，一次写一帧
//   FFE3 通知：2 字节事件，0x01 00 = 刷新完成，0x04 00 = SW1 按下
// 一次刷新约 0.6 秒，刷新中别再写：等到"刷新完成"再写最新的一帧。
constexpr const char* kPcb12DeviceName = "LingTouch-PCB12";
constexpr int kPcb12Modules = 10;
constexpr uint8_t kPcb12EventRefreshDone = 0x01;
constexpr uint8_t kPcb12EventButton = 0x04;
using Pcb12Frame = std::array<uint8_t, kPcb12Modules>;

struct Pcb12Encoded {
  Pcb12Frame bytes{};
  int wanted = 0;  // 按 policy 解析之后该凸的点数（主阵 + 信号位）
  int kept = 0;    // 实际编进去的点数；wanted > kept 说明有点因为上限没凸
};

// HandleFrame → 10 字节。位 → 点的对应照 hardware/tools/pcb1_2_player.html 方向 A（11/11 实物选定），
// 测试向量由 core/tools/gen_pcb12_vectors.mjs 从播放页生成；改映射时播放页、pcb1_2_ble_test.html、这里一起改。
// max_raised = 同时凸起上限（配置 tactile.max_raised_dots，6–60）：超过时信号位全留，主阵从最近一行往远留、
// 每行从中间往两边留，其余不凸（C4-AI 决赛版做法；只是这块板的电源保护，不是设计约束）。
Result<Pcb12Encoded> encode_pcb12(const HandleFrame& frame, UnknownCellPolicy policy, int max_raised);

// 10 字节 → 哪些点凸（只有平和凸）。测试、界面镜像用。
HandleFrame decode_pcb12(const Pcb12Frame& bytes);

// 信号位缩略（C4-AI 决赛版）：信号位每个点管主阵一块——左/中/右 = 第 0–2 / 3–5 / 6–8 列，
// 远/近 = 第 0–2 / 3–5 行。块里有凸 → 凸；没有凸但有未知 → 未知（编码时按 policy）；否则平。
std::array<Dot, kSignalDots> summarize_signal(const std::array<Dot, kGridCells>& main);

// 出行图 → 手柄一帧（C4-AI 决赛版的出行画面）：0/1/2 → 平/凸/未知原样放上主阵，信号位用 summarize_signal。
// 不做左右镜像：col 0 就是使用者的左（旧板的 tactile.mirror_left_right 只管旧板）。
HandleFrame travel_frame(const std::array<CellState, kGridCells>& cells);

}  // namespace lingtouch
