import { FindSession } from '../find/FindSession';
import { Trial, COCO, WORLD } from '../find/Trial';
/**
 * 骨架界面：USB 授权 → 打开 CS30 → 核心开流 → 读屏可读的 9×6 栅格 → BLE 写一帧到手柄；长时任务。
 * 界面不放假数据：没连设备显示「未连接」，拿不到的值不显示。
 */
import { abilityAccessCtrl, common, Permissions } from '@kit.AbilityKit';
import nativeEntry from 'libentry.so';
import { NativeEntry, InteractionState, RecordingStats } from '../../cpp/types/libentry/index';
import { VoiceController } from '../common/VoiceController';
import { fileIo as fs, picker } from '@kit.CoreFileKit';
import { cs30Usb } from '../usb/Cs30Usb';
import { CameraGridCounts } from '../usb/CameraMessages';
import { HandleCallbacks, HandleLink, HandleState } from '../device/HandleLink';
import { WitImuLink } from '../device/WitImuLink';
import { startKeepAlive, stopKeepAlive } from '../common/KeepAlive';
import { CameraPreview, PreviewImages } from '../camera/CameraPreview';
import { PreviewImage } from '../camera/PreviewImage';
import { PreviewSurface, PreviewView, PreviewTile } from '../camera/PreviewSurface';
import { FrameCallback } from '@kit.ArkUI';
import { image } from '@kit.ImageKit';
import { HeightGridView } from '../components/HeightGridView';

const core: NativeEntry = nativeEntry as NativeEntry;

interface RotationAngles {
  yaw_right_deg: number;
  pitch_down_deg: number;
  roll_clockwise_deg: number;
}
interface RotationReading {
  status: string;
  reason?: string;
  frame_age_ms?: number;
  receiving?: boolean;
  frame_id?: number;
  nearest_delta_ns?: number;
  angles: RotationAngles | null;
}

interface GroundJson {
  ok: boolean;
  height_m?: number;
  pitch_deg?: number;
}

interface GridJson {
  imu_depth?: boolean;
  height_cells?: string;
  height_status?: string;
  height_max_forward_m?: number;
  age_ms?: number | null;
  error?: string;
  digest?: string;
  status: string;
  failure: string;
  frame_id: number | null;
  cells: string | null;
  ground: GroundJson;
  counts: CameraGridCounts;
}

interface StatsJson {
  transfers: number;
  frames: number;
  incomplete: number;
  packet_errors: number;
  uvc_errors: number;
  frames_processed: number;
  frames_dropped_busy: number;
  last_process_ms: number;
  last_queue_wait_ms: number;
  last_frame_age_ms: number;
}

class GridRow {
  key: string;
  text: string;
  label: string;

  constructor(key: string, text: string, label: string) {
    this.key = key;
    this.text = text;
    this.label = label;
  }
}

const POLICY_UNSET = 0;
const POLICY_FLAT = 1;
const POLICY_RAISED = 2;
const POLL_MS = 200;

const usb = cs30Usb;
const callbacks = new HandleCallbacks();
const handle = new HandleLink(callbacks);
const imu = new WitImuLink();

function symbol(c: string): string {
  return c === '0' ? '·' : (c === '1' ? '■' : '?');
}

function word(c: string): string {
  return c === '0' ? '空' : (c === '1' ? '障碍' : '未知');
}

function stateText(s: HandleState): string {
  if (s === 'connected') {
    return '已连接';
  }
  if (s === 'connecting') {
    return '连接中';
  }
  if (s === 'scanning') {
    return '扫描中';
  }
  return '未连接';
}

class PreviewCommit extends FrameCallback {
  private surface: PreviewSurface;
  private revision: number;
  constructor(surface: PreviewSurface, revision: number) { super(); this.surface = surface; this.revision = revision; }
  onIdle(timeLeftInNano: number): void { this.surface.committed(this.revision); }
}

@Entry
@Component
struct Index {
  @State coreError: string = '';
  @State cameraText: string = '相机：未连接';
  @State interactionText: string = '';
  @State voiceText: string = '语音准备中';
  @State wakeEnabled: boolean = true;
  @State finding: boolean = false;
  private finder: FindSession = new FindSession((message: string): void => {
    this.trialText = message;
  }, (): void => { handle.clearBeforeNext(); });

  private beginFind(): void {
    const name = this.commandText.trim().replace(/^帮我找|^寻找|^找/, '').trim();
    if (!name) { this.trialText = '请先输入物品名'; return; }
    const err = core.submitText('找'+name);
    this.trialText = err || '等待寻物会话';
    this.finding = (JSON.parse(core.interactionState()) as InteractionState).mode === 3;
  }

  private stopFind(): void {
    this.finder.stop();
    if (this.finding) {
      if ((JSON.parse(core.interactionState()) as InteractionState).mode === 3) core.submitText('不找了');
      this.trialText = '连续寻物已停止';
      this.finding = false;
    }
  }

  @State trialBusy: boolean = false;
  @State trialText: string = '';
  @State singleResult: string = '';
  @State panelResult: string = '';
  private executeCommand(): void {
    const raw = this.commandText.trim();
    if (raw === '读面板' || raw === '读取面板') this.runTrial(true);
    else if (/^(读|切换|停止|取消|不找了)/.test(raw)) {
      this.singleResult = '';
      this.voiceText = core.submitText(raw) || '指令已处理';
    } else this.runTrial(false);
  }
  @State showLabels: boolean = false;
  private async runTrial(read: boolean, benchmark: boolean = false): Promise<void> {
    if (this.trialBusy || this.finding || this.finder.running()) return;
    const target = this.commandText.trim().replace(/^(帮我找|寻找|找)/, '').trim();
    this.trialText = '';
    if (!read && !target) { this.singleResult = '寻物失败：请先输入目标名称'; return; }
    const frame = this.preview.trialSnapshot();
    if (!frame) {
      if (read) this.panelResult = '失败：暂无彩色帧，请先连接 CS30';
      else this.singleResult = '寻物失败：请先连接 CS30';
      return;
    }
    const generation = this.preview.trialGeneration();
    this.trialBusy = true;
    if (read) this.panelResult = '识别中…';
    else this.singleResult = '正在寻找' + target;
    try {
      const trial = new Trial(this.context());
      trial.benchmark = benchmark;
      const start = Date.now();
      let result = benchmark || (!read && /^(?:[sSmM]|放大)/.test(target))
        ? await trial.snapshot(frame,target,read)
        : read ? await this.finder.readPanel(this.context(),frame)
        : await this.finder.single(this.context(),frame,this.preview.trialFrameId,target);
      if (this.preview.trialGeneration() !== generation) result = '相机已切换，请重试';
      if (read) this.panelResult = result;
      else this.singleResult = result;
      if (benchmark) this.trialText = '单帧总耗时 ' + (Date.now()-start) + ' ms\n' + trial.metrics.join('\n');
    } catch (e) {
      if (read) this.panelResult = '失败：' + (e as Error).message;
      else this.singleResult = '寻物失败：' + (e as Error).message;
    } finally { this.trialBusy = false; }
  }
  @State commandText: string = '';
  private voice: VoiceController = new VoiceController(() => this.context());
  @State heightCells: string = '';
  @State heightStatus: string = '等待相机数据';
  @State heightForwardM: number = 2;
  @State heightFrameId: number = 0;
  @State heightAgeMs: number = -1;
  @State gridStatus: string = '栅格：未连接';
  @State rows: GridRow[] = [];
  @State handleText: string = '手柄：未连接';
  @State rotationText: string = '等待深度帧';
  @State rotationMessage: string = '';
  @State imuDepthAxes: string = '';
  @State imuDepthHeight: string = '';
  @State rotationRecording: boolean = false;
  @State rotationFile: string = '';
  private activeLog: string = '';
  @State imuText: string = 'IMU：未连接';
  @State recording: boolean = false;
  @State recordingBusy: boolean = false;
  @State recordingText: string = '录制已停止';
  @State recordingNote: string = '';
  @State recordingPath: string = '';
  private recordingError: string = '';
  private recordingPending: Promise<string> | undefined = undefined;
  private recordingAlive: boolean = true;
  private recordingPageVisible: boolean = true;
  private recordingSequence: number = 0;
  @State policy: number = POLICY_UNSET;
  @State sendText: string = '';
  @State continuous: boolean = false;
  @State keepAlive: boolean = false;
  @State planeText: string = '';
  @State detailText: string = '';
  @State groundDetail: string = '';
  @State previewText: string = '尚无相机画面';
  @State previewProgress: string = '';
  @State colorFirst: image.PixelMap | undefined = undefined;
  @State colorSecond: image.PixelMap | undefined = undefined;
  @State depthFirst: image.PixelMap | undefined = undefined;
  @State depthSecond: image.PixelMap | undefined = undefined;
  @State colorFirstToken: number = 0;
  @State colorSecondToken: number = 0;
  @State depthFirstToken: number = 0;
  @State depthSecondToken: number = 0;
  @State colorFront: number = -1;
  @State depthFront: number = -1;
  private imageEvents: number = 0;
  private imageFailures: number = 0;
  private preview: CameraPreview = new CameraPreview((images: PreviewImages | undefined, message: string) => {
    if (images === undefined) { this.colorSurface.clear(); this.depthSurface.clear(); }
    else {
      if (images.color !== undefined) this.colorSurface.offer(new PreviewTile(images.colorToken, images.color));
      if (images.depth !== undefined) this.depthSurface.offer(new PreviewTile(images.depthToken, images.depth));
    }
    this.previewText = message;
  }, usb);
  private colorSurface: PreviewSurface = new PreviewSurface((view: PreviewView) => {
    this.colorFirstToken = view.first.token; this.colorSecondToken = view.second.token;
    this.colorFirst = view.first.map; this.colorSecond = view.second.map; this.colorFront = view.front;
    this.getUIContext().postFrameCallback(new PreviewCommit(this.colorSurface, view.revision));
  }, (token: number) => this.preview.attached(token), (token: number) => this.preview.detached(token),
    (token: number) => this.preview.colorDisplayed(token),
    (token: number, message: string) => this.preview.colorRejected(token, message),
    (revision: number) => this.getUIContext().postFrameCallback(new PreviewCommit(this.colorSurface, revision)));
  private depthSurface: PreviewSurface = new PreviewSurface((view: PreviewView) => {
    this.depthFirstToken = view.first.token; this.depthSecondToken = view.second.token;
    this.depthFirst = view.first.map; this.depthSecond = view.second.map; this.depthFront = view.front;
    this.getUIContext().postFrameCallback(new PreviewCommit(this.depthSurface, view.revision));
  }, (token: number) => this.preview.attached(token), (token: number) => this.preview.detached(token),
    (token: number) => this.preview.depthDisplayed(token),
    (token: number, message: string) => this.preview.depthRejected(token, message),
    (revision: number) => this.getUIContext().postFrameCallback(new PreviewCommit(this.depthSurface, revision)));
  private lastGroundAt: number = 0;
  private lastGridStatus: string = '';
  private lastCellsKey: string = '!initial';
  private lastDetailAt: number = 0;
  private lastRefreshAt: number = 0;
  private maxRefreshLagMs: number = 0;
  private timer: number = -1;
  private framesSent: number = 0;
  private lastFrames: number = -1;
  private lastFramesAt: number = 0;
  private fps: number = -1;
  private lastPerfAt: number = 0;

  private imageLoaded(surface: PreviewSurface, channel: string, slot: number, token: number,
    status: number, width: number, height: number, contentWidth: number, contentHeight: number): void {
    const accepted = surface.loaded(slot, token, status, width, height, contentWidth, contentHeight);
    this.imageEvents++;
    if (this.imageEvents <= 8 || this.imageEvents % 60 === 0)
      console.info('[LTCameraImage] ' + JSON.stringify({ channel: channel, event: 'complete', slot: slot,
        token: token, status: status, width: width, height: height, contentWidth: contentWidth,
        contentHeight: contentHeight, accepted: accepted }));
  }
  private imageFailed(surface: PreviewSurface, channel: string, slot: number, token: number, message: string): void {
    const detail = typeof message === 'string' && message !== '' ? message : '图像控件未提供失败原因';
    const accepted = surface.failed(slot, token, detail);
    this.imageFailures++;
    if (this.imageFailures <= 8 || this.imageFailures % 30 === 0)
      console.warn('[LTCameraImage] ' + JSON.stringify({ channel: channel, event: 'error', slot: slot,
        token: token, accepted: accepted, message: detail.slice(0, 240) }));
  }

  aboutToAppear(): void {
    this.recordingAlive = true;
    this.recordingPageVisible = true;
    this.coreError = core.init();
    if (!this.coreError) {
      this.recording = (JSON.parse(core.recordingStats()) as RecordingStats).active;
      this.policy = core.configUnknownPolicy();  // 默认配置是平；配置留空时为 0，不预选
      this.rotationMessage = core.configureRotation(core.configText());
    }
    callbacks.onState = (s: HandleState) => {
      this.handleText = `手柄：${stateText(s)}`;
    };
    callbacks.onFrameDone = (shown: boolean) => {
      if (this.continuous) {
        setTimeout(() => this.sendLatest(), 50);  // 持续发送：每次刷新完成（或超时）后发最新一帧
      }
    };
    callbacks.onButton = () => {
      core.handleButton();
      this.sendText = '手柄：模式切换请求（0x04）';
    };
    callbacks.isFrameCurrent = (queued: Uint8Array): boolean => {
      if (this.policy === POLICY_UNSET) return false;
      const encoded: ArrayBuffer | undefined = core.encodeLatestPcb12(this.policy);
      if (encoded === undefined) return false;
      const latest = new Uint8Array(encoded);
      if (latest.length !== queued.length) return false;
      for (let i = 0; i < latest.length; i++) if (latest[i] !== queued[i]) return false;
      return true;
    };
    this.requestPermissions();
    this.startPolling();
  }

  aboutToDisappear(): void {
    this.recordingAlive = false;
    this.stopFind();
    this.recordingPageVisible = false;
    this.finishRecording().catch((e: Error) => console.error('关闭调试录制失败：' + e.message));
    this.voice.pause();
    this.finishRotationLog();
    this.preview.stop();
    imu.disconnect();
    this.stopPolling();
  }

  onPageShow(): void {
    this.recordingPageVisible = true;
    if (!this.recording && !this.recordingBusy) this.voice.resume();
    this.preview.start();
    this.startPolling();
  }

  onPageHide(): void {
    this.stopFind();
    this.recordingPageVisible = false;
    this.voice.pause();
    this.preview.stop();
    this.stopPolling();
  }

  private startPolling(): void {
    if (this.timer >= 0) return;
    this.lastRefreshAt = 0;
    this.timer = setInterval(() => this.refresh(), POLL_MS);
  }

  private stopPolling(): void {
    if (this.timer >= 0) clearInterval(this.timer);
    this.timer = -1;
  }

  private context(): common.UIAbilityContext {
    return getContext(this) as common.UIAbilityContext;
  }

  private async requestPermissions(): Promise<void> {
    const perms: Permissions[] = [
      'ohos.permission.ACCESS_BLUETOOTH',
      'ohos.permission.MICROPHONE',
      'ohos.permission.APPROXIMATELY_LOCATION',
      'ohos.permission.LOCATION'
    ];
    try {
      const result = await abilityAccessCtrl.createAtManager().requestPermissionsFromUser(this.context(), perms);
      this.voice.setMicrophoneAuthorized(result.authResults[1] === 0);
    } catch (e) {
      this.detailText = `申请权限失败：${JSON.stringify(e)}`;
    }
  }

  private async beginVoice(): Promise<void> {
    try {
      const result = await abilityAccessCtrl.createAtManager().requestPermissionsFromUser(this.context(), ['ohos.permission.MICROPHONE']);
      const granted = result.authResults[0] === 0;
      this.voice.setMicrophoneAuthorized(granted);
      if (granted) this.voice.startListening();
    } catch (e) { this.voiceText = '麦克风权限检查失败：' + (e as Error).message; }
  }

  private sendLatest(): string {
    if (this.coreError) {
      return this.coreError;
    }
    if (this.policy === POLICY_UNSET) {
      return '状态 2 的触点表示还没选（平或凸），不能发帧';
    }
    const frame: ArrayBuffer | undefined = core.encodeLatestPcb12(this.policy);  // 新板 10 字节，出行图按 C4-AI 决赛版拼帧
    if (frame === undefined) {
      const err = core.lastError();
      if (this.continuous) {
        setTimeout(() => this.sendLatest(), 500);  // 还没有栅格等情况，0.5 s 后重试
      }
      return err;
    }
    const err = handle.show(new Uint8Array(frame));
    if (!err) {
      this.framesSent++;
    } else if (this.continuous) {
      setTimeout(() => this.sendLatest(), 500);
    }
    return err;
  }

  private async changeRecording(enabled: boolean): Promise<void> {
    if (this.recordingBusy) return;
    this.recordingBusy = true;
    this.recording = enabled;
    if (enabled) this.voice.pause();
    this.recordingError = '';
    const directory = enabled ? `${this.context().filesDir}/recordings/session_${Date.now()}_${++this.recordingSequence}` : '';
    try {
      const pending: Promise<string> = core.recordingTask(enabled ? 'start' : 'stop', directory, this.recordingNote);
      this.recordingPending = pending;
      const error: string = await pending;
      if (this.recordingAlive) {
        this.recordingError = error;
        if (enabled && error === '') this.recordingPath = directory;
        this.recording = (JSON.parse(core.recordingStats()) as RecordingStats).active;
      }
    } catch (e) {
      if (this.recordingAlive) {
        this.recordingError = (e as Error).message;
        this.recording = (JSON.parse(core.recordingStats()) as RecordingStats).active;
      }
    } finally {
      this.recordingPending = undefined;
      if (this.recordingAlive) this.recordingBusy = false;
      if (this.recordingAlive && this.recordingPageVisible && !this.recording) this.voice.resume();
    }
  }

  private async finishRecording(): Promise<void> {
    const pending = this.recordingPending;
    if (pending !== undefined) {
      try { await pending; } catch (e) { console.warn('等待录制操作：' + (e as Error).message); }
    }
    if ((JSON.parse(core.recordingStats()) as RecordingStats).active) {
      const error: string = await core.recordingTask('stop', '', '');
      if (error !== '') console.error('关闭调试录制失败：' + error);
    }
  }

  private beginRotationLog(): void {
    const path = this.context().filesDir + '/rotation-' + Date.now() + '.jsonl';
    const error: string = core.startRotationLog(path);
    if (error) {
      this.rotationMessage = error;
      return;
    }
    this.activeLog = path;
    this.rotationRecording = true;
    this.rotationMessage = '正在记录，请将镜头朝前并设置参考姿态';
  }

  private finishRotationLog(): void {
    if (!this.rotationRecording) return;
    const error: string = core.stopRotationLog();
    this.rotationRecording = false;
    if (!error) this.rotationFile = this.activeLog;
    this.rotationMessage = error || '记录已结束，可以导出';
  }

  private async exportRotationLog(): Promise<void> {
    const path = this.rotationFile;
    try {
      const doc = new picker.DocumentViewPicker(this.context());
      const targets = await doc.save({ newFileNames: [path.substring(path.lastIndexOf('/') + 1)] });
      if (!targets.length) return;
      const file = fs.openSync(targets[0], fs.OpenMode.READ_WRITE);
      try {
        fs.copyFileSync(path, file.fd);
      } finally {
        fs.closeSync(file);
      }
      this.rotationMessage = '已导出 JSONL';
    } catch (err) {
      this.rotationMessage = '导出失败：' + String(err);
    }
  }

  private refresh(): void {
    let findTarget = '';
    if (this.coreError === '') {
      try {
        const state = JSON.parse(core.interactionState()) as InteractionState;
        findTarget = state.mode === 3 ? state.target : '';
        if (this.finding && !findTarget) this.trialText = '连续寻物已停止';
        this.finding = findTarget.length > 0;
        const mode = state.mode === 2 ? '高度图' : state.mode === 3 ? '寻找' + state.target : state.mode === 4 ? '楼梯对准' : '出行图';
        this.interactionText = '模式：' + mode + '\n' + state.announcement + '\n' + state.unavailable + '\n听到：' + state.transcript;
        if (!state.frameAvailable) handle.cancelPending();
        this.voice.onSnapshot(state); this.voiceText = this.voice.status;
      } catch (e) { this.voiceText = '交互状态读取失败：' + (e as Error).message; }
    }
    const refreshAt = Date.now();
    if (this.lastRefreshAt !== 0) {
      this.maxRefreshLagMs = Math.max(this.maxRefreshLagMs, refreshAt - this.lastRefreshAt - POLL_MS);
    }
    this.lastRefreshAt = refreshAt;
    if (this.coreError) {
      this.gridStatus = `核心初始化失败：${this.coreError}`;
      this.heightStatus = this.gridStatus;
      this.heightCells = '';
      return;
    }
    usb.refresh();
    const recordingStats = JSON.parse(core.recordingStats()) as RecordingStats;
    if (!this.recordingBusy) this.recording = recordingStats.active;
    this.recordingText = (this.recordingBusy ? '录制操作处理中' : recordingStats.active ? '录制中，算法暂停' : '录制已停止') +
      `\n相机 ${recordingStats.frames_written} 帧，IMU ${recordingStats.imu_notifies_written} 条，` +
      `丢弃相机 ${recordingStats.frames_dropped} 帧 / IMU ${recordingStats.imu_notifies_dropped} 条，` +
      `${recordingStats.bytes_written} 字节\n${this.recordingPath}` + (this.recordingError ? '\n' + this.recordingError : '');
    const mode = usb.cameraStatus();
    if (this.recordingBusy || recordingStats.active) {
      if (this.finding) this.stopFind();
    } else if (!this.trialBusy && this.recordingPageVisible) {
      this.finder.poll(this.context(),findTarget,mode);
    }
    const requested = usb.requestedTransport() === 'fd' ? '原生 FD' : '系统 USB';
    const actual = !mode.receiving ? '等待取流' :
      (mode.transport === 'fd' ? '原生 FD' : (mode.transport === 'system' ? '系统 USB' : '未知'));
    this.cameraText = `相机：${usb.status}；请求：${requested}；实际：${actual}`;
    this.preview.update().catch((e: Error) => {
      this.previewText = `预览失败：${e.message}`;
    });
    const reading = JSON.parse(core.rotationSnapshot()) as RotationReading;
    const a = reading.angles;
    if (a) {
      this.rotationText = '深度帧 ' + reading.frame_id + ' · 右偏 ' + a.yaw_right_deg.toFixed(1) +
        '° · 下俯 ' + a.pitch_down_deg.toFixed(1) + '° · 顺时针 ' + a.roll_clockwise_deg.toFixed(1) +
        '° · 最近 IMU 时间差 ' + ((reading.nearest_delta_ns ?? 0) / 1000000).toFixed(1) + ' ms';
    } else {
      this.rotationText = '相对角度：' + reading.status +
        (reading.status === 'ok' ? '（此姿态欧拉角不唯一，旋转矩阵见日志）' : '');
      if (reading.status === 'no_recent_frame') {
        this.rotationText += '\n原因：' + (reading.reason ?? '请确认已安装诊断版') +
          ' · 帧号 ' + (reading.frame_id ?? 0) +
          ' · 帧龄 ' + (reading.frame_age_ms ?? -1).toFixed(1) + ' ms' +
          ' · 接收中 ' + (reading.receiving === true ? '是' : '否');
      }
    }
    const sample = core.latestImu();
    this.imuText = sample ? `IMU：${imu.state}\n${sample}` : `IMU：${imu.state}`;
    const g = JSON.parse(core.gridJson()) as GridJson;
    this.heightForwardM = g.height_max_forward_m ?? 2;
    this.heightFrameId = g.frame_id ?? 0;
    this.heightAgeMs = g.age_ms ?? -1;
    this.heightCells = g.height_cells ?? '';
    if (recordingStats.active || !mode.receiving) {
      this.heightCells = '';
      this.heightFrameId = 0;
      this.heightAgeMs = -1;
      this.heightStatus = recordingStats.active ? '录制中，算法暂停' : '等待相机数据';
    } else if (g.height_status === 'ok') {
      this.heightStatus = '高度图正常';
    } else if (g.height_status === 'pose_unavailable') {
      this.heightStatus = '等待 IMU 与水平参考，当前帧未知';
    } else if (g.height_status === 'ground_fit_failed') {
      this.heightStatus = '地面拟合失败，本帧为未知';
    } else if (g.height_status === 'no_calibration') {
      this.heightStatus = '没有可用内参，本帧为未知';
    } else {
      this.heightCells = '';
      this.heightStatus = '等待高度图';
    }
    if (g.status === 'ok') {
      this.gridStatus = g.imu_depth ? '栅格：IMU 检障（实验）' : '栅格：正常';
    } else if (g.status === 'pose_unavailable') {
      this.gridStatus = '栅格：等待 IMU 与水平参考，当前帧未知';
    } else if (g.status === 'ground_fit_failed') {
      this.gridStatus = '栅格：地面拟合失败，整张为未知';
    } else if (g.status === 'no_calibration') {
      this.gridStatus = '栅格：没有可用内参，整张为未知';
    } else {
      this.gridStatus = '栅格：未连接';
    }
    // Keep the main status independent of per-frame numeric diagnostics.
    // State changes remain immediate; only the detailed numbers are throttled.
    const groundNow = Date.now();
    if (g.status !== this.lastGridStatus || groundNow - this.lastGroundAt >= 1000) {
      this.groundDetail = g.status === 'ok' ?
        (g.imu_depth ? 'IMU 检障' : '地面估计') + `：离地 ${(g.ground.height_m ?? 0).toFixed(2)} m，俯仰 ${(g.ground.pitch_deg ?? 0).toFixed(0)}°` :
        (g.failure ? `地面诊断：${g.failure}` : '');
      this.lastGridStatus = g.status;
      this.lastGroundAt = groundNow;
    }
    const cellsKey = g.cells ?? 'no_frame';
    if (cellsKey !== this.lastCellsKey) {
      const rows: GridRow[] = [];
      for (let r = 0; r < 6; r++) {
        const far = 3.4 - 0.4 * r;
        const label = `第 ${r + 1} 行（${(far - 0.4).toFixed(1)} 到 ${far.toFixed(1)} 米）`;
        if (g.cells === null) {
          rows.push(new GridRow(`${r}:-`, '—', `${label}：无数据`));
          continue;
        }
        const part = g.cells.substring(r * 9, r * 9 + 9);
        const symbols: string[] = [];
        const words: string[] = [];
        for (let c = 0; c < 9; c++) {
          symbols.push(symbol(part.charAt(c)));
          words.push(word(part.charAt(c)));
        }
        rows.push(new GridRow(`${r}:${part}`, symbols.join(' '), `${label}：${words.join('，')}`));
      }
      this.rows = rows;
      this.lastCellsKey = cellsKey;
    }

    // Preview/USB need a responsive event loop; large diagnostic strings and
    // unchanged row arrays do not need to be rebuilt at the preview rate.
    if (refreshAt - this.lastDetailAt < 1000) return;
    this.lastDetailAt = refreshAt;
    const st = JSON.parse(core.statsJson()) as StatsJson;
    const capture = usb.cameraStatus();
    this.previewProgress = `已收 ${capture.receivedFrames} 组；${this.preview.progress()}；` +
      `距新数据 ${capture.lastFrameAgeMs >= 0 ? capture.lastFrameAgeMs.toFixed(0) + ' ms' : '无数据'}`;
    const now = Date.now();
    if (this.lastFrames < 0) {
      this.lastFrames = st.frames_processed;
      this.lastFramesAt = now;
    } else if (now - this.lastFramesAt >= 2000) {
      this.fps = (st.frames_processed - this.lastFrames) * 1000 / (now - this.lastFramesAt);
      this.lastFrames = st.frames_processed;
      this.lastFramesAt = now;
    }
    const lines: string[] = [];
    if (usb.path !== '' && this.fps >= 0) {
      lines.push(`处理帧率 ${this.fps.toFixed(1)} 帧/秒（实测，最近 2 秒）`);
    }
    lines.push(`回调 ${usb.callbacks}，回调错误 ${usb.callbackErrors}，已处理 ${st.frames_processed} 帧，` +
      `计算忙时替换 ${st.frames_dropped_busy}，上一帧计算 ${st.last_process_ms} ms`);
    lines.push(`采集进度：已收 ${capture.receivedFrames} 组，最新帧 ${capture.captureFrameId}，` +
      `距上一组 ${capture.lastFrameAgeMs >= 0 ? capture.lastFrameAgeMs.toFixed(0) + ' ms' : '无数据'}；` +
      `预览复制 ${capture.previewCopies} 次，界面刷新最大延迟 ${this.maxRefreshLagMs} ms`);
    lines.push(this.preview.diagnostics());
    lines.push(`格栅帧 ${g.frame_id ?? 0}：有效深度 ${g.counts.value_valid}/${g.counts.pixels}，` +
      `边缘过滤后 ${g.counts.after_wrap}，飞点过滤后 ${g.counts.after_flying}，格栅内 ${g.counts.in_grid}`);
    lines.push(`算法排队 ${st.last_queue_wait_ms.toFixed(1)} ms，处理后帧龄 ${st.last_frame_age_ms.toFixed(1)} ms`);
    lines.push(`已发帧 ${this.framesSent}，手柄确认刷新 ${handle.framesShown}`);
    lines.push(usb.diagnostics);
    this.detailText = lines.join('\n');
    if (refreshAt - this.lastPerfAt >= 5000) {
      this.lastPerfAt = refreshAt;
      console.info('[LTCameraUI] ' + this.preview.metrics() + ' refreshLagMaxMs=' + this.maxRefreshLagMs);
    }
  }

  build() {
    Scroll() {
      Column({ space: 8 }) {
        Text(this.singleResult && !this.finding ? '单帧寻物：' + this.singleResult : this.interactionText).fontSize(18)
        Text(this.voiceText).fontSize(16)
        TextInput({ text: this.commandText, placeholder: '输入指令，例如：帮我找水杯' })
          .onChange((value: string) => { this.commandText = value; })
        Row({ space: 8 }) {
          Button('单帧找物').enabled(!this.trialBusy && !this.finding).onClick(() => { this.runTrial(false); })
          Button('读面板').enabled(!this.trialBusy && !this.finding).onClick(() => { this.runTrial(true); })
          Button('寻物跑分').enabled(!this.trialBusy && !this.finding).onClick(() => { this.runTrial(false,true); })
          Button('OCR 跑分').enabled(!this.trialBusy && !this.finding).onClick(() => { this.runTrial(true,true); })
          Button('词表').onClick(() => { this.showLabels = !this.showLabels; })
        }
        Row({ space: 8 }) {
          Button('连续找物').enabled(!this.finding && !this.trialBusy && !this.recording && !this.recordingBusy)
            .onClick(() => { this.beginFind(); })
          Button('停止寻物').enabled(this.finding).onClick(() => { this.stopFind(); })
        }
        Button('清除最近结果').enabled(!this.trialBusy && !this.finding).onClick(() => {
          this.singleResult = ''; this.panelResult = ''; this.trialText = '';
        })
        Text('寻物：' + (this.singleResult || '暂无') + '\nOCR：' + (this.panelResult || '暂无')).fontSize(16)
        if (this.trialText) { Text(this.trialText) }
        Button('执行文字指令').enabled(!this.trialBusy).onClick(() => { this.executeCommand(); })
        if (this.showLabels) {
          Text('COCO · ' + COCO.join('、'))
          Text('World 扩展 · ' + WORLD.filter((label: string) => COCO.indexOf(label) < 0).join('、'))
        }
        Row({ space: 8 }) {
          Text('前台语音唤醒：灵触随行')
          Toggle({ type: ToggleType.Switch, isOn: this.wakeEnabled })
            .onChange((enabled: boolean) => { this.wakeEnabled = enabled; this.voice.setWakeEnabled(enabled); })
        }
        Button('开始说话').onClick(() => { this.beginVoice(); })
        Button('结束说话并执行').onClick(() => { this.voice.stopListening(); })
        Button('取消本次说话').onClick(() => { this.voice.stopListening(true); })
        Text('灵触 · 端侧骨架').fontSize(24)
        Text(this.cameraText).fontSize(16)
        Button('连接相机（深度和彩色）').onClick(async () => {
          const err = await usb.startSubmitTransfer();
          this.cameraText = err ? `相机：开流失败：${err}` : `相机：${usb.status}`;
        })
        Button('重新启动取流').onClick(async () => {
          const err = await usb.restart();
          this.cameraText = err ? `相机：开流失败：${err}` : `相机：${usb.status}`;
        })
        Button('断开相机').onClick(async () => {
          try { await usb.stop(); }
          catch (e) { this.cameraText = '相机：断开失败：' + (e as Error).message; }
        })

        Row({ space: 8 }) {
          Column({ space: 4 }) {
            Text('彩色画面').fontSize(13)
            PreviewImage({ firstSource: $colorFirst, secondSource: $colorSecond,
              firstToken: this.colorFirstToken, secondToken: this.colorSecondToken, front: this.colorFront,
              label: 'CS30 彩色实时画面',
              onLoaded: (slot: number, token: number, status: number, w: number, h: number, cw: number, ch: number) =>
                this.imageLoaded(this.colorSurface, 'color', slot, token, status, w, h, cw, ch),
              onFailed: (slot: number, token: number, message: string) => this.imageFailed(this.colorSurface, 'color', slot, token, message) })
          }.layoutWeight(1)
          Column({ space: 4 }) {
            Text('深度画面').fontSize(13)
            PreviewImage({ firstSource: $depthFirst, secondSource: $depthSecond,
              firstToken: this.depthFirstToken, secondToken: this.depthSecondToken, front: this.depthFront,
              label: 'CS30 深度实时画面，近亮远暗，黑色表示没有深度或超出显示范围',
              onLoaded: (slot: number, token: number, status: number, w: number, h: number, cw: number, ch: number) =>
                this.imageLoaded(this.depthSurface, 'depth', slot, token, status, w, h, cw, ch),
              onFailed: (slot: number, token: number, message: string) => this.imageFailed(this.depthSurface, 'depth', slot, token, message) })
          }.layoutWeight(1)
        }.width('100%')
        Text(`${this.previewText}；深度 0.1～5 m，近亮远暗，黑色为无深度或超出显示范围`).fontSize(12)
        Text(this.previewProgress).fontSize(12)

        Text(this.gridStatus).fontSize(16)
        Text('从远到近 6 行、从左到右 9 列；· 空  ■ 障碍  ? 未知（相机视角，未做穿戴镜像）').fontSize(13)
        ForEach(this.rows, (row: GridRow) => {
          Text(row.text)
            .fontSize(24)
            .fontFamily('monospace')
            .accessibilityText(row.label)
        }, (row: GridRow) => row.key)
        Text(this.groundDetail).fontSize(13)
        HeightGridView({ cells: this.heightCells, status: this.heightStatus,
          forwardM: this.heightForwardM, frameId: this.heightFrameId, ageMs: this.heightAgeMs })

        Text(this.handleText).fontSize(16)
        Button('扫描并连接手柄').onClick(() => {
          handle.scanAndConnect();
        })

        Text(this.imuText).fontSize(16)
        Button('扫描并连接 IMU').onClick(() => {
          imu.scanAndConnect();
        })
        Button('断开 IMU').onClick(() => {
          imu.disconnect();
        })

        Text('任务二 · 相机相对姿态').fontSize(18)
        Text(this.rotationText)
        Text('实验性 IMU 检障 · 仅用于联调。按实物填写方向与高度，启用后重新设置水平参考。')
        TextInput({ text: this.imuDepthAxes, placeholder: 'IMU 三轴方向，格式如 +z,-x,-y' })
          .onChange((value: string) => { this.imuDepthAxes = value; })
        TextInput({ text: this.imuDepthHeight, placeholder: '镜头离地高度（米）' })
          .onChange((value: string) => { this.imuDepthHeight = value; })
        Button('启用 IMU 检障').onClick(() => {
          const h = Number(this.imuDepthHeight);
          if (!(h >= 0.1 && h <= 3)) {
            this.rotationMessage = '请填写实测镜头高度（0.1–3 米）';
            return;
          }
          this.rotationMessage = core.configureImuDepth(this.imuDepthAxes.trim(), h) ||
            '已启用 IMU 检障，请保持镜头水平静止并设置参考';
        })
        Button('恢复地面拟合').onClick(() => {
          this.rotationMessage = core.configureImuDepth('', 0) || '已恢复地面拟合';
        })
        Button('镜头水平朝前，静止后设为参考').onClick(() => {
          this.rotationMessage = core.referenceRotation() || '参考姿态已设置';
        })
        Button(this.rotationRecording ? '结束记录' : '开始记录').onClick(() => {
          if (this.rotationRecording) this.finishRotationLog();
          else this.beginRotationLog();
        })
        Button('导出 JSONL').enabled(!this.rotationRecording && this.rotationFile.length > 0)
          .onClick(() => { this.exportRotationLog(); })
        Text(this.rotationMessage)

        TextInput({ text: this.recordingNote, placeholder: '调试录制备注（可选）' })
          .onChange((text: string) => { this.recordingNote = text; })
        Row({ space: 8 }) {
          Toggle({ type: ToggleType.Switch, isOn: this.recording })
            .enabled(!this.recordingBusy)
            .onChange((enabled: boolean) => {
              if (enabled !== this.recording && !this.recordingBusy) this.changeRecording(enabled);
            })
          Text('调试录制相机与 IMU（录制时暂停算法）')
        }
        Text(this.recordingText).fontSize(13)

        Text('未知（状态 2）在触点上表示为：（默认平，测试时可改）').fontSize(14)
        Row({ space: 12 }) {
          Radio({ value: 'flat', group: 'policy' })
            .checked(this.policy === POLICY_FLAT)
            .onChange((checked: boolean) => {
              if (checked) {
                this.policy = POLICY_FLAT;
              }
            })
          Text('平')
          Radio({ value: 'raised', group: 'policy' })
            .checked(this.policy === POLICY_RAISED)
            .onChange((checked: boolean) => {
              if (checked) {
                this.policy = POLICY_RAISED;
              }
            })
          Text('凸')
        }
        Button('发送一帧到手柄').onClick(() => {
          const err = this.sendLatest();
          this.sendText = err ? `没有发送：${err}` : '已发出，等待手柄刷新完成';
        })
        Text(this.sendText).fontSize(14)
        Row({ space: 8 }) {
          Toggle({ type: ToggleType.Switch, isOn: this.continuous })
            .onChange((on: boolean) => {
              this.continuous = on;
              if (on) {
                this.sendLatest();
              }
            })
          Text('持续发送（近距寻物显示目标点）')
        }
        Row({ space: 8 }) {
          Toggle({ type: ToggleType.Switch, isOn: this.keepAlive })
            .onChange(async (on: boolean) => {
              this.keepAlive = on;
              const err = on ? await startKeepAlive(this.context()) : await stopKeepAlive(this.context());
              if (err) {
                this.sendText = err;
              }
            })
          Text('后台运行（长时任务：蓝牙交互 + 定位）')
        }

        Button('平面检查（对着平整的墙或斜看地面）').onClick(() => {
          this.planeText = core.planeCheck();
        })
        Text(this.planeText).fontSize(13).fontFamily('monospace')
        // 真机验收第 1、3 条：帧文件在应用沙箱 files 目录（hdc file send / recv 到 /data/app/el2/100/base/com.lingtouch.companion/haps/entry/files/）
        Button('保存当前帧（latest_frame.bin）').onClick(() => {
          const path = `${this.context().filesDir}/latest_frame.bin`;
          const err = core.saveLatestFrame(path);
          this.planeText = err ? `没有保存：${err}` : `已保存：${path}`;
        })
        Button('核对帧文件（frame.bin → 栅格与摘要）').onClick(() => {
          const path = `${this.context().filesDir}/frame.bin`;
          const g = JSON.parse(core.processFrameFile(path)) as GridJson;
          if (g.error !== undefined) {
            this.planeText = `核对失败：${g.error}（${path}）`;
          } else {
            const cells = g.cells ?? '';
            const lines: string[] = [];
            for (let r = 0; r < 6; r++) {
              lines.push(cells.substring(r * 9, r * 9 + 9));
            }
            this.planeText = `frame.bin：${g.status}，摘要 ${g.digest ?? ''}\n${lines.join('\n')}`;
          }
        })
        Button('显示当前参数').onClick(() => {
          this.planeText = core.configText();
        })
        Text(this.detailText).fontSize(13)
      }
      .padding(16)
      .alignItems(HorizontalAlign.Start)
      .width('100%')
    }
  }
}
