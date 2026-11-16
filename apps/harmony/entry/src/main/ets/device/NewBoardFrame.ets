/**
 * 9×6 栅格 → 新板（PCB1_2，固件 pcb1_2_drive）10 字节帧：pos1..pos9 是主阵九个模组，pos10 是信号位，低 6 位 = 线圈 A..F。
 * 位 → 点的表和 hardware/tools/pcb1_2_player.html 是同一份，方向 A（Hsinlung 11/11 实物选定）。改映射两处一起改。
 *
 * 主阵：cells 第 0 行最远、每行从左到右 9 格，原样对到手柄 6 行 × 9 列。
 * 信号位：3 列 × 2 行 = 左/中/右 × 远三行/近三行 里有没有凸起的点。
 * 同时凸起上限 MAX_DOTS：超过时信号位全留，主阵从最近一行往远留、每行从中间往两边留，其余不凸。
 */
const ROWS = 6;
const COLS = 9;
const SIG_POS = 9;
export const MAX_DOTS = 20;

const NINE_LAYOUT: number[][] = [[2, 5, 8], [1, 4, 7], [0, 3, 6]];
const MAP_NINE: number[][] = [[2, 1], [1, 1], [0, 1], [2, 0], [1, 0], [0, 0]];  // 线圈 A..F 在测试页画法里的 [行, 列]
const COL_ORDER: number[] = [4, 3, 5, 2, 6, 1, 7, 0, 8];

const mainPos: number[] = [];
const mainBit: number[] = [];
const sigBit: number[] = [];

function buildTables(): void {
  if (mainPos.length > 0) {
    return;
  }
  for (let i = 0; i < ROWS * COLS; i++) {
    mainPos.push(0);
    mainBit.push(0);
  }
  for (let i = 0; i < 6; i++) {
    sigBit.push(0);
  }
  for (let mr = 0; mr < 3; mr++) {
    for (let mc = 0; mc < 3; mc++) {
      for (let bit = 0; bit < 6; bit++) {
        const r = MAP_NINE[bit][0];
        const c = MAP_NINE[bit][1];
        const row = mc * 2 + c;
        const col = 8 - (mr * 3 + r);
        mainPos[row * COLS + col] = NINE_LAYOUT[mr][mc];
        mainBit[row * COLS + col] = bit;
      }
    }
  }
  for (let bit = 0; bit < 6; bit++) {
    const r = MAP_NINE[bit][0];
    const c = MAP_NINE[bit][1];
    sigBit[(1 - c) * 3 + r] = bit;
  }
}

export class NewBoardFrame {
  bytes: Uint8Array = new Uint8Array(10);
  wanted: number = 0;  // 栅格里该凸的点数（不含信号位）
  cells: string = '';
  kept: number = 0;    // 实际发出的点数（含信号位）
}

/** cells：54 个字符，'0' 空、'1' 障碍、其余未知；unknownRaised：未知格凸不凸。 */
export function encodeNewBoard(cells: string, unknownRaised: boolean, signalsEnabled: boolean = true): NewBoardFrame {
  buildTables();
  const out = new NewBoardFrame();
  const up: boolean[] = [];
  const sig: boolean[] = [false, false, false, false, false, false];
  for (let i = 0; i < ROWS * COLS; i++) {
    const ch = cells.charAt(i);
    const on = ch === '1' || (unknownRaised && ch !== '0');
    up.push(on);
    if (on) {
      out.wanted++;
      const r = Math.floor(i / COLS);
      const c = i % COLS;
      sig[(r < 3 ? 0 : 1) * 3 + Math.floor(c / 3)] = true;
    }
  }
  for (let i = 0; i < 6; i++) {
    if (signalsEnabled && sig[i]) {
      out.bytes[SIG_POS] |= 1 << sigBit[i];
      out.kept++;
    }
  }
  for (let r = ROWS - 1; r >= 0; r--) {
    for (let k = 0; k < COLS; k++) {
      const i = r * COLS + COL_ORDER[k];
      if (up[i] && out.kept < MAX_DOTS) {
        out.bytes[mainPos[i]] |= 1 << mainBit[i];
        out.kept++;
      }
    }
  }
  for (let i = 0; i < ROWS * COLS; i++) {
    out.cells += (out.bytes[mainPos[i]] & (1 << mainBit[i])) !== 0 ? '1' : '0';
  }
  return out;
}
