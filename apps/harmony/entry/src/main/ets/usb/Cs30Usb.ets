/**
 * CS30 取流（鸿蒙）。启动表、拆帧、栅格都在 C++ 核心里，这里只做只能用平台接口的部分。
 *
 * 主路径：usbManager 执行启动表（控制请求逐条等完成、不加 sleep，超时 15 s），接口 1 切到 alt 1 后
 *   立刻用 usbSubmitTransfer 挂 10 个等时传输（API 18 起），每个传输回调把整批微帧一次交给核心。
 * 备选路径：usbManager.getFileDescriptor 拿 fd → core.openFd → native libusb_wrap_sys_device，
 *   与安卓走同一条 native 流程。两条都要真机测（docs/device_tests.md）。
 * 停流：取消所有传输 → 接口 1 设 alt 0 → 接口 0 设 alt 0 → release → closePipe。
 */
import { usbManager, BusinessError } from '@kit.BasicServicesKit';
import core, { StartupStep } from 'libentry.so';

const CS30_VENDOR_ID = 0x2207;
const CS30_PRODUCT_ID = 0x0016;
const PERMISSION_TIMEOUT_MS = 15000;
const CONTROL_TIMEOUT_GRACE_MS = 1000;
const USB_TRANSMISSION_IO_ERROR = 14400012;
const ISO_CANCEL_TIMEOUT_MS = 3000;

type StartupProgress = (stage: string) => void;

class IsoSubmitError extends Error {
  readonly code: number;

  constructor(code: number, message: string) {
    super(message);
    this.code = code;
  }
}

function sleep(ms: number): Promise<void> {
  return new Promise<void>((resolve) => {
    setTimeout(resolve, ms);
  });
}

function waitForResult<T>(operation: Promise<T>, timeoutMs: number, timeoutMessage: string): Promise<T> {
  return new Promise<T>((resolve, reject) => {
    const timer = setTimeout(() => reject(new Error(timeoutMessage)), timeoutMs);
    operation.then((result: T) => {
      clearTimeout(timer);
      resolve(result);
    }, (error: BusinessError) => {
      clearTimeout(timer);
      reject(error);
    });
  });
}

function errorText(error: BusinessError): string {
  if (!error) { return String(error); }
  const message = error.message || String(error);
  return typeof error.code === 'number' ? `${error.code} ${message}` : message;
}

export class Cs30Usb {
  status: string = '未连接';
  path: string = '';  // 'submit' | 'fd' | ''
  calibrationError: string = '';
  callbacks: number = 0;
  callbackErrors: number = 0;
  // 诊断：每个微帧包的 status 值各出现多少次、非空包多少、传输回调的 status 各多少次
  packetStatus: Map<number, number> = new Map<number, number>();
  transferStatus: Map<number, number> = new Map<number, number>();
  nonEmptyPackets: number = 0;
  private device: usbManager.USBDevice | undefined = undefined;
  private pipe: usbManager.USBDevicePipe | undefined = undefined;
  private pendingTransfers: Set<usbManager.UsbDataTransferParams> = new Set<usbManager.UsbDataTransferParams>();
  private onTransfersDrained: (() => void) | undefined = undefined;
  private stopOperation: Promise<void> | undefined = undefined;
  private claimed: number[] = [];
  private running: boolean = false;
  private permissionRequest: Promise<boolean> | undefined = undefined;
  private permissionDevice: string = '';
  private lastTransferError: string = '';
  private guardedTransfers: boolean = false;
  private terminalIssue: string = '';

  findDevice(): usbManager.USBDevice | undefined {
    for (const d of usbManager.getDevices()) {
      if (d.vendorId === CS30_VENDOR_ID && d.productId === CS30_PRODUCT_ID) {
        return d;
      }
    }
    return undefined;
  }

  deviceMatchesOpenPipe(device: usbManager.USBDevice): boolean {
    const pipe = this.pipe;
    return pipe !== undefined && device.busNum === pipe.busNum && device.devAddress === pipe.devAddress;
  }

  private findInterface(dev: usbManager.USBDevice, id: number, alt: number): usbManager.USBInterface | undefined {
    let base: usbManager.USBInterface | undefined = undefined;
    for (const config of dev.configs) {
      for (const iface of config.interfaces) {
        if (iface.id === id && iface.alternateSetting === alt) {
          return iface;
        }
        if (iface.id === id && base === undefined) {
          base = iface;
        }
      }
    }
    if (base === undefined) {
      return undefined;
    }
    // 描述符列表里没有单独的 alt 项时，按同一接口改 alternateSetting（真机核对）
    const copy: usbManager.USBInterface = {
      id: base.id,
      protocol: base.protocol,
      clazz: base.clazz,
      subClass: base.subClass,
      alternateSetting: alt,
      name: base.name,
      endpoints: base.endpoints
    };
    return copy;
  }

  private reportStage(stage: string, onStage?: StartupProgress): void {
    this.status = stage;
    onStage?.(stage);
  }

  private requestPermission(device: usbManager.USBDevice): Promise<boolean> {
    // The app deadline cannot dismiss the system dialog. Reuse the pending request on retry.
    const identity = `${device.busNum}:${device.devAddress}:${device.name}`;
    const pending = this.permissionRequest;
    if (pending !== undefined && this.permissionDevice === identity) {
      return pending;
    }
    const request = usbManager.requestRight(device.name);
    this.permissionRequest = request;
    this.permissionDevice = identity;
    const clearRequest = (): void => {
      if (this.permissionRequest === request) { this.permissionRequest = undefined; }
    };
    request.then(clearRequest, clearRequest);
    return request;
  }

  private async connect(onStage?: StartupProgress): Promise<void> {
    this.reportStage('USB 枚举', onStage);
    let dev = this.findDevice();
    // Give a powered hub a short window to enumerate the camera on launch or replug.
    for (let attempt = 0; dev === undefined && attempt < 4; attempt++) {
      await sleep(300);
      dev = this.findDevice();
    }
    if (dev === undefined) {
      this.permissionRequest = undefined;
      throw new Error('等待约 1.2 秒后仍没找到 CS30（2207:0016）');
    }
    this.reportStage('USB 权限', onStage);
    if (!usbManager.hasRight(dev.name)) {
      const granted = await waitForResult(this.requestPermission(dev), PERMISSION_TIMEOUT_MS,
        '等待系统 USB 授权结果超时（15 秒），请检查平板上的授权弹窗');
      const present = this.findDevice();
      if (present === undefined) {
        throw new Error(`等待 USB 授权期间 CS30 已断开（原 USB 地址 ${dev.busNum}:${dev.devAddress}）`);
      }
      if (present.busNum !== dev.busNum || present.devAddress !== dev.devAddress || present.name !== dev.name) {
        throw new Error(`等待 USB 授权期间 CS30 已重新枚举（原 USB 地址 ${dev.busNum}:${dev.devAddress}，` +
          `当前 ${present.busNum}:${present.devAddress}），请重连`);
      }
      if (!granted) {
        throw new Error('系统未授予 CS30 访问权限');
      }
      dev = present;
    }
    this.reportStage('打开 USB 设备', onStage);
    const pipe = usbManager.connectDevice(dev);
    if (pipe === undefined || pipe === null) {
      throw new Error('connectDevice 未返回 USB 连接');
    }
    this.device = dev;
    this.pipe = pipe;
  }

  private claim(dev: usbManager.USBDevice, pipe: usbManager.USBDevicePipe, id: number): string {
    if (this.claimed.includes(id)) {
      return '';
    }
    const iface = this.findInterface(dev, id, 0);
    if (iface === undefined) {
      return `设备上没有接口 ${id}`;
    }
    // force = true：内核驱动已绑定时强制拿回来（REPORT：detach / force claim）
    const r = usbManager.claimInterface(pipe, iface, true);
    if (r !== 0) {
      return `claim 接口 ${id} 失败：${r}`;
    }
    this.claimed.push(id);
    return '';
  }

  /** 主路径：usbSubmitTransfer。返回空串表示已开流。 */
  async startSubmitTransfer(onStage?: StartupProgress, guarded: boolean = false,
    retryIso: boolean = true): Promise<string> {
    try { await this.stop(); }
    catch (e) { return errorText(e as BusinessError); }
    this.guardedTransfers = guarded;
    try {
      return await this.openSubmitStream(onStage);
    } catch (e) {
      const first = `${this.status}：${(e as Error).message || String(e)}`;
      const device = this.device;
      if (!retryIso || !(e instanceof IsoSubmitError) || e.code !== USB_TRANSMISSION_IO_ERROR || device === undefined) {
        return this.fail(first);
      }
      console.warn(`CS30 ISO startup failed, reopening once: ${first}`);
      this.reportStage(`正在重试相机（${first}）`, onStage);
      try {
        await this.stop();
        const present = this.findDevice();
        if (present === undefined || present.busNum !== device.busNum || present.devAddress !== device.devAddress) {
          return this.fail(first);
        }
        return await this.openSubmitStream(onStage);
      } catch (e) {
        const second = `${this.status}：${(e as Error).message || String(e)}`;
        return this.fail(`首次 ${first}\n重试 ${second}`);
      }
    }
  }

  private async openSubmitStream(onStage?: StartupProgress): Promise<string> {
    this.resetDiag();
    try {
      await this.connect(onStage);
      const dev = this.device as usbManager.USBDevice;
      const pipe = this.pipe as usbManager.USBDevicePipe;
      this.reportStage('初始化开流', onStage);
      core.resetStream();
      this.reportStage('占用 USB 接口 0', onStage);
      const claimError = this.claim(dev, pipe, 0);
      if (claimError) { throw new Error(claimError); }
      const timeout: number = core.protocolInfo().controlTimeoutMs;
      const count: number = core.startupStepCount();
      for (let i = 0; i < count; i++) {
        const step: StartupStep = core.startupStep(i);
        if (step.kind === 'control') {
          this.reportStage(`USB 控制请求（步骤 ${i}，bRequest=0x${step.request.toString(16)}，` +
            `wValue=0x${step.value.toString(16)}）`, onStage);
          const data = step.isIn ? new Uint8Array(step.length) : new Uint8Array(step.data);
          const req: usbManager.USBDeviceRequestParams = {
            bmRequestType: step.requestType,
            bRequest: step.request,
            wValue: step.value,
            wIndex: step.index,
            wLength: step.length,
            data: data
          };
          const deadline = timeout + CONTROL_TIMEOUT_GRACE_MS;
          const started = Date.now();
          let n: number;
          try {
            n = await waitForResult(usbManager.usbControlTransfer(pipe, req, timeout), deadline,
              `等待系统返回控制请求结果超时（${deadline} ms）`);
            if (n < 0) { throw new Error(`usbControlTransfer 返回 ${n}`); }
          } catch (e) {
            const elapsed = Date.now() - started;
            throw new Error(`${errorText(e as BusinessError)}，用时 ${elapsed} ms，${this.describeAttachment(dev)}`);
          }
          if (step.isIn) {
            const error: string = core.onStartupResponse(i, data.buffer.slice(0, n));
            if (error) { throw new Error(error); }
          }
        } else if (step.kind === 'alt') {
          this.reportStage(`切换 USB 接口 ${step.interfaceNumber} 至 alt ${step.altSetting}（步骤 ${i}）`, onStage);
          const error = this.claim(dev, pipe, step.interfaceNumber);
          if (error) { throw new Error(error); }
          const iface = this.findInterface(dev, step.interfaceNumber, step.altSetting);
          if (iface === undefined) { throw new Error('找不到接口描述符'); }
          const r = usbManager.setInterface(pipe, iface);
          if (r !== 0) { throw new Error(`setInterface 返回 ${r}`); }
        } else {
          this.reportStage(`提交 USB 等时传输（步骤 ${i}）`, onStage);
          this.queueIso(dev, pipe, step);  // 切到 alt 1 后立刻挂传输，再发之后的控制请求
        }
        if (step.settleMs > 0) {
          await sleep(step.settleMs);  // 0xa700 之后约 270 ms，期间传输回调照常处理
        }
      }
      this.reportStage('读取相机标定', onStage);
      if (this.terminalIssue) { throw new Error(this.terminalIssue); }
      this.calibrationError = core.finishStartup();
      this.path = 'submit';
      this.status = this.calibrationError ?
        `已开流（usbSubmitTransfer），但内参不可用：${this.calibrationError}` : '已开流（usbSubmitTransfer）';
      return '';
    } catch (e) {
      if (e instanceof IsoSubmitError) { throw e; }
      throw new Error(errorText(e as BusinessError));
    }
  }

  private describeAttachment(device: usbManager.USBDevice): string {
    const address = `原 USB 地址 ${device.busNum}:${device.devAddress}`;
    try {
      const present = this.findDevice();
      if (present === undefined) { return `${address}，系统已枚举不到 CS30`; }
      if (present.busNum !== device.busNum || present.devAddress !== device.devAddress) {
        return `${address}，CS30 已重新枚举到 ${present.busNum}:${present.devAddress}`;
      }
      return `${address}，CS30 仍在该地址`;
    } catch (e) {
      return `${address}，复查枚举失败：${errorText(e as BusinessError)}`;
    }
  }

  private queueIso(device: usbManager.USBDevice, pipe: usbManager.USBDevicePipe, step: StartupStep): void {
    this.running = true;
    const endpoint: number = core.protocolInfo().isoEndpoint;
    for (let k = 0; k < step.isoTransfers; k++) {
      const params: usbManager.UsbDataTransferParams = {
        devPipe: pipe,
        flags: usbManager.UsbTransferFlags.USB_TRANSFER_SHORT_NOT_OK,
        endpoint: endpoint,
        type: usbManager.UsbEndpointTransferType.TRANSFER_TYPE_ISOCHRONOUS,
        timeout: step.isoTimeoutMs,
        length: step.isoTransferBytes,
        callback: (err: BusinessError, data: usbManager.SubmitTransferCallback) => {
        },
        userData: new Uint8Array(0),
        buffer: new Uint8Array(step.isoTransferBytes),
        isoPacketCount: step.isoPackets
      };
      params.callback = (err: BusinessError, data: usbManager.SubmitTransferCallback) => {
        this.onTransfer(params, err, data);
      };
      try { usbManager.usbSubmitTransfer(params); }
      catch (e) {
        const error = e as BusinessError;
        throw new IsoSubmitError(error?.code ?? 0, `端点 0x${endpoint.toString(16)}，第 ${k + 1}/${step.isoTransfers} 个请求：` +
          `${errorText(error)}，${this.describeAttachment(device)}`);
      }
      this.pendingTransfers.add(params);
    }
  }

  private onTransfer(params: usbManager.UsbDataTransferParams, err: BusinessError,
    data: usbManager.SubmitTransferCallback): void {
    if (params.devPipe !== this.pipe || !this.pendingTransfers.delete(params)) { return; }
    if (!this.running) {
      if (this.pendingTransfers.size === 0) { this.onTransfersDrained?.(); }
      return;
    }
    this.callbacks++;
    if (data !== undefined && data !== null) {
      this.transferStatus.set(data.status, (this.transferStatus.get(data.status) ?? 0) + 1);
    }
    if (err && err.code) {
      this.callbackErrors++;
      this.lastTransferError = errorText(err);
    } else if (data === undefined || data === null) {
      this.callbackErrors++;
      this.lastTransferError = '等时传输回调没有数据';
    } else if (data.status === usbManager.UsbTransferStatus.TRANSFER_COMPLETED) {
      // 按批：一次把这个传输的全部微帧交给核心
      const n = data.isoPacketDescs.length;
      const descs = new Int32Array(n * 3);
      for (let k = 0; k < n; k++) {
        const d = data.isoPacketDescs[k];
        descs[3 * k] = d.length;
        descs[3 * k + 1] = d.actualLength;
        descs[3 * k + 2] = d.status;
        this.packetStatus.set(d.status, (this.packetStatus.get(d.status) ?? 0) + 1);
        if (d.actualLength > 0) {
          this.nonEmptyPackets++;
        }
      }
      core.pushIsoTransfer(params.buffer.buffer, descs);
    } else if (data.status !== usbManager.UsbTransferStatus.TRANSFER_CANCELED) {
      this.callbackErrors++;
      this.lastTransferError = `等时传输状态 ${data.status}`;
    }
    if (this.guardedTransfers &&
      (data?.status === usbManager.UsbTransferStatus.TRANSFER_NO_DEVICE || err?.code === 14400008)) {
      this.terminalIssue = 'CS30 已断开';
      this.running = false;
      return;
    }
    if (data?.status !== usbManager.UsbTransferStatus.TRANSFER_NO_DEVICE &&
      data?.status !== usbManager.UsbTransferStatus.TRANSFER_CANCELED &&
      !(this.guardedTransfers && data?.status === usbManager.UsbTransferStatus.TRANSFER_ERROR)) {
      try {
        usbManager.usbSubmitTransfer(params);
        this.pendingTransfers.add(params);
      } catch (e) {
        this.callbackErrors++;
        this.lastTransferError = `重新提交等时传输：${errorText(e as BusinessError)}`;
        if (this.guardedTransfers && (e as BusinessError)?.code === 14400008) {
          this.terminalIssue = 'CS30 已断开';
          this.running = false;
          return;
        }
      }
    }
    if (this.guardedTransfers && this.pendingTransfers.size === 0) {
      this.terminalIssue = `USB 等时传输队列已耗尽。${this.diagText()}`;
      this.running = false;
    }
  }

  transportIssue(): string {
    return this.path === 'fd' ? core.fdTransportIssue() : this.terminalIssue;
  }

  /** 备选路径：getFileDescriptor + native libusb。返回空串表示已开流。 */
  async startViaFd(onStage?: StartupProgress): Promise<string> {
    try { await this.stop(); }
    catch (e) { return errorText(e as BusinessError); }
    this.resetDiag();
    if (!core.protocolInfo().libusbAvailable) {
      return this.fail('这次编译没有包含 libusb（entry/src/main/cpp/CMakeLists.txt 里 LINGTOUCH_HARMONY_LIBUSB=OFF）');
    }
    try {
      await this.connect(onStage);
      this.reportStage('获取 USB 文件描述符', onStage);
      const fd = usbManager.getFileDescriptor(this.pipe as usbManager.USBDevicePipe);
      // 文档：失败时返回 -1 或 88080486 / 88080488 这类错误码
      if (fd < 0 || fd >= 88000000) {
        throw new Error(`getFileDescriptor 返回 ${fd}`);
      }
      this.reportStage('libusb 正在开流', onStage);
      core.resetStream();
      this.path = 'fd';  // 失败后也可能仍有待取消的原生传输。
      const r: string = await core.openFd(fd);
      if (r) {
        throw new Error(`${r}\n${core.libusbLog()}`);
      }
      this.calibrationError = core.finishStartup();
      this.status = `已开流（getFileDescriptor + libusb）\n${core.libusbLog()}`;
      return '';
    } catch (e) {
      return this.fail(`${this.status}：${errorText(e as BusinessError)}`);
    }
  }

  async stop(): Promise<void> {
    if (this.stopOperation !== undefined) { return this.stopOperation; }
    const operation = this.stopStream();
    this.stopOperation = operation;
    try { await operation; }
    finally { this.stopOperation = undefined; }
  }

  private async stopStream(): Promise<void> {
    this.running = false;
    for (const p of this.pendingTransfers) {
      try {
        usbManager.usbCancelTransfer(p);
      } catch (e) {
        const error = e as BusinessError;
        if (error?.code === 14400008 || error?.code === 14400011) {
          this.pendingTransfers.delete(p);
        } else {
          console.warn(`CS30 cancel ISO transfer failed: ${errorText(error)}`);
        }
      }
    }
    if (this.pendingTransfers.size > 0) {
      const drained = new Promise<void>((resolve) => { this.onTransfersDrained = resolve; });
      try {
        await waitForResult(drained, ISO_CANCEL_TIMEOUT_MS, '等待等时传输取消回调超时');
      } catch (e) {
        console.warn(`CS30 cancel ISO drain: ${errorText(e as BusinessError)}，剩余 ${this.pendingTransfers.size} 个请求`);
      } finally {
        this.onTransfersDrained = undefined;
      }
    }
    this.pendingTransfers.clear();
    if (this.path === 'fd') {
      const error = await core.closeFd();
      if (error) { throw new Error(error); }
    }
    const dev = this.device;
    const pipe = this.pipe;
    if (dev !== undefined && pipe !== undefined) {
      for (const id of [1, 0]) {
        if (!this.claimed.includes(id)) {
          continue;
        }
        const alt0 = this.findInterface(dev, id, 0);
        if (alt0 !== undefined) {
          try {
            const result = usbManager.setInterface(pipe, alt0);
            if (result !== 0) { console.warn(`CS30 reset interface ${id} returned ${result}`); }
          } catch (e) { console.warn(`CS30 reset interface ${id} failed: ${errorText(e as BusinessError)}`); }
          try {
            const result = usbManager.releaseInterface(pipe, alt0);
            if (result !== 0) { console.warn(`CS30 release interface ${id} returned ${result}`); }
          } catch (e) { console.warn(`CS30 release interface ${id} failed: ${errorText(e as BusinessError)}`); }
        }
      }
      try {
        const result = usbManager.closePipe(pipe);
        if (result !== 0) { console.warn(`CS30 close pipe returned ${result}`); }
      } catch (e) { console.warn(`CS30 close pipe failed: ${errorText(e as BusinessError)}`); }
    }
    this.claimed = [];
    this.device = undefined;
    this.pipe = undefined;
    this.path = '';
    this.terminalIssue = '';
    this.calibrationError = '';
    this.status = '未连接';
  }

  /** 诊断文字：回调、微帧及传输状态。 */
  diagText(): string {
    const parts: string[] = [`回调 ${this.callbacks}，错误 ${this.callbackErrors}，非空包 ${this.nonEmptyPackets}`];
    if (this.lastTransferError) { parts.push(`最近错误：${this.lastTransferError}`); }
    this.packetStatus.forEach((count: number, status: number) => {
      parts.push(`包状态 ${status}×${count}`);
    });
    this.transferStatus.forEach((count: number, status: number) => {
      parts.push(`传输状态 ${status}×${count}`);
    });
    return parts.join('，');
  }

  resetDiag(): void {
    this.terminalIssue = '';
    this.packetStatus.clear();
    this.transferStatus.clear();
    this.nonEmptyPackets = 0;
    this.callbacks = 0;
    this.callbackErrors = 0;
    this.lastTransferError = '';
  }

  describeDevices(): string {
    const lines: string[] = [];
    for (const d of usbManager.getDevices()) {
      lines.push(`USB 设备 ${d.vendorId.toString(16)}:${d.productId.toString(16)} ${d.productName} 类 ${d.clazz}`);
      for (const config of d.configs) {
        for (const iface of config.interfaces) {
          const eps: string[] = [];
          for (const ep of iface.endpoints) {
            eps.push(`端点 0x${ep.address.toString(16)} 类型 ${ep.type} 最大包 ${ep.maxPacketSize} 间隔 ${ep.interval}`);
          }
          lines.push(`  接口 ${iface.id} alt ${iface.alternateSetting} 类 ${iface.clazz}/${iface.subClass}：${eps.join('；')}`);
        }
      }
    }
    return lines.length > 0 ? lines.join('\n') : '系统没看到任何 USB 设备';
  }

  private async fail(message: string): Promise<string> {
    try { await this.stop(); }
    catch (e) { message += `\n停流：${errorText(e as BusinessError)}`; }
    this.status = `失败：${message}`;
    return message;
  }
}
