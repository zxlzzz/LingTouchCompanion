import { common } from '@kit.AbilityKit';
import { util } from '@kit.ArkTS';
import { audio } from '@kit.AudioKit';
import { fileIo as fs } from '@kit.CoreFileKit';
import { cryptoFramework } from '@kit.CryptoArchitectureKit';
import { BusinessError } from '@kit.BasicServicesKit';
import nativeEntry from 'libentry.so';
import { NativeEntry, InteractionState, VoiceTaskResult } from '../../cpp/types/libentry/index';

const core: NativeEntry = nativeEntry as NativeEntry;

interface ModelFile { path: string; bytes: number; sha256: string; }
interface ModelManifest { files: ModelFile[]; sherpa_version: string; }

// One awaited recognition task at a time; TTS keeps only the latest pending sentence.
export class VoiceController {
  status: string = '语音准备中';
  private context: () => common.UIAbilityContext;
  private capturer: audio.AudioCapturer | undefined = undefined;
  private renderer: audio.AudioRenderer | undefined = undefined;
  private recording: boolean = false;
  private capturing: boolean = false;
  private loading: boolean = false;
  private synthesizing: boolean = false;
  private suspended: boolean = false;
  private epoch: number = 0;
  private playbackEpoch: number = 0;
  private lastAnnouncement: number = 0;
  private pendingSpeech: string = '';
  private ready: boolean = false;
  private wakeEnabled: boolean = true;
  private authorized: boolean = false;
  private wakeFailed: boolean = false;
  private captureForWake: boolean = false;
  private manualRequested: boolean = false;
  private captureTask: Promise<void> | undefined = undefined;

  constructor(context: () => common.UIAbilityContext) { this.context = context; }

  private errorText(error: Error): string {
    // Harmony BusinessError also carries a numeric code; retain the failing cause.
    const code = (error as BusinessError).code;
    return error.message + (code === undefined ? '' : '（错误码' + code + '）');
  }

  private ensureDirectory(path: string): void {
    if (fs.accessSync(path)) {
      if (!fs.statSync(path).isDirectory()) throw new Error('语音目录被同名文件占用');
      return;
    }
    fs.mkdirSync(path, true);
  }

  private async hashFile(path: string): Promise<string> {
    const md = cryptoFramework.createMd('SHA256');
    const file = fs.openSync(path, fs.OpenMode.READ_ONLY);
    try {
      const size = fs.statSync(path).size;
      let offset = 0;
      while (offset < size) {
        const buffer = new ArrayBuffer(Math.min(65536, size - offset));
        // The SDK offset is relative to the current file pointer; read sequentially.
        const n = fs.readSync(file.fd, buffer, { length: buffer.byteLength });
        if (n <= 0) throw new Error('读取模型文件失败');
        await md.update({ data: new Uint8Array(buffer.slice(0, n)) });
        offset += n;
      }
    } finally { fs.closeSync(file); }
    const result = await md.digest();
    let hex = '';
    for (let i = 0; i < result.data.length; i++) hex += result.data[i].toString(16).padStart(2, '0');
    return hex;
  }

  private async installModels(): Promise<string> {
    const ctx = this.context();
    const manifestBytes = await ctx.resourceManager.getRawFileContent('voice/manifest.json');
    const manifestText = new util.TextDecoder('utf-8').decodeToString(manifestBytes);
    const manifest = JSON.parse(manifestText) as ModelManifest;
    if (manifest.sherpa_version !== '2.0.3') throw new Error('语音资源版本不匹配');
    const root = ctx.filesDir + '/voice';
    this.ensureDirectory(root);
    for (const entry of manifest.files) {
      if (!/^[A-Za-z0-9_./-]+$/.test(entry.path) || entry.path.indexOf('..') >= 0 || entry.path.startsWith('/'))
        throw new Error('模型资源路径无效');
      const target = root + '/' + entry.path;
      if (fs.accessSync(target) && fs.statSync(target).size === entry.bytes && await this.hashFile(target) === entry.sha256) continue;
      this.ensureDirectory(target.substring(0, target.lastIndexOf('/')));
      const bytes = await ctx.resourceManager.getRawFileContent('voice/' + entry.path);
      if (bytes.byteLength !== entry.bytes) throw new Error('模型资源大小不符：' + entry.path);
      const file = fs.openSync(target + '.part', fs.OpenMode.CREATE | fs.OpenMode.READ_WRITE | fs.OpenMode.TRUNC);
      try {
        let written = 0;
        while (written < bytes.byteLength) {
          const chunk = bytes.buffer.slice(bytes.byteOffset + written, bytes.byteOffset + Math.min(written + 65536, bytes.byteLength));
          const count = await fs.write(file.fd, chunk);
          if (count <= 0 || count > chunk.byteLength) throw new Error('模型文件写入不完整');
          written += count;
        }
      } finally { fs.closeSync(file); }
      if (await this.hashFile(target + '.part') !== entry.sha256) throw new Error('模型文件校验失败');
      fs.renameSync(target + '.part', target);
    }
    return root;
  }

  private async ensureReady(): Promise<boolean> {
    if (this.ready) return true;
    const state = JSON.parse(core.interactionState()) as InteractionState;
    if (state.speechReady) { this.ready = true; return true; }
    this.loading = true; this.status = '首次使用正在准备离线语音，请稍候';
    try {
      const root = await this.installModels();
      const result: VoiceTaskResult = await core.voiceTask('load', root, new ArrayBuffer(0));
      if (result.error !== '') throw new Error(result.error);
      this.ready = true;
      return true;
    } catch (e) {
      this.status = '离线语音准备失败：' + this.errorText(e as Error) + '；点击开始说话重试';
      console.error('[LTVoice] prepare: ' + this.status);
      return false;
    }
    finally { this.loading = false; }
  }

  setMicrophoneAuthorized(granted: boolean): void {
    this.authorized = granted;
    if (!granted) { this.stopListening(true); this.status = '需要麦克风权限才能使用语音，可继续使用文字指令'; }
    this.pump();
  }

  setWakeEnabled(enabled: boolean): void {
    this.wakeEnabled = enabled; this.wakeFailed = false;
    if (!enabled && this.captureForWake) this.stopListening(true);
    if (!enabled && !this.capturing) this.status = '语音唤醒已关闭，点击开始说话可直接下指令';
    this.pump();
  }

  startListening(): void {
    if (this.suspended || (this.capturing && !this.captureForWake)) return;
    this.manualRequested = true; this.wakeFailed = false;
    if (this.capturing && this.captureForWake) this.stopListening(true);
    this.stopPlayback().catch((e: Error) => { console.warn(e.message); });
    this.pump();
  }

  private pump(): void {
    if (this.suspended || this.capturing || this.loading || this.synthesizing) return;
    if (this.manualRequested && this.authorized) {
      this.manualRequested = false;
      this.captureTask = this.capture(false); return;
    }
    if (this.pendingSpeech !== '' && this.ready) {
      const text = this.pendingSpeech; this.pendingSpeech = '';
      this.play(text).catch((e: Error) => { this.status = '播报失败：' + this.errorText(e); });
      return;
    }
    if (this.wakeEnabled && this.authorized && !this.wakeFailed) this.captureTask = this.capture(true);
  }

  private async capture(waitForWake: boolean): Promise<void> {
    this.recording = true; this.capturing = true;
    this.captureForWake = waitForWake;
    const epoch = ++this.epoch;
    let input: audio.AudioCapturer | undefined = undefined;
    try {
      await this.stopPlayback(); this.pendingSpeech = '';
      if (!this.recording || epoch !== this.epoch || this.suspended) return;
      if (!await this.ensureReady()) { this.wakeFailed = true; return; }
      if (!this.recording || epoch !== this.epoch || this.suspended || !this.authorized) return;
      const error: string = core.voiceBegin(waitForWake ? 'wake' : 'command'); if (error !== '') throw new Error(error);
      input = await audio.createAudioCapturer({
        streamInfo: { samplingRate: audio.AudioSamplingRate.SAMPLE_RATE_16000, channels: audio.AudioChannel.CHANNEL_1,
          sampleFormat: audio.AudioSampleFormat.SAMPLE_FORMAT_S16LE, encodingType: audio.AudioEncodingType.ENCODING_TYPE_RAW },
        capturerInfo: { source: audio.SourceType.SOURCE_TYPE_MIC, capturerFlags: 0 }
      });
      this.capturer = input;
      if (!this.recording || epoch !== this.epoch) return;
      await input.start(); this.status = waitForWake ? '正在等待唤醒，请说“灵触随行”' : '正在听，请说出指令';
      while (this.recording && epoch === this.epoch) {
        const bytes = await input.read(3200, true);
        if (!this.recording || epoch !== this.epoch) break;
        if (bytes.byteLength === 0) throw new Error('录音数据为空');
        const result: VoiceTaskResult = await core.voiceTask('accept', '', bytes);
        if (result.error !== '') throw new Error(result.error);
        const state = JSON.parse(core.interactionState()) as InteractionState;
        if (waitForWake && !state.waitingForWake && state.listening) this.status = '已唤醒，请说出指令';
        if (!state.listening) break;
      }
      if (epoch === this.epoch) {
        const result: VoiceTaskResult = await core.voiceTask('finish', '', new ArrayBuffer(0));
        if (result.error !== '') throw new Error(result.error);
        this.status = waitForWake ? '本次收音结束' : '识别完成';
      }
    } catch (e) {
      core.voiceCancel();
      if (epoch === this.epoch) {
        this.wakeFailed = true;
        this.status = '语音识别失败：' + this.errorText(e as Error);
        console.error('[LTVoice] capture: ' + this.status);
      }
    } finally {
      try { if (input?.state === audio.AudioState.STATE_RUNNING) await input.stop(); }
      catch (e) { console.warn('停止录音：' + (e as Error).message); }
      try { await input?.release(); }
      catch (e) { console.warn('释放录音：' + (e as Error).message); }
      if (this.capturer === input) this.capturer = undefined;
      this.recording = false;
      this.capturing = false;
      this.captureForWake = false;
      this.pump();
    }
  }

  stopListening(cancel: boolean = false): void {
    this.recording = false;
    if (cancel) { ++this.epoch; core.voiceCancel(); this.status = '已取消收音'; }
    const input = this.capturer;
    if (input?.state === audio.AudioState.STATE_RUNNING)
      input.stop().catch((e: Error) => { console.warn('停止录音：' + e.message); });
  }

  onSnapshot(state: InteractionState): void {
    if (state.announcementId > this.lastAnnouncement) {
      this.lastAnnouncement = state.announcementId;
      this.pendingSpeech = state.announcement;
    }
    if (state.speechReady) this.ready = true;
    // Stop passive monitoring for playback; the speaker must not wake its own recognizer.
    if (!this.suspended && this.captureForWake && state.waitingForWake && this.pendingSpeech !== '') this.stopListening(true);
    this.pump();
  }

  private async play(text: string): Promise<void> {
    this.synthesizing = true;
    const epoch = ++this.playbackEpoch;
    let output: audio.AudioRenderer | undefined = undefined;
    try {
      const result: VoiceTaskResult = await core.voiceTask('synthesize', text, new ArrayBuffer(0));
      if (result.error !== '' || result.audio === undefined) throw new Error(result.error || '合成音频为空');
      if (epoch !== this.playbackEpoch || this.recording || this.suspended) return;
      const wave: ArrayBuffer = result.audio;
      if (wave.byteLength <= 44) throw new Error('无效播报音频');
      const rate = new DataView(wave).getUint32(24, true);
      if (this.renderer !== undefined) await this.stopPlayback(false);
      output = await audio.createAudioRenderer({
        streamInfo: { samplingRate: rate as audio.AudioSamplingRate, channels: audio.AudioChannel.CHANNEL_1,
          sampleFormat: audio.AudioSampleFormat.SAMPLE_FORMAT_S16LE, encodingType: audio.AudioEncodingType.ENCODING_TYPE_RAW },
        rendererInfo: { usage: audio.StreamUsage.STREAM_USAGE_ACCESSIBILITY, rendererFlags: 0 }
      });
      this.renderer = output;
      if (epoch !== this.playbackEpoch || this.suspended) return;
      await output.start(); this.status = '正在播报：' + text;
      let offset = 44;
      while (offset < wave.byteLength && epoch === this.playbackEpoch && !this.suspended) {
        const n = await output.write(wave.slice(offset, Math.min(offset + 16384, wave.byteLength)));
        if (n <= 0) throw new Error('写入播报音频失败');
        offset += n;
      }
      if (epoch === this.playbackEpoch && !this.suspended) { await output.drain(); this.status = '播报完成'; }
    } finally {
      try { if (output?.state === audio.AudioState.STATE_RUNNING) await output.stop(); }
      catch (e) { console.warn('停止播放：' + (e as Error).message); }
      try { await output?.release(); }
      catch (e) { console.warn('释放播放：' + (e as Error).message); }
      if (this.renderer === output) this.renderer = undefined;
      this.synthesizing = false;
      this.pump();
    }
  }

  private async stopPlayback(invalidate: boolean = true): Promise<void> {
    if (invalidate) ++this.playbackEpoch;
    const output = this.renderer;
    if (output?.state === audio.AudioState.STATE_RUNNING) await output.stop();
    // The task that owns the renderer releases it in finally.
  }

  pause(): void {
    this.suspended = true; this.manualRequested = false; this.stopListening(true); this.pendingSpeech = '';
    this.stopPlayback().catch((e: Error) => { console.warn(e.message); });
  }
  resume(): void { this.suspended = false; this.pump(); }
}
