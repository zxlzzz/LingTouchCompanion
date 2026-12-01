/**
 * 触觉手柄 BLE 链路（新板 PCB1_2，固件 pcb1_2_drive，帧 10 字节，由核心编码：core/include/lingtouch/tactile.h 的 encode_pcb12，
 * 经 Node-API 的 encodeLatestPcb12；UUID 和事件与旧板相同）。C4-AI 决赛（c4ai-final 分支）在平板上连新板手柄跑过的那一版，
 * 最早取自 9/29 比赛版 hw/phone/entry/src/main/ets/device/HandleLink.ets。
 *
 * 服务 FFE0：写特征 FFE1 下发点阵帧；通知特征 FFE3 回传 [类型, 数据]：
 *   0x01 刷新完成   0x04 按键扫描请求
 * 新板每次刷新约 0.6 秒（内容没变时立刻回完成）。一次只下发一帧，
 * 收到刷新完成后再下发最新的待发帧，中间产生的帧只保留最后一帧。
 * 与比赛版的差别：回调改成一个对象传入；不再跳过与上一帧相同的帧（后台持续发送测试要看到每次刷新）。
 */
import { ble, constant } from '@kit.ConnectivityKit';
import { BusinessError, deviceInfo } from '@kit.BasicServicesKit';

const SERVICE_UUID = '0000FFE0-0000-1000-8000-00805F9B34FB';
const FRAME_UUID = '0000FFE1-0000-1000-8000-00805F9B34FB';
const STATUS_UUID = '0000FFE3-0000-1000-8000-00805F9B34FB';
const LOG_UUID = '0000FFE4-0000-1000-8000-00805F9B34FB';
const DEVICE_NAME = 'LingTouch-PCB12';
const OLD_DEVICE_NAME = 'LingChu-Tactile';

const EVT_REFRESH_DONE = 0x01;
const EVT_SCAN_REQUEST = 0x04;

const SCAN_MS = 8000;
const CONNECT_TIMEOUT_MS = 10000;
const REFRESH_TIMEOUT_MS = 1500;
const RECONNECT_MS = 3000;

const SCAN_STAGE = '扫描广播';
const CONNECT_STAGE = 'GATT 连接';
const DISCOVER_STAGE = 'FFE0 服务发现';
const SUBSCRIBE_STAGE = 'FFE3 订阅';
const WRITE_STAGE = 'FFE1 写入';
const ACK_STAGE = 'FFE3 刷新 ACK';
const READY_STAGE = '已收到刷新 ACK';

export type HandleState = 'disconnected' | 'scanning' | 'connecting' | 'connected';

export class HandleCallbacks {
  isFrameCurrent: (frame: Uint8Array) => boolean = (_frame: Uint8Array) => true;
  onState: (state: HandleState) => void = (state: HandleState) => {
  };
  onStatus: () => void = () => {};
  onFrameDone: (shown: boolean) => void = (shown: boolean) => {
  };
  onFrameShown: (frame: Uint8Array, tag: number) => void = (_frame: Uint8Array, _tag: number) => {};
  onButton: () => void = () => {
  };
}

interface FoundHandle {
  deviceId: string;
  name: string;
  rssi: number;
}

interface HandleFrame {
  bytes: Uint8Array;
  tag: number;
}

function sameUuid(a: string, b: string): boolean {
  return a.toUpperCase() === b.toUpperCase();
}

function errorText(error: BusinessError | undefined): string {
  const message = error?.message || String(error);
  return typeof error?.code === 'number' ? `${error.code} ${message}` : message;
}

export class HandleLink {
  state: HandleState = 'disconnected';
  gattConnected: boolean = false;
  lastConnectionMilestone: string = '';
  stage: string = '';
  framesShown: number = 0;
  lastError: string = '';  // Keep the latest failure until a frame is acknowledged.
  seen: number = 0;        // 这次扫描收到的广播设备数
  private callbacks: HandleCallbacks;
  private client?: ble.GattClientDevice;
  private deviceId: string = '';
  private unnamedCandidate: boolean = false;
  private wantConnected: boolean = false;
  private reconnectTimer: number = -1;
  private connectTimer: number = -1;
  private inflight?: HandleFrame;
  private writePending: boolean = false;
  private inflightTimer: number = -1;
  private pending?: HandleFrame;
  private pendingClear?: HandleFrame;
  private stopScan?: () => void;
  private closeTimer: number = -1;

  constructor(callbacks: HandleCallbacks) {
    this.callbacks = callbacks;
  }

  private setState(state: HandleState): void {
    if (this.state !== state) {
      this.state = state;
      this.callbacks.onState(state);
    }
  }

  private setStage(stage: string): void {
    if (this.stage !== stage) {
      this.stage = stage;
      this.callbacks.onStatus();
    }
  }

  private reportFailure(stage: string, reason: string): void {
    this.lastError = `${stage}：${reason}`;
    this.callbacks.onStatus();
  }

  private reached(milestone: string): void {
    this.lastConnectionMilestone = milestone;
    console.info(`ESP connection: ${milestone}`);
  }

  /** 优先连接广播 LingTouch-PCB12 的手柄，也支持按 FFE0 发现无广播名的设备。 */
  scanAndConnect(): void {
    if (this.state !== 'disconnected') { return; }
    this.clearReconnectTimer();
    this.wantConnected = true;
    const found: FoundHandle[] = [];
    this.seen = 0;
    const onFind = (results: Array<ble.ScanResult>) => {
      for (const r of results) {
        if (r.connectable === false) { continue; }
        const previous = found.find((f: FoundHandle) => f.deviceId === r.deviceId);
        if (previous === undefined) {
          found.push({ deviceId: r.deviceId, name: r.deviceName || '', rssi: r.rssi });
          this.seen = found.length;
        } else {
          if (r.deviceName) { previous.name = r.deviceName; }
          previous.rssi = r.rssi;
        }
      }
    };
    this.setStage(SCAN_STAGE);
    try {
      ble.on('BLEDeviceFind', onFind);
      // 两个条件满足一个就算：名字在扫描响应里，服务号在广播里，各家系统对其中一个的过滤不一定生效
      const byName: ble.ScanFilter = { name: DEVICE_NAME };
      const byService: ble.ScanFilter = { serviceUuid: SERVICE_UUID };
      const options: ble.ScanOptions = { interval: 0, dutyMode: ble.ScanDuty.SCAN_MODE_LOW_LATENCY };
      ble.startBLEScan([byName, byService], options);
      this.setState('scanning');
    } catch (e) {
      try { ble.off('BLEDeviceFind', onFind); } catch (e) {}
      this.reportFailure(SCAN_STAGE, `开始扫描失败，${errorText(e as BusinessError)}`);
      this.callbacks.onState('disconnected');
      this.scheduleReconnect(true);
      return;
    }
    const scanTimer = setTimeout(() => {
      this.stopScan?.();
      found.sort((a: FoundHandle, b: FoundHandle) => b.rssi - a.rssi);
      // Older 15-byte firmware advertises the same FFE0 service.
      const best = found.find((f: FoundHandle) => f.name === DEVICE_NAME) ??
        found.find((f: FoundHandle) => f.name.length === 0);
      if (best !== undefined) {
        this.deviceId = best.deviceId;
        this.unnamedCandidate = best.name.length === 0;
        this.openClient();
      } else {
        const legacy = found.some((f: FoundHandle) => f.name === OLD_DEVICE_NAME);
        const detail = legacy ? `收到旧版手柄 ${OLD_DEVICE_NAME} 的广播，` : '';
        this.reportFailure(SCAN_STAGE, `${detail}${SCAN_MS / 1000} 秒内未找到 ${DEVICE_NAME}，稍后自动重扫`);
        this.setState('disconnected');
        this.scheduleReconnect(true);
      }
    }, SCAN_MS);
    this.stopScan = () => {
      this.stopScan = undefined;
      clearTimeout(scanTimer);
      try {
        ble.stopBLEScan();
      } catch (e) {}
      try { ble.off('BLEDeviceFind', onFind); } catch (e) {}
    };
  }

  connect(deviceId: string): void {
    this.disconnect();
    this.deviceId = deviceId;
    this.unnamedCandidate = false;
    this.wantConnected = true;
    this.openClient();
  }

  disconnect(): void {
    this.wantConnected = false;
    this.stopScan?.();
    this.clearReconnectTimer();
    this.closeClient();
    this.setState('disconnected');
    this.setStage('');
  }

  private clearReconnectTimer(): void {
    if (this.reconnectTimer >= 0) {
      clearTimeout(this.reconnectTimer);
      this.reconnectTimer = -1;
    }
  }

  disconnectAfterClear(): void {
    if (this.state !== 'connected') { this.disconnect(); return; }
    this.wantConnected = false;
    this.closeTimer = setTimeout(() => this.disconnect(), 2 * REFRESH_TIMEOUT_MS);
    this.clearBeforeNext(-1);
  }

  /** Discard queued output from the previous mode and put a flat frame before new output. */
  clearBeforeNext(tag: number = 0): void {
    if (this.state !== 'connected') { return; }
    this.pending = undefined;
    const flat: HandleFrame = { bytes: new Uint8Array(10), tag };
    if (this.inflight === undefined) { this.write(flat); }
    else { this.pendingClear = flat; }
  }

  /** 请求显示一帧；返回空串表示已发出或排队，否则是原因。 */
  show(bytes: Uint8Array, tag: number = 0): string {
    if (this.state !== 'connected') {
      return '手柄未连接';
    }
    const frame: HandleFrame = { bytes, tag };
    if (this.inflight === undefined) {
      this.write(frame);
    } else {
      this.pending = frame;
    }
    return '';
  }

  private openClient(): void {
    this.setStage(CONNECT_STAGE);
    this.setState('connecting');
    try {
      const client = ble.createGattClientDevice(this.deviceId);
      this.client = client;
      client.on('BLEConnectionStateChange', (s: ble.BLEConnectionChangeState) => this.onConnState(client, s));
      client.on('BLECharacteristicChange', (c: ble.BLECharacteristic) => {
        if (client === this.client) { this.onNotify(c); }
      });
      this.connectTimer = setTimeout(() => {
        if (client !== this.client || this.state !== 'connecting') { return; }
        this.failLink(this.stage, `超时，连接建立流程已等待 ${CONNECT_TIMEOUT_MS / 1000} 秒`, true);
      }, CONNECT_TIMEOUT_MS);
      client.connect();
    } catch (e) {
      this.failLink(CONNECT_STAGE, errorText(e as BusinessError), true);
    }
  }

  private failLink(stage: string, reason: string, rescan: boolean = false): void {
    this.reportFailure(stage, reason);
    this.closeClient();
    this.setState('disconnected');
    this.scheduleReconnect(rescan);
  }

  private closeClient(): void {
    this.clearConnectTimer();
    if (this.closeTimer >= 0) {
      clearTimeout(this.closeTimer);
      this.closeTimer = -1;
    }
    const client = this.client;
    this.client = undefined;
    this.resetFlow();
    if (this.gattConnected) {
      this.gattConnected = false;
      this.callbacks.onStatus();
    }
    if (client === undefined) {
      return;
    }
    try {
      client.off('BLEConnectionStateChange');
      client.off('BLECharacteristicChange');
      client.disconnect();
    } catch (e) {
    }
    try {
      client.close();
    } catch (e) {
    }
  }

  private clearConnectTimer(): void {
    if (this.connectTimer < 0) { return; }
    clearTimeout(this.connectTimer);
    this.connectTimer = -1;
  }

  private clearFrameTimer(): void {
    if (this.inflightTimer >= 0) {
      clearTimeout(this.inflightTimer);
      this.inflightTimer = -1;
    }
  }

  private resetFlow(): void {
    this.clearFrameTimer();
    this.inflight = undefined;
    this.writePending = false;
    this.pending = undefined;
    this.pendingClear = undefined;
  }

  /** Drop old unsent content when Session marks its current view unavailable. */
  cancelPending(): void { this.pending = undefined; }

  private onConnState(client: ble.GattClientDevice, s: ble.BLEConnectionChangeState): void {
    if (client !== this.client) {
      return;
    }
    if (s.state === constant.ProfileConnectionState.STATE_CONNECTED) {
      if (!this.gattConnected) {
        this.gattConnected = true;
        this.reached('GATT 已连接');
        this.setupServices(client);
      }
    } else if (s.state === constant.ProfileConnectionState.STATE_DISCONNECTED) {
      const connecting = this.state === 'connecting';
      const stage = connecting ? this.stage : this.frameStage();
      let detail = '';
      // Older systems omit these optional fields in the connection event.
      if (deviceInfo.apiAvailable?.(20) && s.reason !== undefined) {
        detail += `（原因码 ${s.reason}）`;
      }
      if (deviceInfo.apiAvailable?.('26.0.0') && s.reasonMessage) {
        detail += `：${s.reasonMessage}`;
      }
      this.failLink(stage, `蓝牙链路断开${detail}`, connecting);
    }
  }

  private frameStage(): string {
    if (this.inflight === undefined) { return CONNECT_STAGE; }
    return this.writePending ? WRITE_STAGE : ACK_STAGE;
  }

  private async setupServices(client: ble.GattClientDevice): Promise<void> {
    this.setStage(DISCOVER_STAGE);
    try {
      const services: Array<ble.GattService> = await client.getServices();
      if (client !== this.client) { return; }
      const svc = services.find((s: ble.GattService) => sameUuid(s.serviceUuid, SERVICE_UUID));
      if (svc === undefined) { throw new Error('未找到 FFE0 服务'); }
      if (this.unnamedCandidate &&
        !svc.characteristics.some((c: ble.BLECharacteristic) => sameUuid(c.characteristicUuid, LOG_UUID))) {
        throw new Error(`无名称的 FFE0 设备缺少 PCB1_2 固件的 FFE4 特征，请确认手柄固件为 ${DEVICE_NAME}`);
      }
      const frame = svc.characteristics.find((c: ble.BLECharacteristic) => sameUuid(c.characteristicUuid, FRAME_UUID));
      const status = svc.characteristics.find((c: ble.BLECharacteristic) => sameUuid(c.characteristicUuid, STATUS_UUID));
      if (frame === undefined) { throw new Error('未找到 FFE1 写入特征'); }
      if (status === undefined) { throw new Error('未找到 FFE3 通知特征'); }
      this.setStage(SUBSCRIBE_STAGE);
      await client.setCharacteristicChangeNotification(status, true);
      if (client === this.client) {
        this.clearConnectTimer();
        this.reached('FFE3 已订阅');
        this.setStage('已订阅 FFE3');
        this.setState('connected');
      }
    } catch (e) {
      if (client === this.client) {
        this.failLink(this.stage, errorText(e as BusinessError), true);
      }
    }
  }

  private scheduleReconnect(rescan: boolean = false): void {
    if (!this.wantConnected || this.reconnectTimer >= 0) {
      return;
    }
    this.setStage('等待自动重连');
    this.reconnectTimer = setTimeout(() => {
      this.reconnectTimer = -1;
      if (this.wantConnected && this.client === undefined) {
        if (rescan) { this.scanAndConnect(); }
        else { this.openClient(); }
      }
    }, RECONNECT_MS);
  }

  private write(frame: HandleFrame): void {
    if (!this.callbacks.isFrameCurrent(frame.bytes)) {
      this.callbacks.onFrameDone(false);
      return;
    }
    const client = this.client;
    if (client === undefined) {
      return;
    }
    this.inflight = frame;
    this.writePending = true;
    if (this.stage !== READY_STAGE) { this.setStage(WRITE_STAGE); }
    this.inflightTimer = setTimeout(() => {
      const stage = this.frameStage();
      const reason = stage === WRITE_STAGE ? `${REFRESH_TIMEOUT_MS} ms 内未返回写入结果` :
        `刷新确认超时，${REFRESH_TIMEOUT_MS} ms 内未收到 0x01 刷新确认`;
      this.failFrame(frame, stage, reason, true);
    }, REFRESH_TIMEOUT_MS);
    try {
      this.writeValue(client, frame).then(() => {
        if (frame !== this.inflight) { return; }
        this.writePending = false;
        if (this.stage !== READY_STAGE) { this.setStage(ACK_STAGE); }
      }).catch((e: BusinessError) => {
        this.failFrame(frame, WRITE_STAGE, errorText(e));
      });
    } catch (e) {
      this.failFrame(frame, WRITE_STAGE, errorText(e as BusinessError));
    }
  }

  private writeValue(client: ble.GattClientDevice, frame: HandleFrame): Promise<void> {
    const value = new Uint8Array(frame.bytes).buffer;
    const ch: ble.BLECharacteristic = {
      serviceUuid: SERVICE_UUID,
      characteristicUuid: FRAME_UUID,
      characteristicValue: value,
      descriptors: [],
    };
    return client.writeCharacteristicValue(ch, ble.GattWriteType.WRITE);
  }

  private async writeExitClear(client: ble.GattClientDevice, clear: HandleFrame): Promise<void> {
    try {
      await this.writeValue(client, clear);
    } catch (e) {
      if (client === this.client) {
        this.reportFailure(WRITE_STAGE, `退出全平帧写入失败，${errorText(e as BusinessError)}`);
      }
    } finally {
      if (client === this.client) { this.disconnect(); }
    }
  }

  private failFrame(frame: HandleFrame, stage: string, reason: string, timedOut: boolean = false): void {
    if (frame !== this.inflight) { return; }
    this.callbacks.onFrameDone(false);
    const clear = this.pendingClear;
    const client = this.client;
    if (timedOut && clear !== undefined && clear.tag === -1 &&
      client !== undefined && this.state === 'connected') {
      // ACKs carry no frame number. Make the final write without tracking any refresh ACK.
      this.reportFailure(stage, `${reason}，退出清平无法确认`);
      this.resetFlow();
      this.writeExitClear(client, clear);
      return;
    }
    this.failLink(stage, reason);
  }

  private finishInflight(): void {
    this.clearFrameTimer();
    const done = this.inflight;
    this.inflight = undefined;
    this.writePending = false;
    if (done === undefined) {
      return;
    }
    if (done.tag === -1) {
      this.disconnect();
      return;
    }
    this.lastError = '';
    if (this.stage !== READY_STAGE) { this.reached('已收到刷新 ACK'); }
    this.setStage(READY_STAGE);
    this.framesShown++;
    this.callbacks.onFrameShown(done.bytes, done.tag);
    this.callbacks.onFrameDone(true);
    const clear = this.pendingClear;
    this.pendingClear = undefined;
    if (clear !== undefined) {
      this.write(clear);
      return;
    }
    const next = this.pending;
    this.pending = undefined;
    if (next !== undefined) {
      this.show(next.bytes, next.tag);
    }
  }

  private onNotify(c: ble.BLECharacteristic): void {
    if (!sameUuid(c.characteristicUuid, STATUS_UUID)) {
      return;
    }
    const data = new Uint8Array(c.characteristicValue);
    if (data.length < 1) {
      return;
    }
    if (data[0] === EVT_REFRESH_DONE) {
      this.finishInflight();
    } else if (data[0] === EVT_SCAN_REQUEST) {
      this.callbacks.onButton();
    }
  }
}
