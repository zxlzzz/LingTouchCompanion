/**
 * 骨架界面：USB 授权 → 打开 CS30 → 核心开流 → 读屏可读的 9×6 栅格 → BLE 写一帧到手柄；长时任务。
 * 界面不放假数据：没连设备显示「未连接」，拿不到的值不显示。
 */
import { abilityAccessCtrl, common, Permissions } from '@kit.AbilityKit';
import { fileIo as fs, picker } from '@kit.CoreFileKit';
import { image } from '@kit.ImageKit';
import core from 'libentry.so';
import { cs30Usb } from '../usb/Cs30Usb';
import { HandleCallbacks, HandleLink, HandleState } from '../device/HandleLink';
import { WitImuLink } from '../device/WitImuLink';
import { startKeepAlive, stopKeepAlive } from '../common/KeepAlive';
import { CameraPreview, PreviewImages } from '../camera/CameraPreview';

interface RotationAngles {
  yaw_right_deg: number;
  pitch_down_deg: number;
  roll_clockwise_deg: number;
}
interface RotationReading {
  status: string;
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
  error?: string;
  digest?: string;
  status: string;
  failure: string;
  frame_id: number | null;
  cells: string | null;
  ground: GroundJson;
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

@Entry
@Component
struct Index {
  @State coreError: string = '';
  @State cameraText: string = '相机：未连接';
  @State gridStatus: string = '栅格：未连接';
  @State rows: GridRow[] = [];
  @State handleText: string = '手柄：未连接';
  @State mountMatrix: string = '';
  @State rotationText: string = '等待深度帧';
  @State rotationMessage: string = '';
  @State rotationRecording: boolean = false;
  @State rotationFile: string = '';
  private activeLog: string = '';
  @State imuText: string = 'IMU：未连接';
  @State policy: number = POLICY_UNSET;
  @State sendText: string = '';
  @State continuous: boolean = false;
  @State keepAlive: boolean = false;
  @State planeText: string = '';
  @State detailText: string = '';
  @State groundDetail: string = '';
  @State previewText: string = '尚无相机画面';
  @State previewProgress: string = '';
  @State colorPreview: image.PixelMap | undefined = undefined;
  @State depthPreview: image.PixelMap | undefined = undefined;
  private preview: CameraPreview = new CameraPreview((images: PreviewImages | undefined, message: string) => {
    this.colorPreview = images?.color;
    this.depthPreview = images?.depth;
    this.previewText = message;
  });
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

  aboutToAppear(): void {
    this.coreError = core.init();
    if (!this.coreError) {
      this.policy = core.configUnknownPolicy();  // 0 = 待 Hsinlung 定，不预选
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
      this.sendText = '手柄：按键扫描请求（0x04）';
    };
    this.requestPermissions();
    this.startPolling();
  }

  aboutToDisappear(): void {
    this.finishRotationLog();
    this.preview.stop();
    imu.disconnect();
    this.stopPolling();
  }

  onPageShow(): void {
    this.preview.start();
    this.startPolling();
  }

  onPageHide(): void {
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
      'ohos.permission.APPROXIMATELY_LOCATION',
      'ohos.permission.LOCATION'
    ];
    try {
      await abilityAccessCtrl.createAtManager().requestPermissionsFromUser(this.context(), perms);
    } catch (e) {
      this.detailText = `申请权限失败：${JSON.stringify(e)}`;
    }
  }

  private sendLatest(): string {
    if (this.coreError) {
      return this.coreError;
    }
    if (this.policy === POLICY_UNSET) {
      return '状态 2 的触点表示还没选（平或凸），不能发帧';
    }
    const frame = core.encodeLatest(this.policy);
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

  private applyMount(): void {
    const parts = this.mountMatrix.trim().split(/[,，\s]+/);
    const values = parts.map((part: string) => Number(part));
    if (parts.length !== 9 || parts.some((part: string) => part.length === 0) ||
        values.some((value: number) => !Number.isFinite(value))) {
      this.rotationMessage = '请按行输入 9 个有限数值';
      return;
    }
    this.rotationMessage = core.configureRotation(values) || '已应用安装方向，请重新设置参考姿态';
  }

  private beginRotationLog(): void {
    const path = this.context().filesDir + '/rotation-' + Date.now() + '.jsonl';
    const error = core.startRotationLog(path);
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
    const error = core.stopRotationLog();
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
    const refreshAt = Date.now();
    if (this.lastRefreshAt !== 0) {
      this.maxRefreshLagMs = Math.max(this.maxRefreshLagMs, refreshAt - this.lastRefreshAt - POLL_MS);
    }
    this.lastRefreshAt = refreshAt;
    if (this.coreError) {
      this.gridStatus = `核心初始化失败：${this.coreError}`;
      return;
    }
    this.cameraText = `相机：${usb.status}`;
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
    }
    const sample = core.latestImu();
    this.imuText = sample ? `IMU：${imu.state}\n${sample}` : `IMU：${imu.state}`;
    const g = JSON.parse(core.gridJson()) as GridJson;
    if (g.status === 'ok') {
      this.gridStatus = '栅格：正常';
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
        `地面估计：离地 ${(g.ground.height_m ?? 0).toFixed(2)} m，俯仰 ${(g.ground.pitch_deg ?? 0).toFixed(0)}°` :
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
    const capture = core.cameraStatus();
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
    lines.push(`已发帧 ${this.framesSent}，手柄确认刷新 ${handle.framesShown}`);
    lines.push(usb.diagnostics);
    this.detailText = lines.join('\n');
  }

  build() {
    Scroll() {
      Column({ space: 8 }) {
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
          await usb.stop();
        })

        Row({ space: 8 }) {
          Column({ space: 4 }) {
            Text('彩色画面').fontSize(13)
            if (this.colorPreview !== undefined) {
              Image(this.colorPreview)
                .width('100%').height(160).objectFit(ImageFit.Contain).backgroundColor('#111111')
                .accessibilityText('CS30 彩色实时画面')
                .onComplete(() => this.preview.colorDisplayed())
                .onError(() => this.preview.colorDisplayed())
            } else {
              Text('等待彩色画面').fontSize(13).width('100%').height(160)
            }
          }.layoutWeight(1)
          Column({ space: 4 }) {
            Text('深度画面').fontSize(13)
            if (this.depthPreview !== undefined) {
              Image(this.depthPreview)
                .width('100%').height(160).objectFit(ImageFit.Contain).backgroundColor('#111111')
                .accessibilityText('CS30 深度实时画面，近亮远暗，黑色表示没有有效距离')
                .onComplete(() => this.preview.depthDisplayed())
                .onError(() => this.preview.depthDisplayed())
            } else {
              Text('等待深度画面').fontSize(13).width('100%').height(160)
            }
          }.layoutWeight(1)
        }.width('100%')
        Text(`${this.previewText}；深度 0.1～5 m，近亮远暗，黑色为无效`).fontSize(12)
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
        TextInput({ text: this.mountMatrix, placeholder: '安装矩阵 C，按行输入 9 个数' })
          .onChange((value: string) => { this.mountMatrix = value; })
        Button('确认并应用安装方向').onClick(() => this.applyMount())
        Text(this.rotationText)
        Button('将当前姿态设为参考').onClick(() => {
          this.rotationMessage = core.referenceRotation() || '参考姿态已设置';
        })
        Button(this.rotationRecording ? '结束记录' : '开始记录').onClick(() => {
          if (this.rotationRecording) this.finishRotationLog();
          else this.beginRotationLog();
        })
        Button('导出 JSONL').enabled(!this.rotationRecording && this.rotationFile.length > 0)
          .onClick(() => { this.exportRotationLog(); })
        Text(this.rotationMessage)

        Text('未知（状态 2）在触点上表示为：（待 Hsinlung 定，每次需手选）').fontSize(14)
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
          Text('持续发送（后台测试用）')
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
