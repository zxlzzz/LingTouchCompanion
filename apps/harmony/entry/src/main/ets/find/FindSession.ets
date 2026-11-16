import { abilityAccessCtrl, common, Permissions } from '@kit.AbilityKit';
import { util } from '@kit.ArkTS';
import { BusinessError, commonEventManager } from '@kit.BasicServicesKit';
import core, { FindPair } from 'libentry.so';
import { Cs30Usb } from '../usb/Cs30Usb';
import { HandleCallbacks, HandleLink, HandleState } from '../device/HandleLink';
import { encodeNewBoard } from '../device/NewBoardFrame';
import { FindDetector, FindDetection, overlap } from './FindDetector';
import { FindSpeech } from './FindSpeech';
import { FIND_TARGETS, DEFAULT_TARGET_ID, FIND_CELL_METERS, FIND_AUTO_FINE,
  FIND_SETTINGS, FindTarget } from './FindConfig';

interface Position {
  ok: boolean; reason: string; x: number; forward: number; distance: number;
  bearing: number; near: boolean; cells: string; shape_ready: boolean;
}
export interface FindTestFrame {
  image: string;
  boxes: FindDetection[];
  target: string;
  locatedBox: FindDetection | undefined;
  location: string;
  position: Position | undefined;
  depthUnavailable: boolean;
}

export type DemoMode = 'travel' | 'find';

@ObservedV2
export class FindViewState {
  @Trace mode: DemoMode = 'travel';
  @Trace sentence: string = '等待相机画面';
  @Trace preparing: boolean = true;
  @Trace ready: boolean = false;
  @Trace cameraStatus: string = '正在启动';
  @Trace cameraError: string = '';
  @Trace preview: string = '';
  @Trace handleStatus: HandleState = 'disconnected';
  @Trace handleGattConnected: boolean = false;
  @Trace handleStage: string = '';
  @Trace handleLastConnection: string = '';
  @Trace handleError: string = '';
  @Trace voiceReady: boolean = false;
  @Trace voicePending: boolean = false;
  @Trace listening: boolean = false;
  @Trace voiceNotice: string = '';
  @Trace playbackError: string = '';
  @Trace findModelReady: boolean = false;
  @Trace findError: string = '';
  @Trace canRepeat: boolean = false;
  @Trace active: boolean = false;
  @Trace targetId: number = -1;
  @Trace outputCells: string = FLAT;
  @Trace testFrame: FindTestFrame | undefined = undefined;
}

const FLAT = '0'.repeat(54);
const CHOOSE_PROMPT = '请选择要找的物品';
const SHAPE_GUIDANCE = '请触摸手柄上的形状';
const FRAME_GAP_MS = 3000;
const APP_PERMISSION_WAIT_MS = 15000;
const FIND_SLOW_MS = 3000;
const TRAVEL_PERIOD_MS = 500;
const OUTPUT_PREVIEW_PERIOD_MS = 500;
const TRAVEL_RESULT_AGE_MS = 1800;
const FIND_GUIDANCE_INTERVAL_MS = 2500;
const TRAVEL_READY = '出行点阵已就绪';
const TRAVEL_WAIT = '正在计算出行点阵';
const CAMERA_WAIT = '等待相机画面';
export class FindSession {
  readonly state: FindViewState = new FindViewState();
  private readonly findOnly: boolean;
  private usb: Cs30Usb = new Cs30Usb();
  private callbacks: HandleCallbacks = new HandleCallbacks();
  private handle: HandleLink = new HandleLink(this.callbacks);
  private detector: FindDetector = new FindDetector();
  private speech: FindSpeech = new FindSpeech();
  private target: FindTarget = FIND_TARGETS.filter((t: FindTarget) => t.id === DEFAULT_TARGET_ID)[0];
  private timer: number = -1;
  private watchdog: number = -1;
  private outputPreviewTimer: number = -1;
  private closed: boolean = false;
  private pairId: number = 0;
  private generation: number = 0;
  private history: number[] = [];
  private locked: boolean = false;
  private resetShape: boolean = true;
  private previous: FindDetection | undefined = undefined;
  private lastSeen: number = 0;
  private lastPair: number = 0;
  private cameraStartAt: number = 0;
  private guardedCamera: boolean = false;
  private lastPreview: number = 0;
  private testVisible: boolean = false;
  private base64: util.Base64Helper = new util.Base64Helper();
  private streaming: boolean = false;
  private usbAttachSubscriber: commonEventManager.CommonEventSubscriber | undefined = undefined;
  private frameGapReported: boolean = false;
  private receivedPair: boolean = false;
  private pairIssue: string = '';
  private desired: string = FLAT;
  private sent: string = '';
  private frameTag: number = 0;
  private confirmedTag: number = -1;
  private findStartedAt: number = -1;
  private initialized: boolean = false;
  private speechInitializing: boolean = false;
  private speechInitialized: boolean = false;
  private autoTalk: boolean = false;
  private listenVersion: number = 0;
  private pendingSpeech: string = '';
  private latestGuidePosition: Position | undefined = undefined;
  private lastGuidance: string = '';
  private lastGuidePosition: Position | undefined = undefined;
  private lastGuideTime: number = 0;
  private nearAnnounced: boolean = false;
  private bluetoothAllowed: boolean = false;
  private permissionRequested: boolean = false;
  private permissionTimer: number = -1;
  private travelPending: boolean = false;
  private nextTravel: number = 0;
  private hasTravelGrid: boolean = false;
  private context: common.UIAbilityContext | undefined = undefined;

  constructor(findOnly: boolean = false) {
    this.findOnly = findOnly;
    if (findOnly) {
      this.state.mode = 'find';
      this.testVisible = true;
    }
  }

  private present(text: string, guidance: boolean): void {
    this.state.sentence = text;
    if (guidance) {
      this.lastGuidance = text;
      this.state.canRepeat = true;
    }
    if (this.speech.say(text)) { this.state.playbackError = ''; }
  }

  private flushSpeech(): void {
    if (this.findOnly || this.closed || this.state.mode !== 'find' || this.state.voicePending || this.speech.speaking) { return; }
    if (this.pendingSpeech === SHAPE_GUIDANCE && (!this.nearAnnounced || !this.shapeIsConfirmed())) {
      this.pendingSpeech = '';
    }
    if (this.pendingSpeech.length > 0) {
      const text = this.pendingSpeech;
      this.state.sentence = text;
      if (!this.speechInitialized) { return; }
      this.pendingSpeech = '';
      this.present(text, false);
    } else if (this.presentLatestDirection()) {
      return;
    } else if (!this.nearAnnounced && this.shapeIsConfirmed()) {
      this.nearAnnounced = true;
      this.present(SHAPE_GUIDANCE, false);
    }
  }

  private announce(text: string): void {
    this.pendingSpeech = text;
    this.flushSpeech();
  }

  async start(context: common.UIAbilityContext): Promise<void> {
    this.context = context;
    this.state.preparing = true;
    this.callbacks.onStatus = () => {
      if (this.closed) { return; }
      this.state.handleGattConnected = this.handle.gattConnected;
      this.state.handleStage = this.handle.stage;
      this.state.handleLastConnection = this.handle.lastConnectionMilestone;
      this.setHandleError(this.handle.lastError);
    };
    this.callbacks.onState = (s: HandleState) => {
      if (this.closed) { return; }
      this.state.handleStatus = s;
      if (s === 'connected') {
        this.handle.clearBeforeNext();
        this.sent = FLAT;
        const current = this.state.mode === 'travel' ? this.travelOutputIsAvailable() : this.shapeIsCurrent();
        if (current) { this.send(); } else { this.clear(); }
      } else {
        this.invalidateShape();
      }
    };
    this.callbacks.onFrameDone = (shown: boolean) => { if (!shown) { this.sent = ''; } };
    this.callbacks.onFrameShown = (frame: Uint8Array, tag: number) => {
      if (tag !== this.frameTag || !frame.some((byte: number) => byte !== 0) || !this.shapeIsCurrent()) { return; }
      this.confirmedTag = tag;
      this.flushSpeech();
    };
    this.callbacks.onButton = () => {
      this.selectMode(this.state.mode === 'travel' ? 'find' : 'travel');
    };
    this.speech.onError = (s: string) => { this.state.playbackError = s; };
    this.speech.onIdle = () => { this.flushSpeech(); };
    try {
      const error = core.init(this.findOnly);
      if (error) { throw new Error(error); }
      FIND_SETTINGS.load(core.configText());
      this.initialized = true;
      if (!this.findOnly) {
        this.outputPreviewTimer = setInterval(() => this.updateOutputPreview(), OUTPUT_PREVIEW_PERIOD_MS);
      }
      this.watchdog = setInterval(() => this.checkFreshness(), 200); this.schedule();
      this.watchForCamera();
      const camera = this.openCamera();
      if (!this.findOnly) { this.requestAppPermissions(context); }
      this.initDetector(context);
      await camera;
    } catch (e) {
      this.state.preparing = false;
      if (!this.closed) {
        this.state.cameraStatus = '启动失败';
        this.state.cameraError = `相机核心初始化：${(e as Error).message}`;
        console.warn(`CS30 startup failed: ${this.state.cameraError}`);
        this.state.sentence = CAMERA_WAIT;
      }
    }
  }

  private setHandleError(error: string): void {
    if (this.state.handleError === error) { return; }
    this.state.handleError = error;
    if (error.length > 0) { console.warn(`ESP connection: ${error}`); }
  }

  private async requestAppPermissions(context: common.UIAbilityContext): Promise<void> {
    if (this.permissionRequested) { return; }
    this.permissionRequested = true;
    this.checkBluetoothPermission();
    if (this.bluetoothAllowed) { this.connectHandle(); }
    else { this.state.handleStage = '等待蓝牙权限'; }
    this.permissionTimer = setTimeout(() => {
      if (!this.closed && !this.bluetoothAllowed) {
        this.setHandleError('蓝牙权限：15 秒未收到系统权限请求结果，请检查平板上的权限弹窗');
      }
    }, APP_PERMISSION_WAIT_MS);
    let microphoneAllowed = false;
    try {
      const permissions: Permissions[] = ['ohos.permission.MICROPHONE', 'ohos.permission.ACCESS_BLUETOOTH'];
      const result = await abilityAccessCtrl.createAtManager().requestPermissionsFromUser(context, permissions);
      if (this.closed) { return; }
      this.bluetoothAllowed = this.bluetoothAllowed || result.authResults[1] === 0;
      microphoneAllowed = result.authResults[0] === 0;
      if (!this.bluetoothAllowed) {
        this.setHandleError(`蓝牙权限：系统返回 ${result.authResults[1]}，请在系统设置中开启蓝牙权限`);
      }
    } catch (e) {
      if (this.closed) { return; }
      if (!this.bluetoothAllowed) {
        const error = e as BusinessError;
        const detail = `${error.code ?? ''} ${error.message || String(e)}`.trim();
        this.setHandleError(`蓝牙权限：请求失败 ${detail}`);
      }
    } finally {
      clearTimeout(this.permissionTimer);
      this.permissionTimer = -1;
    }
    this.connectHandle();
    this.initSpeech(microphoneAllowed);
  }

  private async initDetector(context: common.UIAbilityContext): Promise<void> {
    try {
      await this.detector.init(context);
      if (!this.closed) { this.state.findModelReady = true; }
    } catch (e) {
      if (!this.closed) { this.state.findError = `寻物模型加载失败：${(e as Error).message}`; }
    }
    if (!this.closed) { this.maybeAutoTalk(); }
  }

  private async initSpeech(allowMicrophone: boolean): Promise<void> {
    if (this.speechInitialized || this.speechInitializing) { return; }
    this.speechInitializing = true;
    try { await this.speech.init(allowMicrophone); }
    catch (e) { console.warn(`find speech init: ${(e as Error).message}`); }
    this.speechInitializing = false;
    if (this.closed) { return; }
    this.speechInitialized = true;
    this.state.voiceReady = this.speech.canListen;
    if (!this.speech.canSpeak) { this.state.playbackError = '离线播报不可用'; }
    if (!this.state.voiceReady) {
      this.state.voiceNotice = allowMicrophone ? '离线听写不可用，请直接选物品' : '麦克风权限未开启，请直接选物品';
    }
    this.maybeAutoTalk();
    this.flushSpeech();
  }

  private connectHandle(): void {
    if (this.bluetoothAllowed) {
      if (this.state.handleError.length > 0) { this.handle.lastError = this.state.handleError; }
      this.handle.scanAndConnect();
    } else if (this.permissionTimer < 0) {
      this.state.handleStage = '';
    }
  }

  private checkBluetoothPermission(): void {
    const info = this.context?.applicationInfo;
    if (this.bluetoothAllowed || info === undefined) { return; }
    try {
      this.bluetoothAllowed = abilityAccessCtrl.createAtManager().checkAccessTokenSync(info.accessTokenId,
        'ohos.permission.ACCESS_BLUETOOTH') === 0;
    } catch (e) { console.warn('could not check Bluetooth permission'); }
  }

  private watchForCamera(): void {
    try {
      const attached = commonEventManager.Support.COMMON_EVENT_USB_DEVICE_ATTACHED;
      const subscriber = commonEventManager.createSubscriberSync({ events: [attached] });
      this.usbAttachSubscriber = subscriber;
      commonEventManager.subscribe(subscriber, (error: BusinessError, event: commonEventManager.CommonEventData) => {
        if (this.closed) { return; }
        if (error?.code) {
          console.warn(`CS30 USB attach subscription: ${error.code} ${error.message}`);
        } else if (event?.event === attached) {
          this.onCameraAttached();
        }
      });
    } catch (e) { console.warn(`CS30 USB attach subscription: ${(e as Error).message}`); }
  }

  private onCameraAttached(): void {
    try {
      const camera = this.usb.findDevice();
      if (camera === undefined) { return; }
      if (this.state.preparing) { return; }
      if (this.streaming && this.usb.deviceMatchesOpenPipe(camera)) { return; }
      console.info(`CS30 USB attached: ${camera.busNum}:${camera.devAddress}, starting camera`);
      this.resetWork(true);
      this.openCamera();
    } catch (e) { console.warn(`CS30 USB attach enumeration: ${(e as Error).message}`); }
  }

  private async openCamera(useGuarded: boolean = false): Promise<void> {
    this.streaming = false;
    this.state.ready = false;
    this.state.preparing = true;
    this.state.cameraStatus = '正在准备相机';
    this.state.sentence = CAMERA_WAIT;
    this.state.preview = '';
    this.pairId = 0;
    this.receivedPair = false;
    this.pairIssue = '';
    try {
      core.setColorEnabled(true);
      this.guardedCamera = useGuarded;
      while (true) {
        const label = this.guardedCamera ? 'B' : 'A';
        this.cameraStartAt = Date.now();
        const error = await this.usb.startSubmitTransfer((stage: string): void => {
          console.info(`CS30 ${label}: ${stage}`);
        }, this.guardedCamera, false);
        if (this.closed) { await this.usb.stop(); return; }
        const failure = error || this.usb.calibrationError;
        if (!failure) { break; }
        console.warn(`CS30 ${label} startup: ${failure}`);
        if (this.guardedCamera) {
          if (error) { throw new Error(error); }
          break; // A calibrated stream is required for guidance, but preview can still run.
        }
        this.guardedCamera = true;
      }
      this.streaming = true;
      this.frameGapReported = false;
      this.lastPair = Date.now();
      if (this.usb.calibrationError) {
        this.state.cameraStatus = '标定失败';
        this.state.cameraError = this.usb.calibrationError;
        this.state.sentence = CAMERA_WAIT;
      } else {
        this.state.cameraStatus = '等待 RGB-D 画面';
      }
    } catch (e) {
      if (!this.closed) {
        this.state.cameraStatus = '开流失败';
        const error = e as BusinessError;
        this.state.cameraError = `${error.code ?? ''} ${error.message || String(e)}`.trim();
        console.warn(`CS30 startup failed: ${this.state.cameraError}`);
        this.state.sentence = CAMERA_WAIT;
      }
      try { await this.usb.stop(); }
      catch (e) { console.warn(`CS30 cleanup failed: ${(e as Error).message}`); }
    } finally {
      this.state.preparing = false;
    }
  }

  private schedule(): void { if (!this.closed) { this.timer = setTimeout(() => { this.tick(); }, 100); } }
  private send(): void {
    if (this.findOnly || this.closed || this.desired === this.sent) { return; }
    const error = this.handle.show(encodeNewBoard(this.desired, false, false).bytes, this.frameTag);
    if (!error) { this.sent = this.desired; }
  }
  private invalidateShape(): void {
    this.frameTag++;
    this.confirmedTag = -1;
    this.nearAnnounced = false;
    if (this.state.sentence === SHAPE_GUIDANCE) { this.state.sentence = this.lastGuidance; }
  }
  private clear(ordered: boolean = false): void {
    if (this.desired !== FLAT) { this.invalidateShape(); }
    this.desired = FLAT;
    if (ordered && !this.closed && this.state.handleStatus === 'connected') {
      this.handle.clearBeforeNext();
      this.sent = FLAT;
    } else { this.send(); }
  }
  private shapeIsCurrent(): boolean {
    return this.state.handleStatus === 'connected' && this.findOutputIsCurrent();
  }

  private findOutputIsCurrent(): boolean {
    return !this.closed && this.state.mode === 'find' && this.state.ready && this.state.active &&
      this.desired !== FLAT && Date.now() - this.lastSeen <= FIND_SETTINGS.value('HOLD_MS', this.target.id);
  }
  private shapeIsConfirmed(): boolean {
    return this.confirmedTag === this.frameTag && this.shapeIsCurrent();
  }
  private travelOutputIsAvailable(): boolean {
    return this.state.ready && this.hasTravelGrid;
  }

  private updateOutputPreview(): void {
    const current = this.state.mode === 'travel' ? this.travelOutputIsAvailable() : this.findOutputIsCurrent();
    const cells = current && this.desired !== FLAT ? encodeNewBoard(this.desired, false, false).cells : FLAT;
    if (cells !== this.state.outputCells) { this.state.outputCells = cells; }
  }

  private checkFreshness(): void {
    if (this.closed) { return; }
    const now = Date.now();
    if (this.state.mode === 'find' && this.findStartedAt >= 0 && now - this.findStartedAt >= FIND_SLOW_MS) {
      this.state.testFrame = undefined;
      this.state.findError = this.findOnly ? '寻物识别响应超时' : '寻物识别响应超时，可切回出行';
    }
    const transportIssue = this.streaming ? this.usb.transportIssue() : '';
    if (this.frameGapReported && transportIssue && this.state.cameraStatus !== 'USB 传输中断') {
      this.state.cameraStatus = 'USB 传输中断';
      this.state.cameraError = transportIssue;
    }
    if (this.streaming && (transportIssue || now - this.lastPair > FRAME_GAP_MS) && !this.frameGapReported) {
      this.frameGapReported = true;
      this.state.cameraStatus = transportIssue ? 'USB 传输中断' : this.receivedPair ? '画面中断' : '未收到首帧';
      const phase = this.receivedPair ? 'RGB-D 取帧' : 'RGB-D 首帧';
      this.state.cameraError = transportIssue || (`${phase}：3 秒内没有收到有效的彩色与深度配对` +
        (this.pairIssue ? `，${this.pairIssue}` : '') + `。${this.usb.diagText()}`);
      console.warn(`CS30 frame gap: ${this.state.cameraError} ${core.statsJson()}`);
      this.state.ready = false;
      this.state.preview = '';
      this.resetWork(true);
      this.state.sentence = CAMERA_WAIT;
      if (!this.receivedPair && !this.guardedCamera) { this.openCamera(true); }
    } else if (this.state.mode === 'find' && this.state.active && this.state.ready &&
      now - this.lastSeen > FIND_SETTINGS.value('HOLD_MS', this.target.id)) {
      this.clear();
      this.latestGuidePosition = undefined;
      if (this.lastGuidePosition !== undefined && now - this.lastSeen > 3000) {
        this.lastGuidePosition = undefined;
        this.lastGuidance = '';
        this.state.canRepeat = false;
        this.state.sentence = `暂时看不到${this.target.name}，请缓慢转动身体`;
      }
    }
    this.send();
    this.flushSpeech();
  }
  private async tick(): Promise<void> {
    if (this.closed) { return; }
    try {
      if (!this.streaming) { return; }
      if (this.usb.transportIssue()) { return; }
      const calibrationFailed = this.usb.calibrationError.length > 0;
      const finding = !calibrationFailed && this.state.mode === 'find' && this.state.active &&
        this.state.findModelReady && this.findStartedAt < 0;
      const pair = core.latestFindPair(this.pairId, calibrationFailed || (this.state.mode === 'find' && !finding));
      if (pair === undefined) { return; }
      this.pairId = pair.id;
      if (pair.ageMs > 500 || pair.jpeg.byteLength === 0) {
        this.pairIssue = pair.jpeg.byteLength === 0 ? '彩色 JPEG 为空' : `最近配对已过期（${pair.ageMs} ms）`;
        return;
      }
      // The native source publishes only complete depth frames with a matched JPEG.
      const startedAt = Date.now();
      if (!this.receivedPair) {
        console.info(`CS30 ${this.guardedCamera ? 'B' : 'A'} first RGB-D: ${startedAt - this.cameraStartAt} ms`);
      }
      this.lastPair = startedAt;
      this.receivedPair = true;
      this.pairIssue = '';
      if (this.state.preview.length === 0 || startedAt - this.lastPreview >= 400) {
        this.lastPreview = startedAt;
        this.state.preview = this.previewUrl(pair.jpeg);
      }
      if (calibrationFailed) {
        if (this.frameGapReported) {
          this.frameGapReported = false;
          this.state.cameraStatus = '标定失败';
          this.state.cameraError = this.usb.calibrationError;
          this.state.sentence = CAMERA_WAIT;
        }
        return;
      }
      if (!this.state.ready) {
        this.state.ready = true;
        this.state.cameraStatus = '已就绪';
        this.state.cameraError = '';
        this.frameGapReported = false;
        this.pendingSpeech = '';
        this.state.sentence = this.state.mode === 'travel' ? TRAVEL_WAIT :
          this.state.active ? `继续寻找${this.target.name}` : CHOOSE_PROMPT;
      }
      this.maybeAutoTalk();
      if (this.state.mode === 'travel') {
        this.updateTravel(pair.id, startedAt - pair.ageMs, this.generation);
      } else if (finding) {
        return this.processFind(pair, startedAt, this.generation);
      }
    } catch (e) {
      this.pairIssue = `读取配对失败：${(e as Error).message}`;
      console.error(`RGB-D polling: ${this.pairIssue}`);
    } finally { this.schedule(); }
  }

  private previewUrl(jpeg: ArrayBuffer): string {
    return 'data:image/jpeg;base64,' + this.base64.encodeToStringSync(new Uint8Array(jpeg));
  }

  setTestVisible(visible: boolean): void {
    this.testVisible = visible;
    if (!visible) { this.state.testFrame = undefined; }
  }

  submitTestTarget(input: string): string {
    const text = input.trim();
    if (text.length === 0) { return '请输入要找的物品'; }
    const target = FIND_TARGETS.find((item: FindTarget) => item.aliases.includes(text));
    if (target === undefined) { return `支持${FIND_TARGETS.map((item: FindTarget) => item.name).join('、')}`; }
    if (!this.state.ready || !this.state.findModelReady || this.closed) { return '请等待相机和模型就绪'; }
    this.selectMode('find', false);
    this.chooseTarget(target.id);
    return '';
  }

  private async processFind(pair: FindPair, startedAt: number, version: number): Promise<void> {
    this.findStartedAt = startedAt;
    let testResult: FindDetection[] | undefined = undefined;
    let locatedBox: FindDetection | undefined = undefined;
    let location = '';
    let position: Position | undefined = undefined;
    let depthUnavailable = false;
    try {
      const result = await this.detector.run(pair.jpeg, this.target.id);
      if (!this.closed) { this.state.findError = ''; }
      if (this.closed || version !== this.generation) { return; }
      if (Date.now()-startedAt+pair.ageMs>FIND_SETTINGS.value('HOLD_MS',this.target.id)) { this.miss(); return; }
      if (this.testVisible) { testResult = result.boxes; }
      let box: FindDetection | undefined = undefined;
      const expired=Date.now()-this.lastSeen>FIND_SETTINGS.value('HOLD_MS',this.target.id);
      if (this.locked && expired) { this.locked=false; this.previous=undefined; this.history=[]; this.resetShape=true; }
      const previous = this.previous;
      if (this.locked && previous!==undefined) {
        let best=0.15;
        for (const candidate of result.boxes) {
          const score=overlap(previous,candidate);
          if (score>best) { best=score; box=candidate; }
        }
        if (box===undefined) { this.miss(); return; }
      } else {
        // FindDetector returns candidates in descending confidence order.
        for (const candidate of result.boxes) {
          if (previous!==undefined && this.history.some((v: number) => v===1) && overlap(previous,candidate)<=.15) { continue; }
          const p=JSON.parse(core.locateFind(pair.id,candidate.x0,candidate.y0,candidate.x1,candidate.y1,
            result.rgba,FIND_CELL_METERS,FIND_AUTO_FINE,this.target.contactOnly,this.target.id,false,false)) as Position;
          if (p.ok) { box = candidate; depthUnavailable = false; break; }
          depthUnavailable = true;
        }
        if (box===undefined) { this.miss(); return; }
        this.history.push(1);
        while (this.history.length>FIND_SETTINGS.value('CONFIRM_WINDOW',this.target.id)) { this.history.shift(); }
        this.previous=box;
        if (this.history.filter((v: number) => v===1).length < FIND_SETTINGS.value('CONFIRM_HITS',this.target.id)) { return; }
        this.locked=true;
      }
      this.previous=box;
      const p = JSON.parse(core.locateFind(pair.id,box.x0,box.y0,box.x1,box.y1,
        result.rgba,FIND_CELL_METERS,FIND_AUTO_FINE,this.target.contactOnly,this.target.id,true,this.resetShape)) as Position;
      if (!p.ok) { depthUnavailable = true; this.miss(); return; }
      if (testResult !== undefined) {
        locatedBox = box;
        position = p;
        const hint = this.approachHint(p);
        location = `${this.direction(p.bearing)} · ${p.distance.toFixed(2)} m` +
          (hint.length > 0 ? ` · ${hint}` : '');
      }
      this.resetShape=false;
      this.lastSeen = Date.now();
      const cells = p.near && p.shape_ready && p.cells.includes('1') ? p.cells : FLAT;
      if (!this.findOnly) {
        if (cells === FLAT) { this.clear(); }
        else { this.setCells(cells); }
        this.guide(p);
      }
    } catch (e) {
      if (!this.closed && version === this.generation) {
        this.state.findError = `寻物识别失败：${(e as Error).message}`;
        if (this.state.active) { this.miss(); }
        console.error(`find pipeline: ${(e as Error).message}`);
      }
    } finally {
      this.findStartedAt = -1;
      if (!this.closed && version === this.generation && this.testVisible) {
        this.state.testFrame = testResult === undefined ? undefined :
          { image: this.previewUrl(pair.jpeg), boxes: testResult, target: this.target.name,
            locatedBox, location, position, depthUnavailable };
      }
      if (!this.closed && version !== this.generation) { this.state.findError = ''; }
    }
  }

  private setCells(cells: string): void {
    if (cells === this.desired) { return; }
    this.frameTag++;
    this.desired = cells;
    this.send();
  }

  private async updateTravel(id: number, exposure: number, version: number): Promise<void> {
    const submittedAt = Date.now();
    const process = !this.travelPending && submittedAt >= this.nextTravel;
    let started = false;
    try {
      const result = core.travelDepth(id, process);
      if (result === undefined) { return; }
      started = true;
      this.travelPending = true;
      this.nextTravel = Date.now() + TRAVEL_PERIOD_MS;
      const grid = await result;
      if (this.closed || version !== this.generation) { return; }
      const completedAt = Date.now();
      if (completedAt - exposure > TRAVEL_RESULT_AGE_MS) {
        console.warn(`travel timeout: frame=${id} ageAtSubmitMs=${Math.round(submittedAt - exposure)} ` +
          `submitToResultMs=${completedAt - submittedAt}`);
        this.state.sentence = TRAVEL_WAIT;
        return;
      }
      if (grid.error.length > 0 || !/^[01]{54}$/.test(grid.cells)) {
        console.warn(`travel frame=${id}: ${grid.error || '出行点阵数据不完整'}`);
        this.state.sentence = TRAVEL_WAIT;
        return;
      }
      this.hasTravelGrid = true;
      this.setCells(grid.cells);
      this.state.sentence = TRAVEL_READY;
    } catch (e) {
      if (!this.closed && version === this.generation) {
        console.warn(`travel frame=${id}: ${(e as Error).message}`);
        this.state.sentence = TRAVEL_WAIT;
      }
    } finally {
      if (started) { this.travelPending = false; }
    }
  }

  private direction(bearing: number): string {
    return Math.abs(bearing) < 10 ? '正前方' : (bearing < 0 ? '左前方' : '右前方');
  }

  private approachHint(p: Position): string {
    if (p.near) { return ''; }
    if (p.x < -0.4 || p.bearing <= -10) { return '请向左对准'; }
    if (p.x > 0.4 || p.bearing >= 10) { return '请向右对准'; }
    return '请向前靠近';
  }

  private guide(p: Position): void {
    this.latestGuidePosition = p;
    this.flushSpeech();
  }

  private presentLatestDirection(): boolean {
    const p = this.latestGuidePosition;
    const now = Date.now();
    if (p === undefined || now - this.lastSeen > FIND_SETTINGS.value('HOLD_MS', this.target.id)) { return false; }
    const previous = this.lastGuidePosition;
    if (previous !== undefined) {
      const moved = this.approachHint(p) !== this.approachHint(previous) || Math.abs(p.distance - previous.distance) >= 0.25 ||
        (this.direction(p.bearing) !== this.direction(previous.bearing) && Math.abs(p.bearing - previous.bearing) >= 10);
      if (!moved || now - this.lastGuideTime < FIND_GUIDANCE_INTERVAL_MS) { return false; }
    }
    this.lastGuidePosition = p;
    this.lastGuideTime = now;
    const hint = this.approachHint(p);
    this.present(`${this.target.name}在${this.direction(p.bearing)}，约${p.distance.toFixed(1)}米` +
      (hint.length > 0 ? `，${hint}` : ''), true);
    return true;
  }

  private miss(): void {
    this.history.push(0);
    while(this.history.length>FIND_SETTINGS.value('CONFIRM_WINDOW',this.target.id)) { this.history.shift(); }
    if (!this.locked && !this.history.some((v: number) => v===1)) { this.previous=undefined; }
    if (this.locked && Date.now()-this.lastSeen>FIND_SETTINGS.value('HOLD_MS',this.target.id)) { this.locked=false;this.resetShape=true;this.history=[];this.previous=undefined; }
    if (Date.now()-this.lastSeen>FIND_SETTINGS.value('HOLD_MS',this.target.id)) { this.clear(); }
  }

  private maybeAutoTalk(): void {
    if (this.autoTalk && this.state.findModelReady && this.state.ready && this.state.voiceReady &&
      Date.now() - this.lastPair <= 500) { this.talk(); }
  }

  talk(): void {
    if (this.state.mode !== 'find' || !this.state.findModelReady || !this.state.voiceReady || !this.state.ready ||
      this.state.voicePending || this.closed) { return; }
    this.autoTalk = false;
    this.state.voiceNotice = '';
    this.state.voicePending = true;
    this.pendingSpeech = '';
    this.speech.stop();
    this.beginListening();
  }

  private async beginListening(): Promise<void> {
    const version = ++this.listenVersion;
    try {
      const text = await this.speech.listen(() => {
        if (version === this.listenVersion && !this.closed) { this.state.listening = true; }
      });
      if (version !== this.listenVersion || this.closed) { return; }
      this.state.listening = false;
      this.state.voicePending = false;
      if (/结束|取消|不找|(?:别|不要|不用|停止)(?:再)?找/.test(text)) { this.end(); return; }
      if (text.includes('再说一遍')) { this.repeat(); this.flushSpeech(); return; }
      const target = FIND_TARGETS.find((t: FindTarget) => t.aliases.some((a: string) => text.includes(a)));
      if (target !== undefined) { this.chooseTarget(target.id); return; }
      this.voiceFailure(text.length === 0 ? '没有听清，可以重试或直接选物品' : '请说物品名称，或直接选物品');
    } catch (e) {
      if (version === this.listenVersion && !this.closed) { this.voiceFailure((e as Error).message); }
    }
  }

  private voiceFailure(message: string): void {
    this.state.voicePending = false;
    this.state.listening = false;
    this.state.voiceNotice = message;
    this.state.sentence = message;
  }

  private resetWork(ordered: boolean = false): void {
    this.generation++;
    this.state.testFrame = undefined;
    this.listenVersion++;
    if (!this.findOnly) {
      this.speech.cancelListen();
      this.speech.stop();
      core.resetTravelHistory();
    }
    this.state.voicePending = false;
    this.state.listening = false;
    this.pendingSpeech = '';
    this.latestGuidePosition = undefined;
    this.lastGuidance = '';
    this.state.canRepeat = false;
    this.lastGuidePosition = undefined;
    this.lastSeen = 0;
    this.locked = false;
    this.resetShape = true;
    this.history = [];
    this.previous = undefined;
    this.nextTravel = 0;
    this.hasTravelGrid = false;
    this.clear(ordered);
  }

  selectMode(mode: DemoMode, autoListen: boolean = true): void {
    if (this.closed || mode === this.state.mode || (this.findOnly && mode === 'travel')) { return; }
    this.resetWork(true);
    this.state.mode = mode;
    this.state.active = false;
    this.state.targetId = -1;
    if (this.state.voiceReady) { this.state.voiceNotice = ''; }
    this.autoTalk = mode === 'find' && autoListen;
    this.state.sentence = !this.state.ready ? CAMERA_WAIT : mode === 'travel' ? TRAVEL_WAIT : CHOOSE_PROMPT;
    this.maybeAutoTalk();
  }

  chooseTarget(id: number): void {
    if (this.state.mode !== 'find' || !this.state.findModelReady || !this.state.ready || this.closed) { return; }
    const target = FIND_TARGETS.find((item: FindTarget) => item.id === id);
    if (target === undefined) { return; }
    this.autoTalk = false;
    this.resetWork();
    if (this.state.voiceReady) { this.state.voiceNotice = ''; }
    this.target = target;
    this.state.targetId = id;
    this.state.active = true;
    this.state.sentence = `正在找${target.name}`;
  }

  end(): void {
    if (this.closed || this.state.mode !== 'find') { return; }
    this.autoTalk = false;
    this.resetWork();
    this.state.active = false;
    this.state.targetId = -1;
    this.state.sentence = '已结束寻物';
  }

  repeat(): void {
    if (!this.state.canRepeat || this.state.voicePending || this.closed) { return; }
    const text = this.nearAnnounced && this.shapeIsConfirmed() ? SHAPE_GUIDANCE : this.lastGuidance;
    this.announce(text);
  }

  async reconnect(): Promise<void> {
    if (this.state.preparing || this.closed) { return; }
    if (!this.initialized && this.context !== undefined) {
      await this.start(this.context); return;
    }
    if (!this.findOnly) {
      if (this.state.handleStatus === 'connecting' && !this.handle.gattConnected) { this.handle.disconnect(); }
      if (this.state.handleStatus === 'disconnected') {
        this.checkBluetoothPermission();
        this.connectHandle();
      }
    }
    if (!this.streaming || this.frameGapReported || this.usb.calibrationError) {
      this.resetWork();
      await this.openCamera();
    }
  }

  close(): void {
    if (this.closed) { return; }
    this.closed = true;
    const subscriber = this.usbAttachSubscriber;
    this.usbAttachSubscriber = undefined;
    if (subscriber !== undefined) {
      try { commonEventManager.unsubscribe(subscriber); }
      catch (e) { console.warn(`CS30 USB attach unsubscribe: ${(e as Error).message}`); }
    }
    if (this.permissionTimer >= 0) { clearTimeout(this.permissionTimer); }
    this.resetWork();
    if (this.timer>=0) { clearTimeout(this.timer); } if (this.watchdog>=0) { clearInterval(this.watchdog); }
    if (this.outputPreviewTimer >= 0) { clearInterval(this.outputPreviewTimer); }
    if (!this.findOnly) {
      this.speech.close();
      this.handle.disconnectAfterClear();
    }
    if (!this.state.preparing) {
      this.usb.stop().catch((e: BusinessError) => console.warn(`CS30 cleanup failed: ${e.message}`));
    }
  }
}
