#!/usr/bin/env node
// 用 hardware/tools/pcb1_2_player.html 里的位 → 点表（方向 A，11/11 实物选定）生成新板编码的测试向量。
// 拼帧规则（信号位缩略、超过同时凸起上限时留哪些点）照 C4-AI 决赛版
// （c4ai-final 分支 apps/harmony/entry/src/main/ets/device/NewBoardFrame.ets 的 encodeNewBoard）。
// C++ 编码器（core/src/tactile_pcb12.cpp）在 core/tests/test_tactile_pcb12.cpp 里逐字节对比这些向量。
//
//   node core/tools/gen_pcb12_vectors.mjs          # 重新生成 core/tests/data/pcb12_vectors.txt
//   node core/tools/gen_pcb12_vectors.mjs --check  # 只检查已提交的向量是否仍与播放页一致
//
// 向量格式（每行一个）：
//   frame  <flat|raised> <上限> <主阵 54 位 0/1/2> <信号位 6 位 0/1/2> <10 字节 hex> <实际凸起点数>
//          主阵 6 行 × 9 列行优先，row 0 最远；信号位 2 行 × 3 列行优先，row 0 远，列 = 左/中/右
//   travel <flat|raised> <上限> <出行图 54 位 0/1/2> <10 字节 hex> <实际凸起点数>
//          = 出行图放上主阵、信号位按缩略算，再编码（决赛版 encodeNewBoard）

import { createHash } from 'node:crypto';
import { readFileSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const HERE = dirname(fileURLToPath(import.meta.url));
const ROOT = join(HERE, '..', '..');
const PLAYER = join(ROOT, 'hardware', 'tools', 'pcb1_2_player.html');
const TARGET = join(ROOT, 'core', 'tests', 'data', 'pcb12_vectors.txt');

// 播放页里"位 → 点的换算"那一段原样拿来执行，不在这里另抄一份表。
function loadMapping() {
  // Windows 上按 CRLF 检出时也要和 LF 算出同一个 sha256
  const html = readFileSync(PLAYER, 'utf8').replace(/\r\n/g, '\n');
  const start = html.indexOf('// ───────── 位 → 点');
  const end = html.indexOf('// ────────────────────────────────────────────────────────────────────', start);
  if (start < 0 || end < 0) throw new Error('播放页里找不到"位 → 点"那一段，换算代码的标记行被改了');
  const code = html.slice(start, end);
  const { BASE, cellOf } = new Function(`${code}\nreturn { BASE, cellOf };`)();
  return { code, BASE, cellOf };
}

const ROWS = 6;
const COLS = 9;
const COL_ORDER = [4, 3, 5, 2, 6, 1, 7, 0, 8];  // 决赛版：每行从中间往两边留

function encodeFrame(m, main, sig, raisedUnknown, cap) {
  const up = (v) => v === 1 || (raisedUnknown && v === 2);
  const bytes = new Uint8Array(10);
  let kept = 0;
  for (let r = 0; r < 2; r++) {
    for (let c = 0; c < 3; c++) {
      if (up(sig[r * 3 + c])) {
        const [p, bit] = m.cellOf(m.BASE.sig, r, c, 0);
        bytes[p] |= 1 << bit;
        kept++;
      }
    }
  }
  for (let r = ROWS - 1; r >= 0; r--) {
    for (const c of COL_ORDER) {
      if (up(main[r * COLS + c]) && kept < cap) {
        const [p, bit] = m.cellOf(m.BASE.main, r, c, 0);
        bytes[p] |= 1 << bit;
        kept++;
      }
    }
  }
  return { bytes, kept };
}

// 决赛版 encodeNewBoard：先按策略把未知解析成凸/平，再由凸起的格子算信号位。
function encodeTravel(m, cells, raisedUnknown, cap) {
  const up = (v) => v === 1 || (raisedUnknown && v === 2);
  const sig = [0, 0, 0, 0, 0, 0];
  for (let i = 0; i < ROWS * COLS; i++) {
    if (up(cells[i])) {
      const r = Math.floor(i / COLS);
      const c = i % COLS;
      sig[(r < 3 ? 0 : 1) * 3 + Math.floor(c / 3)] = 1;
    }
  }
  const resolved = cells.map((v) => (up(v) ? 1 : 0));
  return encodeFrame(m, resolved, sig, false, cap);
}

// 固定种子的伪随机数，保证每次生成同一批向量。
function rng(seed) {
  let s = seed >>> 0;
  return () => {
    s = (s + 0x6d2b79f5) >>> 0;
    let t = s;
    t = Math.imul(t ^ (t >>> 15), t | 1);
    t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

function generate(m) {
  const rand = rng(20261128);
  const states = (n, pRaised, pUnknown) =>
    Array.from({ length: n }, () => {
      const x = rand();
      return x < pRaised ? 1 : x < pRaised + pUnknown ? 2 : 0;
    });
  const hex = (b) => Array.from(b, (x) => x.toString(16).padStart(2, '0')).join('');
  const lines = [];
  const frame = (policy, cap, main, sig) => {
    const e = encodeFrame(m, main, sig, policy === 'raised', cap);
    lines.push(`frame ${policy} ${cap} ${main.join('')} ${sig.join('')} ${hex(e.bytes)} ${e.kept}`);
  };
  const travel = (policy, cap, cells) => {
    const e = encodeTravel(m, cells, policy === 'raised', cap);
    lines.push(`travel ${policy} ${cap} ${cells.join('')} ${hex(e.bytes)} ${e.kept}`);
  };
  const zeros = (n) => new Array(n).fill(0);
  const fill = (n, v) => new Array(n).fill(v);

  // 单点：每个点各自凸一次，逐点核对位置
  for (let i = 0; i < ROWS * COLS; i++) {
    const main = zeros(ROWS * COLS);
    main[i] = 1;
    frame('flat', 60, main, zeros(6));
  }
  for (let i = 0; i < 6; i++) {
    const sig = zeros(6);
    sig[i] = 1;
    frame('flat', 60, zeros(ROWS * COLS), sig);
  }
  // 全平、全凸、全未知，各种上限
  for (const cap of [6, 20, 60]) {
    for (const policy of ['flat', 'raised']) {
      frame(policy, cap, zeros(ROWS * COLS), zeros(6));
      frame(policy, cap, fill(ROWS * COLS, 1), fill(6, 1));
      frame(policy, cap, fill(ROWS * COLS, 2), fill(6, 2));
      travel(policy, cap, fill(ROWS * COLS, 1));
      travel(policy, cap, fill(ROWS * COLS, 2));
    }
  }
  // 随机
  for (let k = 0; k < 300; k++) {
    const policy = rand() < 0.5 ? 'flat' : 'raised';
    const cap = [6, 12, 20, 20, 20, 30, 60][Math.floor(rand() * 7)];
    const pRaised = 0.05 + rand() * 0.5;
    const pUnknown = rand() * 0.3;
    frame(policy, cap, states(ROWS * COLS, pRaised, pUnknown), states(6, pRaised, pUnknown));
  }
  for (let k = 0; k < 300; k++) {
    const policy = rand() < 0.5 ? 'flat' : 'raised';
    const cap = [20, 20, 20, 30, 60][Math.floor(rand() * 5)];
    travel(policy, cap, states(ROWS * COLS, 0.05 + rand() * 0.5, rand() * 0.3));
  }

  const digest = createHash('sha256').update(m.code).digest('hex');
  return [
    '# 由 core/tools/gen_pcb12_vectors.mjs 用 hardware/tools/pcb1_2_player.html（方向 A）生成，不要手改。',
    `# 播放页"位 → 点"那一段 sha256: ${digest}`,
    ...lines,
    '',
  ].join('\n');
}

const mapping = loadMapping();
const text = generate(mapping);
if (process.argv.includes('--check')) {
  let committed = '';
  try {
    committed = readFileSync(TARGET, 'utf8');
  } catch {
    console.error(`缺少 ${TARGET}`);
    process.exit(1);
  }
  if (committed.replace(/\r\n/g, '\n') !== text) {
    console.error('core/tests/data/pcb12_vectors.txt 和播放页现在的表对不上：改了映射就重新生成，并同步改 core/src/tactile_pcb12.cpp');
    process.exit(1);
  }
  console.log('pcb12 向量与播放页一致');
} else {
  writeFileSync(TARGET, text);
  console.log(`写入 ${TARGET}`);
}
