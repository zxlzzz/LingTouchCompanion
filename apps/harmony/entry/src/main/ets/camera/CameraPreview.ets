import { image } from '@kit.ImageKit';
import { CameraDepthDiagnostics, CameraPreviewFrame, CameraState } from '../../cpp/types/libentry/index';

export interface PreviewSource {
  cameraStatus(): CameraState;
  cameraPreview(afterFrame: number, channels: number): Promise<CameraPreviewFrame | undefined>;
}

export interface DepthPixelSummary {
  pixels: number;
  nonBlackPixels: number;
  minGray: number;
  maxGray: number;
  grayHash: number;
  opaquePixels: number;
  grayscalePixels: number;
}

// Ignore row padding, and inspect real PixelMap bytes rather than assuming that
// createPixelMap/onComplete success proves that the expected pixels survived.
export function inspectDepthPixels(buffer: ArrayBuffer, width: number, height: number,
  rowBytes: number): DepthPixelSummary {
  if (![width, height, rowBytes].every((n: number) => Number.isSafeInteger(n) && n > 0) ||
    width * height > 640 * 480 || rowBytes < width * 4 ||
    buffer.byteLength < rowBytes * (height - 1) + width * 4) throw new Error('深度像素缓冲尺寸异常');
  const bytes = new Uint8Array(buffer);
  const result: DepthPixelSummary = { pixels: width * height, nonBlackPixels: 0,
    minGray: 255, maxGray: 0, grayHash: 2166136261, opaquePixels: 0, grayscalePixels: 0 };
  for (let y = 0; y < height; y++) for (let x = 0; x < width; x++) {
    const at = y * rowBytes + x * 4;
    const gray = bytes[at];
    if (gray !== 0) result.nonBlackPixels++;
    if (bytes[at + 3] === 255) result.opaquePixels++;
    if (bytes[at + 1] === gray && bytes[at + 2] === gray) result.grayscalePixels++;
    result.minGray = Math.min(result.minGray, gray); result.maxGray = Math.max(result.maxGray, gray);
    result.grayHash = Math.imul(result.grayHash ^ gray, 16777619) >>> 0;
  }
  return result;
}

export class PreviewImages {
  frameId: number;
  color: image.PixelMap | undefined;
  depth: image.PixelMap | undefined;
  colorToken: number = 0;
  depthToken: number = 0;

  constructor(frameId: number, color: image.PixelMap | undefined, depth: image.PixelMap | undefined) {
    this.frameId = frameId;
    this.color = color;
    this.depth = depth;
  }
}

class PreviewLane {
  map: image.PixelMap | undefined = undefined;
  retired: image.PixelMap | undefined = undefined;
  frameId: number = 0;
  token: number = 0;
  retiredToken: number = 0;
  presenting: boolean = false;
  presented: number = 0;
  presentedFrameId: number = 0;
  displayWaitMs: number = 0;
  captureAgeMs: number = -1;
  sampledAt: number = 0;
  displayedAgeMs: number = -1;
  afterFrame: number = 0;
  busy: boolean = false;
  startedAt: number = 0;
  waitingAt: number = 0;
  releasing: number = 0;
  timedOut: boolean = false;
  timeouts: number = 0;
  renderResets: number = 0;
  renderErrors: number = 0;
  recoveries: number = 0;
  lastMs: number = 0;
  operation: string = '';
  error: string = '';
}

const WAIT_LIMIT_MS = 2000;

class PreviewResource {
  map: image.PixelMap;
  lane: PreviewLane;
  bound: boolean = false;
  retired: boolean = false;
  constructor(map: image.PixelMap, lane: PreviewLane) { this.map = map; this.lane = lane; }
}

// One active lane and at most one quarantined SDK job per channel. A timeout
// never pretends to cancel the old job; late results are released, not shown.
// Color decoding and source cleanup cannot hold up depth presentation.
export class CameraPreview {
  private active: boolean = false;
  private generation: number = 0;
  private trialJpeg: ArrayBuffer | undefined = undefined;
  trialFrameId: number = 0;
  private trialTime: number = 0;
  trialSnapshot(): ArrayBuffer | undefined {
    return this.active && Date.now()-this.trialTime<1500 ? this.trialJpeg : undefined;
  }
  trialGeneration(): number { return this.generation; }
  private epoch: number = -1;
  private receiving: boolean = false;
  private color: PreviewLane = new PreviewLane();
  private depth: PreviewLane = new PreviewLane();
  private oldColor: PreviewLane | undefined = undefined;
  private oldDepth: PreviewLane | undefined = undefined;
  private onChange: (images: PreviewImages | undefined, message: string) => void;
  private source: PreviewSource;
  private nextToken: number = 0;
  private resources: Map<number, PreviewResource> = new Map();
  private requesting: boolean = false;
  private requestMs: number = 0;
  private nativePreviewMs: number = -1;
  private workerTransitMs: number = -1;
  private depthDataText: string = '';
  private depthPixelCheck: string = '尚未检查';

  constructor(onChange: (images: PreviewImages | undefined, message: string) => void, source: PreviewSource) {
    this.onChange = onChange;
    this.source = source;
  }

  start(): void { this.active = true; }

  stop(): void {
    this.active = false;
    this.clear('预览已暂停');
  }

  private release(map: image.PixelMap | undefined, lane: PreviewLane): void {
    if (map === undefined) return;
    lane.releasing++;
    try {
      map.release().catch(() => {}).finally(() => { lane.releasing--; });
    } catch (_) { lane.releasing--; }
  }

  attached(token: number): void {
    const resource = this.resources.get(token);
    if (resource !== undefined) resource.bound = true;
  }
  detached(token: number): void {
    const resource = this.resources.get(token);
    if (resource === undefined) return;
    resource.bound = false;
    if (resource.retired) this.free(token);
  }
  colorDisplayed(token: number): void { if (token === this.color.token) this.displayed(this.color); }
  depthDisplayed(token: number): void { if (token === this.depth.token) this.displayed(this.depth); }
  colorRejected(token: number, message: string): void { this.rejected(this.color, token, message); }
  depthRejected(token: number, message: string): void { this.rejected(this.depth, token, message); }

  private rejected(lane: PreviewLane, token: number, message: string): void {
    if (token !== lane.token || !lane.presenting) return;
    // PreviewSurface has committed an empty back source. The successful front
    // map remains bound, so restore its ownership instead of blanking the UI.
    this.free(token);
    lane.map = lane.retired; lane.token = lane.retiredToken; lane.frameId = lane.presentedFrameId;
    lane.retired = undefined; lane.retiredToken = 0; lane.presenting = false; lane.waitingAt = 0;
    lane.renderErrors++; lane.error = '图像控件加载失败：' + message;
    this.emit();
  }

  private free(token: number): void {
    const resource = this.resources.get(token);
    if (resource === undefined) return;
    this.resources.delete(token);
    this.release(resource.map, resource.lane);
  }
  private retire(token: number): void {
    const resource = this.resources.get(token);
    if (resource !== undefined) resource.retired = true;
  }
  private collectUnbound(): void {
    this.resources.forEach((resource: PreviewResource, token: number) => {
      if (resource.retired && !resource.bound) this.free(token);
    });
  }

  private displayed(lane: PreviewLane): void {
    const waitingAt = lane.waitingAt;
    // A completion can only acknowledge its own current token. A stale Image
    // callback must never release a newer session's retained source.
    this.free(lane.retiredToken);
    lane.retired = undefined;
    lane.retiredToken = 0;
    lane.waitingAt = 0;
    if (lane.presenting) {
      lane.presented++;
      lane.presentedFrameId = lane.frameId;
      lane.displayWaitMs = Math.max(0, Date.now() - waitingAt);
      lane.displayedAgeMs = lane.captureAgeMs < 0 ? -1 : lane.captureAgeMs + Date.now() - lane.sampledAt;
    }
    lane.presenting = false;
  }

  private clearLane(lane: PreviewLane): void {
    this.retire(lane.token); this.retire(lane.retiredToken);
    lane.map = undefined;
    lane.retired = undefined;
    lane.token = 0; lane.retiredToken = 0; lane.waitingAt = 0;
    lane.presenting = false;
    lane.frameId = 0;
    lane.presentedFrameId = 0;
    lane.displayedAgeMs = -1; lane.captureAgeMs = -1; lane.displayWaitMs = 0;
    lane.afterFrame = 0;
    lane.error = '';
    // Keep busy set until the actual SDK job finishes, even across sessions.
  }

  private clear(message: string): void {
    this.generation++;
    this.trialJpeg = undefined;
    this.nativePreviewMs = -1; this.workerTransitMs = -1;
    this.depthDataText = ''; this.depthPixelCheck = '尚未检查';
    this.clearLane(this.color);
    this.clearLane(this.depth);
    this.onChange(undefined, message);
    this.collectUnbound();
  }

  private emit(): void {
    const errors: string[] = [];
    if (this.color.error !== '') errors.push(this.color.error);
    if (this.depth.error !== '') errors.push(this.depth.error);
    const images = new PreviewImages(Math.max(this.color.frameId, this.depth.frameId), this.color.map, this.depth.map);
    images.colorToken = this.color.token; images.depthToken = this.depth.token;
    this.onChange(images, errors.length > 0 ? errors.join('；') : '相机实时画面');
    this.collectUnbound();
  }

  private available(lane: PreviewLane, name: string, now: number): boolean {
    if (lane.busy) {
      if (!lane.timedOut && now - lane.startedAt >= WAIT_LIMIT_MS) {
        lane.timedOut = true;
        lane.timeouts++;
        lane.error = `${name}${lane.operation}超时，已限制该路任务`;
        this.emit();
      }
      return false;
    }
    if (lane.releasing >= 2) {
      lane.error = `${name}图像资源释放较慢，已限制该路任务`;
      this.emit();
      return false;
    }
    if (lane.presenting) {
      if (now - lane.waitingAt < WAIT_LIMIT_MS) return false;
      // An idle-frame acknowledgement is not cancellation. Keep the front
      // image and both leases until the actual UI commit; never blink/reset.
      if (lane.renderResets === 0 || lane.error === '') {
        lane.renderResets++;
        lane.error = `${name}显示提交等待较长，保留上一张画面并限制新任务`;
        this.emit();
      }
      return false;
    }
    return true;
  }

  private recoverLane(lane: PreviewLane, old: PreviewLane | undefined, name: string,
    now: number): PreviewLane {
    const stuckJob = lane.busy && now - lane.startedAt >= WAIT_LIMIT_MS;
    const stuckRelease = lane.releasing >= 2 && now - lane.startedAt >= WAIT_LIMIT_MS;
    if ((!stuckJob && !stuckRelease) || (old !== undefined && (old.busy || old.releasing > 0))) return lane;
    // Keep ownership of the outstanding task in the quarantine slot. There is
    // no third replacement while it remains outstanding, including reconnects.
    lane.timedOut = true;
    const next = new PreviewLane();
    // Source cleanup can stall after publishing a good image. Transfer its
    // visible ownership to the replacement lane instead of clearing the UI.
    next.map = lane.map; next.token = lane.token; next.frameId = lane.frameId;
    next.retired = lane.retired; next.retiredToken = lane.retiredToken;
    next.presenting = lane.presenting; next.waitingAt = lane.waitingAt;
    next.afterFrame = lane.afterFrame; next.presented = lane.presented;
    next.presentedFrameId = lane.presentedFrameId;
    next.captureAgeMs = lane.captureAgeMs; next.sampledAt = lane.sampledAt;
    next.displayedAgeMs = lane.displayedAgeMs;
    for (const token of [lane.token, lane.retiredToken]) {
      const resource = this.resources.get(token);
      if (resource !== undefined) resource.lane = next;
    }
    lane.map = undefined; lane.retired = undefined; lane.token = 0; lane.retiredToken = 0;
    lane.presenting = false;
    next.timeouts = lane.timeouts + 1;
    next.recoveries = lane.recoveries + 1;
    next.renderResets = lane.renderResets;
    next.renderErrors = lane.renderErrors;
    next.error = `${name}预览等待超时，已隔离旧任务并重建该路预览`;
    return next;
  }

  private recover(now: number): void {
    if (this.oldColor !== undefined && !this.oldColor.busy && this.oldColor.releasing === 0) this.oldColor = undefined;
    if (this.oldDepth !== undefined && !this.oldDepth.busy && this.oldDepth.releasing === 0) this.oldDepth = undefined;
    const color = this.recoverLane(this.color, this.oldColor, '彩色', now);
    const depth = this.recoverLane(this.depth, this.oldDepth, '深度', now);
    const changed = color !== this.color || depth !== this.depth;
    if (color !== this.color) { this.oldColor = this.color; this.color = color; }
    if (depth !== this.depth) { this.oldDepth = this.depth; this.depth = depth; }
    if (changed) this.emit();
  }

  private valid(generation: number, epoch: number): boolean {
    if (!this.active || generation !== this.generation) return false;
    const state = this.source.cameraStatus();
    return state.receiving && state.previewEpoch === epoch;
  }

  private publish(lane: PreviewLane, map: image.PixelMap, frame: CameraPreviewFrame, generation: number): void {
    if (lane.timedOut || (lane !== this.color && lane !== this.depth) || !this.valid(generation, frame.epoch)) {
      this.release(map, lane);
      return;
    }
    lane.retired = lane.map;
    lane.retiredToken = lane.token;
    // Normal replacement remains alive until completion/detachment too.
    // It is collected by displayed(), rather than by emit().
    lane.map = map;
    lane.token = ++this.nextToken;
    this.resources.set(lane.token, new PreviewResource(map, lane));
    lane.frameId = frame.frameId;
    lane.waitingAt = Date.now(); lane.presenting = true;
    lane.error = '';
    this.emit();
  }

  private begin(lane: PreviewLane, frame: CameraPreviewFrame): void {
    lane.busy = true;
    lane.timedOut = false;
    lane.startedAt = Date.now();
    lane.afterFrame = frame.frameId;
    lane.sampledAt = Date.now();
    lane.captureAgeMs = frame.captureAgeMs === undefined ? -1 : frame.captureAgeMs;
    if (lane.captureAgeMs >= 0 && frame.workerSentAtMs !== undefined)
      lane.captureAgeMs += Math.max(0, Date.now() - frame.workerSentAtMs);
  }

  private async decodeColor(frame: CameraPreviewFrame, generation: number): Promise<void> {
    const lane = this.color;
    this.begin(lane, frame);
    lane.operation = '解码';
    let source: image.ImageSource | undefined = undefined;
    try {
      if (frame.colorJpeg.byteLength === 0) throw new Error('当前帧没有彩色图像');
      source = image.createImageSource(frame.colorJpeg);
      const map = await source.createPixelMap({ desiredSize: { width: 480, height: 270 } });
      if (this.valid(generation, frame.epoch)) {
        this.trialJpeg = frame.colorJpeg;
        this.trialFrameId = frame.frameId;
        this.trialTime = Date.now();
      }
      this.publish(lane, map, frame, generation);
    } catch (e) {
      if (this.valid(generation, frame.epoch)) {
        lane.error = `彩色预览解码失败：${JSON.stringify(e)}`;
        this.emit();
      }
    } finally {
      // Source cleanup stays part of this one bounded job, but happens after
      // presentation and independently of depth processing.
      lane.operation = '资源释放';
      if (source !== undefined) {
        try { await source.release(); } catch (_) {}
      }
      lane.lastMs = Date.now() - lane.startedAt;
      lane.busy = false;
    }
  }

  private async checkDepthPixels(lane: PreviewLane, map: image.PixelMap, frame: CameraPreviewFrame,
    generation: number): Promise<void> {
    const stats: CameraDepthDiagnostics | undefined = frame.depthDiagnostics;
    if (stats === undefined) return;
    if (lane !== this.depth || lane.timedOut || !this.valid(generation, frame.epoch)) return;
    this.depthDataText = `深度样本帧 ${frame.frameId}：采集深度 ${stats.minNonZeroMm}～${stats.maxMm} mm，` +
      `零值 ${(100 * stats.zeroPixels / Math.max(1, stats.pixels)).toFixed(1)}%，` +
      `显示范围内 ${(100 * stats.inPreviewPixels / Math.max(1, stats.pixels)).toFixed(1)}%`;
    this.depthPixelCheck = '检查中';
    try {
      const source = inspectDepthPixels(frame.depthRgba, frame.depthWidth, frame.depthHeight, frame.depthWidth * 4);
      const sourceMatches = source.pixels === stats.previewPixels && source.grayHash === stats.previewGrayHash &&
        source.nonBlackPixels === stats.previewNonBlackPixels && source.opaquePixels === source.pixels &&
        source.grayscalePixels === source.pixels;
      const info = await map.getImageInfo();
      if (lane !== this.depth || lane.timedOut || !this.valid(generation, frame.epoch)) return;
      if (info.size.width !== frame.depthWidth || info.size.height !== frame.depthHeight ||
        info.pixelFormat !== image.PixelMapFormat.RGBA_8888) throw new Error('深度 PixelMap 尺寸或像素格式不符');
      const rowBytes = map.getBytesNumberPerRow(), byteCount = map.getPixelBytesNumber();
      if (!Number.isSafeInteger(byteCount) || byteCount <= 0 || byteCount > 16 * 1024 * 1024)
        throw new Error('深度 PixelMap 字节数异常');
      const pixels = new ArrayBuffer(byteCount);
      await map.readPixelsToBuffer(pixels);
      if (lane !== this.depth || lane.timedOut || !this.valid(generation, frame.epoch)) return;
      const actual = inspectDepthPixels(pixels, frame.depthWidth, frame.depthHeight, rowBytes);
      const matches = sourceMatches && actual.pixels === stats.previewPixels && actual.nonBlackPixels === stats.previewNonBlackPixels &&
        actual.minGray === stats.previewMinGray && actual.maxGray === stats.previewMaxGray &&
        actual.grayHash === stats.previewGrayHash && actual.opaquePixels === actual.pixels &&
        actual.grayscalePixels === actual.pixels;
      this.depthPixelCheck = matches ? '像素一致' : (sourceMatches ? '像素不一致' : '传入缓冲不一致');
      console.info('[LTCameraDepthPixelMap] ' + JSON.stringify({ epoch: frame.epoch, frameId: frame.frameId,
        matches: matches, sourceMatchesNative: sourceMatches, native: stats, source: source, pixelMap: actual }));
    } catch (e) {
      if (lane !== this.depth || lane.timedOut || !this.valid(generation, frame.epoch)) return;
      this.depthPixelCheck = '像素检查失败';
      console.warn('[LTCameraDepthPixelMap] ' + JSON.stringify({ epoch: frame.epoch, frameId: frame.frameId,
        error: (e as Error).message }));
    }
  }

  private async decodeDepth(frame: CameraPreviewFrame, generation: number): Promise<void> {
    const lane = this.depth;
    this.begin(lane, frame);
    lane.operation = '生成';
    try {
      const map = await image.createPixelMap(frame.depthRgba, {
        size: { width: frame.depthWidth, height: frame.depthHeight },
        srcPixelFormat: image.PixelMapFormat.RGBA_8888,
        pixelFormat: image.PixelMapFormat.RGBA_8888,
        editable: false,
        alphaType: image.AlphaType.OPAQUE
      });
      await this.checkDepthPixels(lane, map, frame, generation);
      this.publish(lane, map, frame, generation);
    } catch (e) {
      if (this.valid(generation, frame.epoch)) {
        lane.error = `深度预览生成失败：${JSON.stringify(e)}`;
        this.emit();
      }
    } finally {
      lane.lastMs = Date.now() - lane.startedAt;
      lane.busy = false;
    }
  }

  diagnostics(): string {
    return `预览帧：彩色 ${this.color.frameId}，深度 ${this.depth.frameId}；` +
      `生成耗时 ${this.color.lastMs}/${this.depth.lastMs} ms；` +
      `等待超时 ${this.color.timeouts}/${this.depth.timeouts}，显示等待 ${this.color.renderResets}/${this.depth.renderResets}；` +
      `图像控件失败 ${this.color.renderErrors}/${this.depth.renderErrors}；` +
      `预览重建 ${this.color.recoveries}/${this.depth.recoveries}，隔离任务 ${this.oldColor !== undefined ? 1 : 0}/${this.oldDepth !== undefined ? 1 : 0}；` +
      `待释放图像 ${this.color.releasing}/${this.depth.releasing}；请求耗时 ${this.requestMs} ms；` +
      `完整帧到UI提交估计 ${this.color.displayedAgeMs.toFixed(0)}/${this.depth.displayedAgeMs.toFixed(0)} ms` +
      (this.depthDataText === '' ? '' : `；${this.depthDataText}；${this.depthPixelCheck}`);
  }

  metrics(): string {
    return JSON.stringify({ epoch: this.epoch, active: this.active,
      colorFrame: this.color.frameId, depthFrame: this.depth.frameId,
      colorPresentedFrame: this.color.presentedFrameId, depthPresentedFrame: this.depth.presentedFrameId,
      colorPresented: this.color.presented, depthPresented: this.depth.presented,
      requestMs: this.requestMs, nativePreviewMs: this.nativePreviewMs, workerTransitMs: this.workerTransitMs,
      colorDecodeMs: this.color.lastMs, depthCreateMs: this.depth.lastMs,
      colorUiAgeMs: this.color.displayedAgeMs, depthUiAgeMs: this.depth.displayedAgeMs,
      colorCommitWaitMs: this.color.displayWaitMs, depthCommitWaitMs: this.depth.displayWaitMs,
      colorWaiting: this.color.presenting, depthWaiting: this.depth.presenting, resources: this.resources.size,
      colorReleasePending: this.color.releasing, depthReleasePending: this.depth.releasing,
      colorImageErrors: this.color.renderErrors, depthImageErrors: this.depth.renderErrors,
      colorSdkBusy: this.color.busy, depthSdkBusy: this.depth.busy,
      colorQuarantined: this.oldColor !== undefined, depthQuarantined: this.oldDepth !== undefined,
      depthPixelCheck: this.depthPixelCheck });
  }

  progress(): string {
    return `彩色帧 ${this.color.presentedFrameId}，深度帧 ${this.depth.presentedFrameId}`;
  }

  async update(): Promise<void> {
    if (!this.active) return;
    const state = this.source.cameraStatus();
    if (state.previewEpoch !== this.epoch) {
      this.epoch = state.previewEpoch;
      this.clear('等待当前连接的画面');
    }
    if (!state.receiving) {
      if (this.receiving) this.clear('尚无相机画面');
      this.receiving = false;
      return;
    }
    this.receiving = true;
    const now = Date.now();
    this.recover(now);
    const color = this.available(this.color, '彩色', now);
    const depth = this.available(this.depth, '深度', now);
    const channels = (color ? 1 : 0) + (depth ? 2 : 0);
    if (channels === 0) return;
    const after = Math.min(color ? this.color.afterFrame : Number.MAX_SAFE_INTEGER,
      depth ? this.depth.afterFrame : Number.MAX_SAFE_INTEGER);
    const generation = this.generation;
    if (this.requesting) return;
    this.requesting = true;
    let frame: CameraPreviewFrame | undefined = undefined;
    const requestedAt = Date.now();
    try { frame = await this.source.cameraPreview(after, channels); }
    finally { this.requesting = false; this.requestMs = Date.now() - requestedAt; }
    if (frame === undefined || !this.valid(generation, frame.epoch)) return;
    this.nativePreviewMs = frame.nativePreviewMs === undefined ? -1 : frame.nativePreviewMs;
    this.workerTransitMs = frame.workerSentAtMs === undefined ? -1 : Math.max(0, Date.now() - frame.workerSentAtMs);
    // The controller tick must finish even when an ImageKit task does not.
    if (color && frame.frameId > this.color.afterFrame) this.decodeColor(frame, generation).catch(() => {});
    if (depth && frame.frameId > this.depth.afterFrame) this.decodeDepth(frame, generation).catch(() => {});
  }
}
