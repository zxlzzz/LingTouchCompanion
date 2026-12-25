/** FD authorization bridge. All camera control and streaming stay in C++. */
import { usbManager, BusinessError } from '@kit.BasicServicesKit';
import nativeEntry from 'libentry.so';
import { NativeEntry, CameraUsbCommand, CameraUsbDevice, CameraResult, CameraState } from '../../cpp/types/libentry/index';
import { CameraCode, UsbOperation, cameraErrorText } from './CameraMessages';

const core: NativeEntry = nativeEntry as NativeEntry;

const OK = 0;
const DISCONNECTED = 8;
const INTERRUPTED = 9;
const IO_ERROR = 11;
export class Cs30UsbController {
  status: string = '未连接';
  path: string = '';
  callbacks: number = 0;
  callbackErrors: number = 0;
  diagnostics: string = '';
  private nativeDiagnostics: string = '';
  private device: usbManager.USBDevice | undefined = undefined;
  private pipe: usbManager.USBDevicePipe | undefined = undefined;
  private queue: Promise<void> = Promise.resolve();
  private commands: Promise<void> = Promise.resolve();
  private wanted: boolean = false;
  private busy: boolean = false;
  private retryCount: number = 0;
  private retryAt: number = Number.MAX_SAFE_INTEGER;
  private healthySince: number = 0;
  private deviceId: string = '';
  private timer: number = -1;
  private registered: boolean = false;
  private firstCause: string = '';
  private recoveryError: string = '';
  private retiredPipe: string = '';

  private errorText(e: BusinessError): string { return cameraErrorText(e); }

  private ensureBridge(): void {
    if (!this.registered) {
      core.cameraSetUsbHandler((command: CameraUsbCommand) => {
        // Keep open/get-fd/close serial. Native FD drains all transfers before
        // requesting a system close; a failed close retains the old pipe.
        this.commands = this.commands.then(() => this.handleUsb(command)).catch(() => {
          core.cameraCompleteUsb(command.requestId, IO_ERROR, 'USB 系统请求处理异常', new ArrayBuffer(0), []);
        });
      });
      this.registered = true;
    }
    if (this.timer < 0) this.timer = setInterval(() => {
      try { this.poll(); }
      catch (e) {
        this.recoveryError = 'USB 状态查询失败：' + cameraErrorText(e as Error);
        this.status = this.recoveryError;
        this.updateDiagnostics(this.nativeDiagnostics);
      }
    }, 500);
  }

  findDevice(): usbManager.USBDevice | undefined {
    return usbManager.getDevices().find((d: usbManager.USBDevice) => d.vendorId === 0x2207 && d.productId === 0x0016);
  }

  private async handleUsb(c: CameraUsbCommand): Promise<void> {
    let code = OK;
    let message = '';
    let data = new ArrayBuffer(0);
    const devices: CameraUsbDevice[] = [];
    try {
      if (c.operation === UsbOperation.ENUMERATE) {
        for (const d of usbManager.getDevices()) {
          if (d.vendorId === 0x2207 && d.productId === 0x0016)
            devices.push({ id: d.name, authorized: usbManager.hasRight(d.name) });
        }
      } else if (c.operation === UsbOperation.OPEN) {
        const dev = usbManager.getDevices().find((d: usbManager.USBDevice) => d.name === c.deviceId &&
          d.vendorId === 0x2207 && d.productId === 0x0016);
        if (dev === undefined) { code = 1; message = '设备已移除，请重新连接'; }
        else if (!usbManager.hasRight(dev.name)) { code = 2; message = '请在前台连接并授予 USB 权限'; }
        else if (this.pipe !== undefined) { code = 3; message = '上一次 USB 连接尚未释放'; }
        else {
          const pipe = usbManager.connectDevice(dev);
          if (pipe === undefined) { code = 3; message = '无法打开 USB 连接'; }
          else { this.device = dev; this.pipe = pipe; }
        }
      } else if (c.operation === UsbOperation.CLOSE) {
        await this.closePipe(c.nativeReleased === true, c.deviceRemoved === true);
      } else if (c.operation === UsbOperation.GET_FD) {
        const pipe = this.pipe;
        if (pipe === undefined) { code = DISCONNECTED; message = 'USB 连接已关闭'; }
        else {
          const fd = usbManager.getFileDescriptor(pipe);
          // The SDK also returns positive BusinessError codes here.
          if (!Number.isInteger(fd) || fd < 0 || fd === 88080486 || fd === 88080488)
            throw new Error('系统未提供有效 USB FD：' + fd);
          data = new ArrayBuffer(4);
          new Int32Array(data)[0] = fd;
        }
      } else { code = IO_ERROR; message = '已移除的 USB 操作：' + c.operation; }
    } catch (e) {
      const error = e as BusinessError;
      code = IO_ERROR; message = 'USB 操作 ' + c.operation + ' 失败：' + this.errorText(error);
    }
    core.cameraCompleteUsb(c.requestId, code, message, data, devices);
  }

  private async closePipe(nativeReleased: boolean, deviceRemoved: boolean): Promise<void> {
    const pipe = this.pipe;
    if (pipe !== undefined) {
      if (!nativeReleased) throw new Error('原生 USB 请求尚未确认安全释放，已保留系统连接');
      const result = usbManager.closePipe(pipe);
      if (result !== 0) {
        const device = this.device;
        let retired = false;
        if (result === 22 && deviceRemoved && device !== undefined) {
          // Empty/absent enumeration alone is not proof. Native must also
          // report NO_DEVICE and finish all in-flight work before this command.
          // An identical address (including address reuse) remains fenced.
          try {
            retired = !usbManager.getDevices().some((d: usbManager.USBDevice) => d.name === device.name);
          } catch (e) {
            throw new Error('关闭 USB 连接失败：22；无法确认旧设备状态：' + cameraErrorText(e as Error) + '；旧连接已保留');
          }
          if (retired) {
            this.retiredPipe = '已回收系统移除的旧连接 ' + device.name;
            console.info('[LTCameraRecovery] ' + this.retiredPipe);
          }
        }
        if (!retired) throw new Error('关闭 USB 连接失败：' + result + '；旧连接已保留，等待清理重试');
      }
    }
    this.pipe = undefined; this.device = undefined;
  }

  private enqueue(operation: () => Promise<string>): Promise<string> {
    const next = this.queue.then(operation);
    this.queue = next.then(() => {}, () => {});
    return next;
  }

  requestedTransport(): string { return 'fd'; }

  async startCapture(): Promise<string> {
    this.ensureBridge(); this.wanted = true;
    return this.enqueue(async () => {
      this.busy = true; this.retryCount = 0; this.retryAt = Number.MAX_SAFE_INTEGER;
      this.firstCause = ''; this.recoveryError = ''; this.retiredPipe = '';
      try {
        if (!this.wanted) return '';
        const dev = this.findDevice();
        if (dev === undefined) { this.status = '未找到 CS30，请检查连接和供电'; return this.status; }
        this.deviceId = dev.name;
        if (!usbManager.hasRight(dev.name) && !await usbManager.requestRight(dev.name)) {
          this.status = 'USB 未授权，请重新点击连接'; return this.status;
        }
        if (!this.wanted) return '';
        this.status = '正在启动深度和彩色取流';
        const result: CameraResult = await core.cameraOperation('connectFd', dev.name, true);
        this.applyResult(result);
        return result.code === OK ? '' : result.message;
      } catch (e) { this.status = '连接失败：' + cameraErrorText(e as Error); return this.status; }
      finally { this.busy = false; }
    });
  }

  async restart(): Promise<string> {
    this.ensureBridge(); this.wanted = true;
    this.retryCount = 0; this.retryAt = Number.MAX_SAFE_INTEGER;
    return this.enqueue(async () => {
      this.busy = true;
      try {
        const dev = this.findDevice();
        if (dev === undefined) return '未找到 CS30，请检查连接和供电';
        if (!usbManager.hasRight(dev.name) && !await usbManager.requestRight(dev.name)) return 'USB 未授权';
        if (!this.wanted) return '';
        // Reopen the pipe as well as restarting the stream after a fault.
        const result: CameraResult = await core.cameraOperation('connectFd', dev.name, true);
        this.applyResult(result); return result.code === OK ? '' : result.message;
      } finally { this.busy = false; }
    });
  }

  async stop(): Promise<void> {
    this.wanted = false; this.retryAt = Number.MAX_SAFE_INTEGER;
    await this.enqueue(async () => {
      if (!this.registered) return '';
      this.busy = true;
      try {
        const result: CameraResult = await core.cameraOperation('close', '', true);
        this.status = result.code === OK ? '未连接' : result.message; this.path = '';
        if (result.code !== OK) {
          this.recoveryError = result.message;
          this.updateDiagnostics(this.nativeDiagnostics);
          throw new Error(result.message);
        }
        return '';
      } finally { this.busy = false; }
    });
  }

  async shutdown(): Promise<void> {
    if (this.timer >= 0) { clearInterval(this.timer); this.timer = -1; }
    await this.stop();
  }

  private recoverable(code: number): boolean {
    return code === CameraCode.OPEN_FAILED || code === CameraCode.START_FAILED ||
      code === DISCONNECTED || code === INTERRUPTED || code === IO_ERROR;
  }

  private applyResult(result: CameraResult): void {
    const status: CameraState = core.cameraStatus();
    this.healthySince = 0; this.status = status.message;
    this.path = result.code === OK ? 'fd' : '';
    if (result.code !== OK) {
      if (this.firstCause === '') this.firstCause = result.message;
      else this.recoveryError = result.message;
      this.scheduleRetry(result.code);
    }
    this.updateDiagnostics(status.diagnostics);
  }

  private updateDiagnostics(nativeDiagnostics: string): void {
    this.nativeDiagnostics = nativeDiagnostics;
    this.diagnostics = nativeDiagnostics + '；通道：原生 FD';
    if (this.retiredPipe !== '') this.diagnostics += '；' + this.retiredPipe;
    if (this.firstCause !== '') this.diagnostics += '；首次中断：' + this.firstCause;
    if (this.recoveryError !== '') this.diagnostics += '；恢复错误：' + this.recoveryError;
  }

  private scheduleRetry(code: number): void {
    this.retryAt = Number.MAX_SAFE_INTEGER;
    if (!this.wanted || !this.recoverable(code)) return;
    if (this.retryCount >= 3) { this.status += '；自动重试已结束，请检查后重新连接'; return; }
    this.retryAt = Date.now() + 1000 * Math.pow(2, this.retryCount++);
  }

  private poll(): void {
    if (!this.wanted || this.busy) return;
    if (this.path !== '') {
      const status: CameraState = core.cameraStatus(); this.status = status.message; this.updateDiagnostics(status.diagnostics);
      if (this.recoverable(status.code)) {
        if (this.firstCause === '') this.firstCause = status.message;
        this.updateDiagnostics(status.diagnostics);
        this.scheduleRetry(status.code); this.path = ''; this.busy = true;
        this.enqueue(async () => {
          try {
            const closed: CameraResult = await core.cameraOperation('close', '', true);
            if (closed.code !== OK) this.recoveryError = closed.message;
            this.updateDiagnostics(this.nativeDiagnostics);
            return '';
          }
          finally { this.busy = false; }
        }).catch((e: Error) => {
          this.recoveryError = '关闭相机失败：' + cameraErrorText(e);
          this.status = this.recoveryError;
          this.updateDiagnostics(this.nativeDiagnostics);
        });
      } else if (status.receiving) {
        if (this.healthySince === 0) this.healthySince = Date.now();
        if (Date.now() - this.healthySince >= 10000) this.retryCount = 0;
      }
      return;
    }
    // Detect unplug/replug; permission prompts only occur on user action.
    const dev = this.findDevice();
    if (dev === undefined) { this.deviceId = ''; return; }
    if (dev.name !== this.deviceId) { this.deviceId = dev.name; this.retryCount = 0; this.retryAt = Date.now(); }
    if (Date.now() < this.retryAt) return;
    if (!usbManager.hasRight(dev.name)) {
      this.retryAt = Number.MAX_SAFE_INTEGER;
      this.status = '相机已插入，请在前台连接并授权'; return;
    }
    // A transient hasRight exception must not consume the scheduled retry.
    this.retryAt = Number.MAX_SAFE_INTEGER;
    this.busy = true;
    this.enqueue(async () => {
      try {
        if (!this.wanted) return '';
        this.status = '正在恢复深度和彩色取流';
        const result: CameraResult = await core.cameraOperation('connectFd', dev.name, true);
        this.applyResult(result); return '';
      } catch (e) {
        this.status = '恢复相机失败：' + cameraErrorText(e as Error);
        this.path = '';
        this.scheduleRetry(IO_ERROR); return '';
      } finally { this.busy = false; }
    });
  }
}
