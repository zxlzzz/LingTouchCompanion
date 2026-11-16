/**
 * 平板一次测全：JPEG 解码和系统自带推理框架（MindSpore Lite）。
 * 模型从两处找：安装包里的 rawfile/models/*.ms，和应用沙箱 files/models/*.ms（可用 hdc file send 推进去，不用重装）。
 * 每个模型：能不能加载、输入输出形状、1/2/4 线程各跑多快；并把一次的输入和输出原样存到 files/probe/，回电脑上对答案。
 */
import { mindSporeLite } from '@kit.MindSporeLiteKit';
import { image } from '@kit.ImageKit';
import { fileIo as fs } from '@kit.CoreFileKit';
import { common } from '@kit.AbilityKit';
import { errText, ProbeLog } from './ProbeLog';

export class NamedModel {
  name: string = '';
  data: ArrayBuffer = new ArrayBuffer(0);
}

export class LoadedModel {
  name: string = '';
  model: mindSporeLite.Model | undefined = undefined;
  width: number = 0;
  height: number = 0;
  nchw: boolean = true;
  elementNum: number = 0;
}

export function findModels(log: ProbeLog, context: common.UIAbilityContext): NamedModel[] {
  const out: NamedModel[] = [];
  try {
    const names = context.resourceManager.getRawFileListSync('models');
    for (const n of names) {
      if (!n.endsWith('.ms')) {
        continue;
      }
      const u = context.resourceManager.getRawFileContentSync(`models/${n}`);
      const m = new NamedModel();
      m.name = n;
      m.data = u.buffer.slice(u.byteOffset, u.byteOffset + u.byteLength);
      out.push(m);
    }
  } catch (e) {
    log.add(`安装包里没有 rawfile/models：${errText(e as Object)}`);
  }
  const dir = `${context.filesDir}/models`;
  try {
    if (fs.accessSync(dir)) {
      for (const n of fs.listFileSync(dir)) {
        if (!n.endsWith('.ms')) {
          continue;
        }
        const st = fs.statSync(`${dir}/${n}`);
        const buf = new ArrayBuffer(st.size);
        const f = fs.openSync(`${dir}/${n}`, fs.OpenMode.READ_ONLY);
        fs.readSync(f.fd, buf);
        fs.closeSync(f);
        const m = new NamedModel();
        m.name = `files:${n}`;
        m.data = buf;
        out.push(m);
      }
    }
  } catch (e) {
    log.add(`读 files/models 出错：${errText(e as Object)}`);
  }
  const names: string[] = [];
  for (const m of out) {
    names.push(`${m.name}(${m.data.byteLength} 字节)`);
  }
  log.add(`找到模型 ${out.length} 个：${names.join('，')}`);
  return out;
}

function makeContext(target: string, threads: number): mindSporeLite.Context {
  const context: mindSporeLite.Context = {};
  context.target = [target];
  if (target === 'cpu') {
    context.cpu = {};
    context.cpu.threadNum = threads;
    context.cpu.precisionMode = 'enforce_fp32';
  } else {
    context.nnrt = {};
  }
  return context;
}

export async function loadModel(log: ProbeLog, m: NamedModel, target: string, threads: number): Promise<LoadedModel | undefined> {
  const t = Date.now();
  try {
    const model = await mindSporeLite.loadModelFromBuffer(m.data, makeContext(target, threads));
    const inputs = model.getInputs();
    const lm = new LoadedModel();
    lm.name = m.name;
    lm.model = model;
    const descs: string[] = [];
    for (const i of inputs) {
      descs.push(`${i.name} 形状 [${i.shape.join(',')}] 类型 ${i.dtype} 排布 ${i.format} 元素 ${i.elementNum}`);
    }
    log.add(`加载 ${m.name}（${target}，${threads} 线程）成功，${Date.now() - t} ms；输入：${descs.join('；')}`);
    if (inputs.length > 0 && inputs[0].shape.length === 4) {
      const s = inputs[0].shape;
      lm.nchw = s[1] === 3;
      lm.height = lm.nchw ? s[2] : s[1];
      lm.width = lm.nchw ? s[3] : s[2];
      lm.elementNum = inputs[0].elementNum;
    }
    return lm;
  } catch (e) {
    log.add(`加载 ${m.name}（${target}，${threads} 线程）失败，${Date.now() - t} ms：${errText(e as Object)}`);
    return undefined;
  }
}

export class Decoded {
  rgba: Uint8Array = new Uint8Array(0);
  width: number = 0;
  height: number = 0;
  decodeMs: number = 0;
  readMs: number = 0;
  note: string = '';
}

/** JPEG → 指定大小的 RGBA 像素（直接拉伸到 w×h） */
export async function decodeJpeg(jpeg: ArrayBuffer, w: number, h: number): Promise<Decoded> {
  const d = new Decoded();
  const t0 = Date.now();
  const src = image.createImageSource(jpeg);
  const size: image.Size = { width: w, height: h };
  const opts: image.DecodingOptions = { desiredSize: size, desiredPixelFormat: image.PixelMapFormat.RGBA_8888 };
  const map = await src.createPixelMap(opts);
  const t1 = Date.now();
  const info = await map.getImageInfo();
  const buf = new ArrayBuffer(info.size.width * info.size.height * 4);
  await map.readPixelsToBuffer(buf);
  const t2 = Date.now();
  d.rgba = new Uint8Array(buf);
  d.width = info.size.width;
  d.height = info.size.height;
  d.decodeMs = t1 - t0;
  d.readMs = t2 - t1;
  d.note = `像素格式 ${info.pixelFormat}，前 4 字节 ${d.rgba[0]},${d.rgba[1]},${d.rgba[2]},${d.rgba[3]}`;
  await map.release();
  await src.release();
  return d;
}

/** RGBA 像素 → 模型输入（float32，0–1，RGB 顺序）。nchw 决定排布。 */
export function toTensor(d: Decoded, nchw: boolean): Float32Array {
  const n = d.width * d.height;
  const out = new Float32Array(n * 3);
  const px = d.rgba;
  if (nchw) {
    for (let i = 0; i < n; i++) {
      out[i] = px[4 * i] / 255;
      out[n + i] = px[4 * i + 1] / 255;
      out[2 * n + i] = px[4 * i + 2] / 255;
    }
  } else {
    for (let i = 0; i < n; i++) {
      out[3 * i] = px[4 * i] / 255;
      out[3 * i + 1] = px[4 * i + 1] / 255;
      out[3 * i + 2] = px[4 * i + 2] / 255;
    }
  }
  return out;
}

/** 没有相机画面时用的假输入：灰底上一块亮方块（只为了量速度和对答案） */
export function fakeImage(w: number, h: number): Decoded {
  const d = new Decoded();
  d.width = w;
  d.height = h;
  d.rgba = new Uint8Array(w * h * 4);
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      const inBox = x > w / 3 && x < w / 2 && y > h / 3 && y < h / 2;
      const v = inBox ? 220 : (x + y) % 128;
      const k = 4 * (y * w + x);
      d.rgba[k] = v;
      d.rgba[k + 1] = v;
      d.rgba[k + 2] = inBox ? 40 : v;
      d.rgba[k + 3] = 255;
    }
  }
  return d;
}

/** YOLO 那种输出（一维是 84 = 4 个框数 + 80 类）里分数最高的一个，和杯子（41）、瓶子（39）各自最高的 */
function summarize(data: Float32Array, shape: number[]): string {
  let min = Infinity;
  let max = -Infinity;
  let sum = 0;
  for (let i = 0; i < data.length; i++) {
    const v = data[i];
    if (v < min) {
      min = v;
    }
    if (v > max) {
      max = v;
    }
    sum += v;
  }
  let text = `最小 ${min.toFixed(4)} 最大 ${max.toFixed(4)} 平均 ${(sum / data.length).toFixed(4)}`;
  if (shape.length !== 3 || (shape[1] !== 84 && shape[2] !== 84)) {
    return text;
  }
  const channelsFirst = shape[1] === 84;
  const count = channelsFirst ? shape[2] : shape[1];
  const at = (box: number, ch: number): number => channelsFirst ? data[ch * count + box] : data[box * 84 + ch];
  let best = 0;
  let bestBox = 0;
  let bestCls = 0;
  let cup = 0;
  let cupBox = 0;
  let bottle = 0;
  for (let b = 0; b < count; b++) {
    for (let c = 0; c < 80; c++) {
      const v = at(b, 4 + c);
      if (v > best) {
        best = v;
        bestBox = b;
        bestCls = c;
      }
      if (c === 41 && v > cup) {
        cup = v;
        cupBox = b;
      }
      if (c === 39 && v > bottle) {
        bottle = v;
      }
    }
  }
  const box = (b: number): string => `[${at(b, 0).toFixed(0)},${at(b, 1).toFixed(0)},${at(b, 2).toFixed(0)},${at(b, 3).toFixed(0)}]`;
  text += `；最高分 类 ${bestCls} ${best.toFixed(3)} 框 ${box(bestBox)}；杯子 ${cup.toFixed(3)} 框 ${box(cupBox)}；瓶子 ${bottle.toFixed(3)}`;
  return text;
}

export class RunResult {
  ms: number = -1;
  summary: string = '';
}

/** 跑一次推理。saveAs 非空时把输入和各个输出原样存盘。 */
export async function runOnce(log: ProbeLog, lm: LoadedModel, tensor: Float32Array, saveAs: string): Promise<RunResult> {
  const r = new RunResult();
  const model = lm.model;
  if (model === undefined) {
    return r;
  }
  try {
    const inputs = model.getInputs();
    const inputBytes = tensor.buffer as ArrayBuffer;
    inputs[0].setData(inputBytes);
    const t = Date.now();
    const outputs = await model.predict(inputs);
    r.ms = Date.now() - t;
    const parts: string[] = [];
    for (let k = 0; k < outputs.length; k++) {
      const o = outputs[k];
      const data = new Float32Array(o.getData());
      parts.push(`输出${k} ${o.name} 形状 [${o.shape.join(',')}] 类型 ${o.dtype}：${summarize(data, o.shape)}`);
      if (saveAs !== '') {
        log.writeBytes(`${saveAs}.out${k}.bin`, o.getData());
      }
    }
    r.summary = parts.join('\n');
    if (saveAs !== '') {
      log.writeBytes(`${saveAs}.in.bin`, inputBytes);
    }
  } catch (e) {
    r.summary = `推理出错：${errText(e as Object)}`;
  }
  return r;
}

/** 一个模型的完整测试。jpeg 没有时用假图。 */
export async function probeModel(log: ProbeLog, m: NamedModel, jpeg: ArrayBuffer | undefined): Promise<void> {
  const tag = m.name.replace(':', '_');
  const threadsList: number[] = [1, 2, 4];
  for (const threads of threadsList) {
    const lm = await loadModel(log, m, 'cpu', threads);
    if (lm === undefined) {
      return;  // 加载不了，换线程数也一样
    }
    if (lm.width === 0) {
      log.add(`${m.name}：输入不是 4 维，跳过`);
      return;
    }
    let d: Decoded;
    if (jpeg !== undefined) {
      try {
        d = await decodeJpeg(jpeg, lm.width, lm.height);
        log.add(`解码到 ${d.width}×${d.height}：解 ${d.decodeMs} ms，取像素 ${d.readMs} ms，${d.note}`);
      } catch (e) {
        log.add(`解码失败：${errText(e as Object)}，改用假图`);
        d = fakeImage(lm.width, lm.height);
      }
    } else {
      d = fakeImage(lm.width, lm.height);
    }
    const t0 = Date.now();
    const tensor = toTensor(d, lm.nchw);
    log.add(`像素转模型输入（${lm.nchw ? 'NCHW' : 'NHWC'}）：${Date.now() - t0} ms`);
    if (tensor.length !== lm.elementNum) {
      log.add(`${m.name}：输入元素数对不上（模型 ${lm.elementNum}，我给 ${tensor.length}），跳过`);
      return;
    }
    const first = await runOnce(log, lm, tensor, threads === 1 ? `${tag}_${jpeg !== undefined ? 'cam' : 'fake'}` : '');
    log.add(`${m.name} ${threads} 线程 第 1 次 ${first.ms} ms\n${first.summary}`);
    if (first.ms < 0) {
      return;
    }
    let total = 0;
    let worst = 0;
    const rounds = 10;
    for (let i = 0; i < rounds; i++) {
      const r = await runOnce(log, lm, tensor, '');
      total += r.ms;
      if (r.ms > worst) {
        worst = r.ms;
      }
    }
    log.add(`${m.name} ${threads} 线程：再跑 ${rounds} 次，平均 ${(total / rounds).toFixed(1)} ms，最慢 ${worst} ms`);
  }
  const nn = await loadModel(log, m, 'nnrt', 0);
  if (nn !== undefined && nn.width > 0) {
    const tensor = toTensor(fakeImage(nn.width, nn.height), nn.nchw);
    const a = await runOnce(log, nn, tensor, '');
    let total = 0;
    for (let i = 0; i < 10; i++) {
      const r = await runOnce(log, nn, tensor, '');
      total += r.ms;
    }
    log.add(`${m.name} 硬件加速（nnrt）：第 1 次 ${a.ms} ms，再跑 10 次平均 ${(total / 10).toFixed(1)} ms\n${a.summary}`);
  }
}
