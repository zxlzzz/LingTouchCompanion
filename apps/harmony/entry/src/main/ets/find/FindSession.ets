import nativeEntry from 'libentry.so';
import { NativeEntry, CameraState } from '../../cpp/types/libentry/index';
import { common } from '@kit.AbilityKit';
import { fileIo as fs } from '@kit.CoreFileKit';
import { image } from '@kit.ImageKit';
import { util } from '@kit.ArkTS';

const core: NativeEntry = nativeEntry as NativeEntry;
const resources: string[] = ['find_models.tsv', 'coco.labels.tsv', 'world-s.labels.tsv',
  'world-m.labels.tsv', 'coco.ms', 'world14.ms', 'world14m.ms'];

async function deployModels(ctx: common.UIAbilityContext, ocr: boolean = false): Promise<string> {
  const directory = ctx.filesDir + (ocr ? '/ocr-shared-v1' : '/find-models-v1');
  if (!fs.accessSync(directory)) fs.mkdirSync(directory);
  for (const name of ocr ? ['det.ms', 'fixed.ms'] : resources) {
    const raw = await ctx.resourceManager.getRawFileContent('models/' + name);
    const path = directory + '/' + name;
    if (fs.accessSync(path) && fs.statSync(path).size === raw.byteLength) continue;
    const temporary = path + '.part';
    const file = fs.openSync(temporary, fs.OpenMode.CREATE | fs.OpenMode.READ_WRITE | fs.OpenMode.TRUNC);
    try {
      let offset = 0;
      while (offset < raw.byteLength) {
        const count = Math.min(65536, raw.byteLength - offset);
        const chunk = raw.buffer.slice(raw.byteOffset + offset, raw.byteOffset + offset + count);
        const written: number = await fs.write(file.fd, chunk);
        if (written <= 0 || written > count) throw new Error('寻物模型写入不完整');
        offset += written;
      }
    } finally {
      fs.closeSync(file);
    }
    fs.renameSync(temporary, path);
  }
  if (ocr) {
    const raw = await ctx.resourceManager.getRawFileContent('models/ctc.json');
    const dictionary = JSON.parse(util.TextDecoder.create('utf-8').decodeWithStream(raw)) as string[];
    if (dictionary.length !== 6906) throw new Error('字典长度错误');
    dictionary[0] = '';
    writeText(directory + '/ctc.txt', dictionary.join('\n') + '\n');
    writeText(directory + '/ocr_models.tsv', 'det.ms fixed.ms ctc.txt\n');
  }
  return directory;
}

function writeText(path: string, value: string): void {
  const file = fs.openSync(path, fs.OpenMode.CREATE | fs.OpenMode.READ_WRITE | fs.OpenMode.TRUNC);
  try { fs.writeSync(file.fd, value); } finally { fs.closeSync(file); }
}

export class FindSession {
  private target: string = '';
  private epoch: number = -1;
  private generation: number = 0;
  private busy: boolean = false;
  private near: boolean = false;
  private directory: string = '';
  private ocrDirectory: string = '';
  private notify: (s: string) => void;
  private clearDots: () => void;

  constructor(notify: (s: string) => void, clearDots: () => void) {
    this.notify = notify;
    this.clearDots = clearDots;
  }

  stop(): void {
    if (!this.target) return;
    this.generation++;
    this.target = '';
    core.findReset();
    if (this.near) this.clearDots();
    this.near = false;
  }

  running(): boolean { return this.busy; }

  async readPanel(ctx: common.UIAbilityContext, frame: ArrayBuffer): Promise<string> {
    if (!this.ocrDirectory) this.ocrDirectory = await deployModels(ctx, true);
    const source = image.createImageSource(frame);
    try {
      const map = await source.createPixelMap({ desiredPixelFormat: image.PixelMapFormat.RGBA_8888 });
      try {
        const info = await map.getImageInfo();
        const width = info.size.width;
        const height = info.size.height;
        const pixels = new ArrayBuffer(width * height * 4);
        await map.readPixelsToBuffer(pixels);
        const text = await core.readText(pixels, width, height, this.ocrDirectory);
        return text || '未识别到文字';
      } finally { await map.release(); }
    } finally { await source.release(); }
  }

  async single(ctx: common.UIAbilityContext, frame: ArrayBuffer, frameId: number, query: string): Promise<string> {
    if (!core.trialPin(frameId, frame)) return '寻物失败：彩色帧已更新，请重试';
    if (!this.directory) this.directory = await deployModels(ctx);
    const target = query === '水杯' ? '杯子' : query === '水瓶' ? '瓶子' :
      query === '电脑' ? '笔记本电脑' : query;
    const source = image.createImageSource(frame);
    try {
      const map = await source.createPixelMap({ desiredPixelFormat: image.PixelMapFormat.RGBA_8888 });
      try {
        const info = await map.getImageInfo();
        const width = info.size.width;
        const height = info.size.height;
        const pixels = new ArrayBuffer(width * height * 4);
        await map.readPixelsToBuffer(pixels);
        return await core.findSingle(pixels, width, height, this.directory, target);
      } finally { await map.release(); }
    } finally { await source.release(); }
  }

  poll(ctx: common.UIAbilityContext, target: string, camera: CameraState): void {
    if (target !== this.target || this.epoch !== camera.previewEpoch) this.stop();
    if (!target) return;
    if (!camera.receiving || camera.lastFrameAgeMs < 0 || camera.lastFrameAgeMs > 900) {
      this.stop();
      this.notify('等待 CS30 深度和彩色流');
      return;
    }
    if (this.busy) return;
    this.target = target;
    this.epoch = camera.previewEpoch;
    const frame: ArrayBuffer | undefined = core.findTake();
    if (!frame) return;
    this.busy = true;
    this.step(ctx, frame, this.generation).catch((error: Error) => {
      this.notify('连续寻物异常：' + error.message);
    });
  }

  private async step(ctx: common.UIAbilityContext, frame: ArrayBuffer, generation: number): Promise<void> {
    try {
      if (!this.directory) this.directory = await deployModels(ctx);
      if (generation !== this.generation) return;
      const source = image.createImageSource(frame);
      try {
        const map = await source.createPixelMap({ desiredPixelFormat: image.PixelMapFormat.RGBA_8888 });
        try {
          const info = await map.getImageInfo();
          const width = info.size.width;
          const height = info.size.height;
          const pixels = new ArrayBuffer(width * height * 4);
          await map.readPixelsToBuffer(pixels);
          if (generation !== this.generation) return;
          const result: string = await core.findProcess(pixels, width, height, this.directory);
          if (generation !== this.generation) return;
          const near = result.includes('近距点位');
          if (this.near && !near) this.clearDots();
          this.near = near;
          this.notify(result);
        } finally {
          await map.release();
        }
      } finally {
        await source.release();
      }
    } catch (error) {
      if (generation === this.generation) {
        this.stop();
        core.submitText('不找了');
        this.notify('连续寻物停止：' + String(error));
      }
    } finally {
      this.busy = false;
    }
  }
}
