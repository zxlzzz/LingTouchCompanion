/**
 * 平板一次测全（11/11，平板要借走前跑一遍）：把后面寻物、出行要用到的平板能力都试一下，结果记到
 * 屏幕和 files/probe/probe_log.txt，数据文件也在 files/probe/，最后「打包导出」。
 * 这是测试页，不进比赛交的包：用完把 EntryAbility 里的启动页改回去。
 */
import { abilityAccessCtrl, common, Permissions } from '@kit.AbilityKit';
import { router, window } from '@kit.ArkUI';
import core from 'libentry.so';
import { Cs30Usb } from '../usb/Cs30Usb';
import { HandleCallbacks, HandleLink, HandleState } from '../device/HandleLink';
import { encodeNewBoard } from '../device/NewBoardFrame';
import { startKeepAlive, stopKeepAlive } from '../common/KeepAlive';
import { errText, ProbeLog, sleepMs } from '../probe/ProbeLog';
import { exportAll, powerText, probeLocation, probeNetwork, probeSystem, probeVibrate } from '../probe/ProbeMisc';
import { listenOnce, probeTalkOver, probeTts, speakOnce } from '../probe/ProbeSpeech';
import { probeImu } from '../probe/ProbeBle';
import { decodeJpeg, findModels, loadModel, LoadedModel, NamedModel, probeModel, runOnce, toTensor } from '../probe/ProbeModel';

interface Stats {
  transfers: number;
  packets: number;
  empty_packets: number;
  packet_errors: number;
  bad_header: number;
  uvc_errors: number;
  frames: number;
  incomplete: number;
  overflow: number;
  frames_processed: number;
  frames_dropped_busy: number;
  last_process_ms: number;
  color_frames: number;
  color_bad: number;
  last_color_bytes: number;
}

interface Grid {
  status: string;
  failure: string;
  cells: string | null;
}

class Counters {
  running: boolean = false;
  infer: number = 0;
  inferMs: number = 0;
  decodeMs: number = 0;
  handleDone: number = 0;
  handleTimeout: number = 0;
  handleSentAt: number = 0;
  handleLatencyMs: number = 0;
}

const usb = new Cs30Usb();
const callbacks = new HandleCallbacks();
const handle = new HandleLink(callbacks);
const log = new ProbeLog();
const counters = new Counters();

function stats(): Stats {
  return JSON.parse(core.statsJson()) as Stats;
}

function rowFrame(row: number): Uint8Array {
  let cells = '';
  for (let r = 0; r < 6; r++) {
    cells += r === row ? '111111111' : '000000000';
  }
  return encodeNewBoard(cells, false).bytes;
}

@Entry
@Component
struct Probe {
  @State logText: string = '';
  @State busy: string = '';
  @State handleText: string = '手柄：未连接';

  aboutToAppear(): void {
    const ctx = this.context();
    log.open(ctx.filesDir);
    log.onChange = () => {
      this.logText = log.tail(150);
    };
    const err: string = core.init();
    log.add(err ? `核心初始化失败：${err}` : '核心初始化好了');
    callbacks.onState = (s: HandleState) => {
      this.handleText = `手柄：${s}`;
      log.add(`手柄状态 ${s}${handle.lastError ? '，' + handle.lastError : ''}`);
    };
    callbacks.onFrameDone = (shown: boolean) => {
      if (shown) {
        counters.handleDone++;
        counters.handleLatencyMs += Date.now() - counters.handleSentAt;
      } else {
        counters.handleTimeout++;
      }
    };
    callbacks.onButton = () => {
      log.add('手柄：收到按键');
    };
    this.requestPermissions();
    window.getLastWindow(ctx).then((w: window.Window) => {
      w.setWindowKeepScreenOn(true);
    }).catch((e: Error) => {
      log.add(`保持亮屏失败：${e.message}`);
    });
  }

  private context(): common.UIAbilityContext {
    return getContext(this) as common.UIAbilityContext;
  }

  private async requestPermissions(): Promise<void> {
    const perms: Permissions[] = [
      'ohos.permission.ACCESS_BLUETOOTH',
      'ohos.permission.APPROXIMATELY_LOCATION',
      'ohos.permission.LOCATION',
      'ohos.permission.MICROPHONE'
    ];
    try {
      const r = await abilityAccessCtrl.createAtManager().requestPermissionsFromUser(this.context(), perms);
      log.add(`权限结果（0 是给了）：${r.permissions.join(',')} → ${r.authResults.join(',')}`);
    } catch (e) {
      log.add(`申请权限失败：${errText(e as Object)}`);
    }
  }

  /** 跑一项：同一时间只跑一项，出错不影响别的 */
  private async run(name: string, job: () => Promise<void>): Promise<void> {
    if (this.busy !== '') {
      log.add(`「${this.busy}」还在跑，先等它完`);
      return;
    }
    this.busy = name;
    log.add(`---- ${name} 开始 ----`);
    try {
      await job();
    } catch (e) {
      log.add(`${name} 抛错：${errText(e as Object)} ${(e as Error).message ?? ''}`);
    }
    log.add(`---- ${name} 结束 ----`);
    this.busy = '';
  }

  // ───────── 相机 ─────────

  private async openStream(color: boolean, viaFd: boolean): Promise<boolean> {
    core.setColorEnabled(color);
    usb.resetDiag();
    const t = Date.now();
    const err = viaFd ? await usb.startViaFd() : await usb.startSubmitTransfer();
    if (err) {
      log.add(`开流失败（${color ? '深度+彩色' : '只深度'}，${viaFd ? 'fd+libusb' : 'usbSubmitTransfer'}）：${err}`);
      return false;
    }
    log.add(`开流成功（${color ? '深度+彩色' : '只深度'}，${viaFd ? 'fd+libusb' : 'usbSubmitTransfer'}），${Date.now() - t} ms：${usb.status}`);
    return true;
  }

  private async watch(seconds: number): Promise<void> {
    let prev = stats();
    for (let s = 1; s <= seconds; s++) {
      await sleepMs(1000);
      const st = stats();
      log.add(`第 ${s} 秒：拼帧 +${st.frames - prev.frames}，算完 +${st.frames_processed - prev.frames_processed}，` +
        `彩色 +${st.color_frames - prev.color_frames}（坏 +${st.color_bad - prev.color_bad}，${st.last_color_bytes} 字节），` +
        `不完整 +${st.incomplete - prev.incomplete}，超长 +${st.overflow - prev.overflow}，` +
        `包错误 +${st.packet_errors - prev.packet_errors}，UVC 错 +${st.uvc_errors - prev.uvc_errors}，` +
        `空包 +${st.empty_packets - prev.empty_packets}，非空包 +${st.packets - prev.packets}，上帧计算 ${st.last_process_ms} ms`);
      prev = st;
    }
    log.add(`诊断：回调 ${usb.callbacks}，回调错误 ${usb.callbackErrors}，${usb.diagText()}`);
    const g = JSON.parse(core.gridJson()) as Grid;
    log.add(`栅格 ${g.status} ${g.failure} ${g.cells ?? ''}`);
    log.add(core.deviceSummary());
  }

  private async cameraAll(): Promise<void> {
    log.add(usb.describeDevices());
    if (await this.openStream(false, false)) {
      await this.watch(8);
      const e1: string = core.saveLatestFrame(`${log.dir}/depth_only.bin`);
      log.add(e1 ? `存深度帧失败：${e1}` : '存了 depth_only.bin');
      log.add(core.planeCheck());
    }
    await usb.stop();
    if (await this.openStream(true, false)) {
      await this.watch(8);
      for (let i = 0; i < 2; i++) {
        const e2: string = core.saveColorPair(`${log.dir}/cam_pair_${i}`);
        log.add(e2 ? `存彩色+深度失败：${e2}` : `存了 cam_pair_${i}.jpg / .depth.raw`);
        await sleepMs(500);
      }
    }
    await usb.stop();
    for (let i = 1; i <= 3; i++) {
      log.add(`重开第 ${i} 次`);
      if (await this.openStream(true, false)) {
        await this.watch(3);
      }
      await usb.stop();
    }
    log.add('下面试备选取流路径（fd + libusb）');
    if (await this.openStream(false, true)) {
      await this.watch(6);
    }
    await usb.stop();
    if (await this.openStream(true, true)) {
      await this.watch(6);
    }
    await usb.stop();
    log.add(`相机测完后 ${powerText()}`);
  }

  /** 开彩色流抓一张 JPEG；没相机返回 undefined。keepOpen 时不关流。 */
  private async grabJpeg(keepOpen: boolean): Promise<ArrayBuffer | undefined> {
    if (usb.path === '') {
      if (!await this.openStream(true, false)) {
        return undefined;
      }
    }
    let jpeg: ArrayBuffer | undefined = undefined;
    for (let i = 0; i < 60 && jpeg === undefined; i++) {
      await sleepMs(100);
      jpeg = core.latestColorJpeg();
    }
    if (!keepOpen) {
      await usb.stop();
    }
    if (jpeg === undefined) {
      log.add('6 秒没等到彩色帧');
    } else {
      log.writeBytes('cam_input.jpg', jpeg);
      log.add(`抓到一张彩色 ${jpeg.byteLength} 字节，存成 cam_input.jpg`);
    }
    return jpeg;
  }

  // ───────── 模型 ─────────

  private async modelsAll(): Promise<void> {
    const models: NamedModel[] = findModels(log, this.context());
    const jpeg = await this.grabJpeg(false);
    if (jpeg !== undefined) {
      try {
        const full = await decodeJpeg(jpeg, 640, 480);
        log.add(`原尺寸解码 640×480：解 ${full.decodeMs} ms，取像素 ${full.readMs} ms，${full.note}`);
      } catch (e) {
        log.add(`原尺寸解码失败：${errText(e as Object)}`);
      }
    }
    for (const m of models) {
      await probeModel(log, m, jpeg);
      await probeModel(log, m, undefined);
      log.add(powerText());
    }
  }

  // ───────── 手柄 ─────────

  private async handleSweep(): Promise<void> {
    if (handle.state !== 'connected') {
      log.add('手柄没连上，先点「连手柄」等它显示 connected');
      return;
    }
    counters.handleDone = 0;
    counters.handleTimeout = 0;
    counters.handleLatencyMs = 0;
    for (let i = 0; i < 24; i++) {
      counters.handleSentAt = Date.now();
      const err = handle.show(rowFrame(i % 6));
      if (err) {
        log.add(`发帧失败：${err}`);
      }
      await sleepMs(500);
    }
    await sleepMs(1500);
    const avg = counters.handleDone > 0 ? (counters.handleLatencyMs / counters.handleDone).toFixed(0) : '—';
    log.add(`手柄扫行：发 24 帧（每 0.5 秒一行，从远到近循环），确认刷新 ${counters.handleDone}，超时 ${counters.handleTimeout}，平均确认用时 ${avg} ms`);
  }

  // ───────── 合起来跑 ─────────

  private async inferLoop(lm: LoadedModel): Promise<void> {
    while (counters.running) {
      const jpeg: ArrayBuffer | undefined = core.latestColorJpeg();
      if (jpeg === undefined) {
        await sleepMs(20);
        continue;
      }
      try {
        const d = await decodeJpeg(jpeg, lm.width, lm.height);
        const r = await runOnce(log, lm, toTensor(d, lm.nchw), '');
        counters.infer++;
        counters.inferMs += r.ms;
        counters.decodeMs += d.decodeMs + d.readMs;
      } catch (e) {
        log.add(`合跑：推理一轮出错 ${errText(e as Object)}`);
        await sleepMs(500);
      }
    }
  }

  private async combined(seconds: number): Promise<void> {
    const ctx = this.context();
    const ka = await startKeepAlive(ctx);
    log.add(ka ? `长时任务没申请到：${ka}` : '长时任务已申请');
    let lm: LoadedModel | undefined = undefined;
    for (const m of findModels(log, ctx)) {
      lm = await loadModel(log, m, 'cpu', 2);
      if (lm !== undefined && lm.width > 0) {
        break;
      }
      lm = undefined;
    }
    if (!await this.openStream(true, false)) {
      await stopKeepAlive(ctx);
      return;
    }
    counters.running = true;
    counters.infer = 0;
    counters.inferMs = 0;
    counters.decodeMs = 0;
    counters.handleDone = 0;
    counters.handleTimeout = 0;
    if (lm !== undefined) {
      this.inferLoop(lm);
    } else {
      log.add('合跑：没有能加载的模型，这次不带识别');
    }
    let prev = stats();
    let prevInfer = 0;
    let prevDone = 0;
    let last = Date.now();
    for (let s = 1; s <= seconds; s++) {
      await sleepMs(1000);
      const now = Date.now();
      const st = stats();
      if (s % 2 === 0 && handle.state === 'connected') {
        const g = JSON.parse(core.gridJson()) as Grid;
        counters.handleSentAt = now;
        handle.show(g.cells !== null && g.cells.length >= 54 ? encodeNewBoard(g.cells, false).bytes : rowFrame((s / 2) % 6));
      }
      if (s % 6 === 0) {
        speakOnce(log, '杯子在右前方，约一米五', true);
      }
      const n = counters.infer - prevInfer;
      log.add(`合跑 ${s}（距上次 ${now - last} ms）：算完 +${st.frames_processed - prev.frames_processed}，彩色 +${st.color_frames - prev.color_frames}，` +
        `识别 +${n}（累计平均 推理 ${counters.infer > 0 ? (counters.inferMs / counters.infer).toFixed(0) : '—'} ms，` +
        `解码 ${counters.infer > 0 ? (counters.decodeMs / counters.infer).toFixed(0) : '—'} ms），` +
        `手柄确认 +${counters.handleDone - prevDone}，不完整 +${st.incomplete - prev.incomplete}，回调错误 ${usb.callbackErrors}，` +
        `上帧计算 ${st.last_process_ms} ms；${s % 5 === 0 ? powerText() : ''}`);
      prev = st;
      prevInfer = counters.infer;
      prevDone = counters.handleDone;
      last = now;
    }
    counters.running = false;
    await sleepMs(500);
    await usb.stop();
    await stopKeepAlive(ctx);
    log.add(`合跑结束：手柄超时 ${counters.handleTimeout}；${powerText()}`);
  }

  // ───────── 录一段 ─────────

  private async record(label: string): Promise<void> {
    if (!await this.openStream(true, false)) {
      return;
    }
    await speakOnce(log, '开始录', true);
    for (let i = 0; i < 24; i++) {
      await sleepMs(500);
      const e: string = core.saveColorPair(`${log.dir}/scene_${label}_${i < 10 ? '0' : ''}${i}`);
      const g = JSON.parse(core.gridJson()) as Grid;
      log.add(`录 ${label} ${i}：${e ? e : '存了'}；栅格 ${g.status} ${g.failure} ${g.cells ?? ''}`);
    }
    await usb.stop();
    await speakOnce(log, '录完了', true);
  }

  // ───────── 不用人动手的全部 ─────────

  private async autoAll(): Promise<void> {
    probeSystem(log);
    await this.cameraAll();
    await this.modelsAll();
    await probeNetwork(log);
    await probeLocation(log);
    await probeVibrate(log);
    await probeImu(log);
    await probeTts(log);
    log.add(powerText());
  }

  @Builder
  btn(label: string, action: () => void) {
    Button(label)
      .fontSize(15)
      .height(44)
      .margin(4)
      .onClick(action)
  }

  build() {
    Column() {
      Text(`灵触 · 平板一次测全    ${this.busy === '' ? '空闲' : '正在跑：' + this.busy}    ${this.handleText}`)
        .fontSize(16)
        .margin(8)
      Flex({ wrap: FlexWrap.Wrap }) {
        this.btn('① 自动全测（插好相机，IMU 开机）', () => {
          this.run('自动全测', () => this.autoAll());
        })
        this.btn('② 连手柄', () => {
          handle.scanAndConnect();
        })
        this.btn('③ 手柄扫行', () => {
          this.run('手柄扫行', () => this.handleSweep());
        })
        this.btn('④ 听一句（说：找杯子）', () => {
          this.run('听一句', async () => {
            await listenOnce(log, 'short', 8000);
          });
        })
        this.btn('⑤ 连续听 15 秒（说两句，中间停两秒）', () => {
          this.run('连续听', async () => {
            await listenOnce(log, 'long', 15000);
          });
        })
        this.btn('⑥ 边播边听（别说话）', () => {
          this.run('边播边听', () => probeTalkOver(log));
        })
        this.btn('⑦ 合起来跑 90 秒（中途锁屏 20 秒再解锁）', () => {
          this.run('合起来跑', () => this.combined(90));
        })
        this.btn('⑧ 录：戴着看地面走', () => {
          this.run('录地面', () => this.record('floor'));
        })
        this.btn('⑨ 录：桌上的杯子，从远走到跟前', () => {
          this.run('录杯子', () => this.record('cup'));
        })
        this.btn('⑩ 打包导出', () => {
          this.run('打包导出', () => exportAll(log, this.context()));
        })
        this.btn('单项：系统信息', () => {
          probeSystem(log);
        })
        this.btn('单项：相机', () => {
          this.run('相机', () => this.cameraAll());
        })
        this.btn('单项：模型', () => {
          this.run('模型', () => this.modelsAll());
        })
        this.btn('单项：播报', () => {
          this.run('播报', () => probeTts(log));
        })
        this.btn('单项：IMU 和蓝牙扫描', () => {
          this.run('IMU', () => probeImu(log));
        })
        this.btn('单项：联网', () => {
          this.run('联网', () => probeNetwork(log));
        })
        this.btn('单项：定位', () => {
          this.run('定位', () => probeLocation(log));
        })
        this.btn('单项：震动', () => {
          this.run('震动', () => probeVibrate(log));
        })
        this.btn('看新界面', () => {
          router.pushUrl({ url: 'pages/Home' });
        })
        this.btn('看旧测试页', () => {
          router.pushUrl({ url: 'pages/Index' });
        })
      }
      Scroll() {
        Text(this.logText)
          .fontSize(12)
          .fontFamily('monospace')
          .width('100%')
          .copyOption(CopyOptions.LocalDevice)
      }
      .layoutWeight(1)
      .align(Alignment.TopStart)
      .padding(8)
    }
    .width('100%')
    .height('100%')
    .alignItems(HorizontalAlign.Start)
  }
}
