import { worker, MessageEvents } from '@kit.ArkTS';
import { CameraState, CameraPreviewFrame } from '../../cpp/types/libentry/index';
import { CameraRequest, CameraReply, emptyCapture, validCameraReply, cameraErrorText,
  CAMERA_READ_TIMEOUT_MS } from './CameraMessages';
import { PreviewSource } from '../camera/CameraPreview';

class PendingCommand {
  id: number;
  operation: string;
  resolve: (message: string) => void;
  constructor(id: number, operation: string, resolve: (message: string) => void) {
    this.id = id; this.operation = operation; this.resolve = resolve;
  }
}
class ReadRequest {
  id: number = 0;
  stale: number = 0;
  timer: number = -1;
  paused: boolean = false;
  clearTimer(): void { if (this.timer >= 0) clearTimeout(this.timer); this.timer = -1; }
  reset(): void { this.clearTimer(); this.id = 0; this.stale = 0; this.paused = false; }
}

// UI facade: CameraWorker owns authorization; native FD owns packet transfers.
export class Cs30Usb implements PreviewSource {
  status: string = '未连接';
  path: string = '';
  callbacks: number = 0;
  callbackErrors: number = 0;
  diagnostics: string = '';
  private capture: CameraState = emptyCapture();
  private thread: worker.ThreadWorker | undefined = undefined;
  private nextId: number = 0;
  private snapshotRead: ReadRequest = new ReadRequest();
  private previewRead: ReadRequest = new ReadRequest();
  private previewResolve: ((frame: CameraPreviewFrame | undefined) => void) | undefined = undefined;
  private pending: PendingCommand[] = [];
  private failed: boolean = false;
  private previewGeneration: number = 0;
  private requestGeneration: number = 0;
  private readError: string = '';
  requestedTransport(): string { return 'fd'; }

  private resetReads(): void {
    this.snapshotRead.reset(); this.previewRead.reset();
    const resolve = this.previewResolve; this.previewResolve = undefined;
    if (resolve !== undefined) resolve(undefined);
  }
  private watch(read: ReadRequest, name: string): void {
    const id = read.id;
    read.timer = setTimeout(() => {
      read.timer = -1;
      if (read.id !== id) return;
      this.readError = name + '回复超时，已限制未完成请求；可用现有重启按钮恢复';
      this.status = this.readError;
      if (read.stale === 0) { read.stale = id; read.id = 0; }
      else read.paused = true; // One quarantine + one replacement, never a third.
      if (read === this.previewRead) {
        const resolve = this.previewResolve; this.previewResolve = undefined;
        if (resolve !== undefined) resolve(undefined);
      } else { this.capture.receiving = false; }
    }, CAMERA_READ_TIMEOUT_MS);
  }
  private staleReply(read: ReadRequest, id: number): boolean {
    if (read.stale !== id) return false;
    read.stale = 0;
    if (read.id === 0) read.paused = false;
    return true;
  }

  private ensureWorker(): void {
    if (this.thread !== undefined || this.failed) return;
    const thread = new worker.ThreadWorker('entry/ets/workers/CameraWorker.ets', { name: 'Cs30Camera' });
    this.thread = thread;
    thread.onmessage = (event: MessageEvents) => { this.receive(event.data as CameraReply); };
    thread.onerror = () => { this.fail('相机工作线程异常，请退出应用后重试'); };
    thread.onmessageerror = () => { this.fail('相机工作线程消息异常，请退出应用后重试'); };
    thread.onexit = () => { this.fail('相机工作线程已退出'); };
  }
  private fail(message: string): void {
    this.failed = true; this.status = message; this.path = '';
    this.resetReads();
    this.capture = emptyCapture(); this.capture.message = message; this.capture.code = 11;
    for (const command of this.pending) command.resolve(message);
    this.pending = [];
    const resolve = this.previewResolve; this.previewResolve = undefined;
    if (resolve !== undefined) resolve(undefined);
    // Never terminate/recreate a Worker whose OS operations may still be live.
  }
  private receive(reply: CameraReply): void {
    if (this.failed) return;
    if (!validCameraReply(reply)) { this.readError = '相机回复格式无效'; return; }
    if (this.staleReply(this.previewRead, reply.id) || this.staleReply(this.snapshotRead, reply.id)) return;
    const index = this.pending.findIndex((p: PendingCommand) => p.id === reply.id && p.operation === reply.operation);
    const preview = reply.id === this.previewRead.id && reply.operation === 'preview';
    const snapshot = reply.id === this.snapshotRead.id && reply.operation === 'snapshot';
    if (index < 0 && !preview && !snapshot) return;
    const s = reply.snapshot;
    this.status = s.status; this.path = s.path; this.callbacks = s.callbacks;
    this.callbackErrors = s.callbackErrors; this.capture = s.capture;
    if (reply.error !== '') this.readError = reply.error;
    else if (preview || index >= 0) this.readError = '';
    this.diagnostics = s.diagnostics + (this.readError === '' ? '' : '；' + this.readError);
    if (snapshot) {
      this.snapshotRead.clearTimer(); this.snapshotRead.id = 0;
      if (this.snapshotRead.stale === 0) this.snapshotRead.paused = false;
    }
    if (preview) {
      this.previewRead.clearTimer(); this.previewRead.id = 0;
      if (this.previewRead.stale === 0) this.previewRead.paused = false;
      const resolve = this.previewResolve;
      this.previewResolve = undefined;
      if (resolve !== undefined) resolve(reply.error === '' && this.requestGeneration === this.previewGeneration ? reply.frame : undefined);
    }
    if (index >= 0) {
      // A control reply is a Worker round trip; discard old read replies, never
      // cancel or replace a native USB operation based on a read timeout.
      this.resetReads();
      const p = this.pending[index]; this.pending.splice(index, 1); p.resolve(reply.error);
    }
    // A later successful round trip can deliver a lost control result. Only
    // explicit Worker completion acknowledges it; a timeout never does.
    for (const result of s.completed) {
      const completed = this.pending.findIndex((p: PendingCommand) => p.id === result.id && p.operation === result.operation);
      if (completed < 0) continue;
      this.resetReads();
      const p = this.pending[completed]; this.pending.splice(completed, 1); p.resolve(result.error);
    }
  }
  private send(operation: string, afterFrame: number = 0, channels: number = 3): number {
    this.ensureWorker();
    if (this.failed || this.thread === undefined) throw new Error(this.status);
    const id = ++this.nextId;
    const request: CameraRequest = { id: id, operation: operation, afterFrame: afterFrame, channels: channels };
    this.thread.postMessage(request);
    return id;
  }
  refresh(): void {
    if (this.thread === undefined || this.failed || this.snapshotRead.id !== 0 || this.snapshotRead.paused) return;
    try { this.snapshotRead.id = this.send('snapshot'); this.watch(this.snapshotRead, '状态'); }
    catch (e) { this.fail(cameraErrorText(e as Error)); }
  }
  cameraStatus(): CameraState { return this.capture; }
  cameraPreview(afterFrame: number, channels: number): Promise<CameraPreviewFrame | undefined> {
    if (this.previewRead.id !== 0 || this.previewRead.paused || this.thread === undefined || this.failed) return Promise.resolve(undefined);
    return new Promise<CameraPreviewFrame | undefined>((resolve) => {
      this.previewResolve = resolve; this.requestGeneration = this.previewGeneration;
      try { this.previewRead.id = this.send('preview', afterFrame, channels); this.watch(this.previewRead, '预览'); }
      catch (e) { this.fail(cameraErrorText(e as Error)); }
    });
  }
  private command(operation: string): Promise<string> {
    const stopping = operation === 'stop' || operation === 'shutdown';
    if ((!stopping && this.pending.length > 0) || this.pending.length >= 2)
      return Promise.resolve('相机正在处理操作，请稍后重试');
    this.previewGeneration++;
    return new Promise<string>((resolve) => {
      try { this.pending.push(new PendingCommand(this.send(operation), operation, resolve)); }
      catch (e) { resolve((e as Error).message); }
    });
  }
  async startSubmitTransfer(): Promise<string> { return this.command('connectFd'); }
  async restart(): Promise<string> { return this.command('restart'); }
  async stop(): Promise<void> {
    const error = await this.command('stop');
    if (error !== '') throw new Error(error);
  }
  async shutdown(): Promise<void> {
    if (this.thread !== undefined) {
      const error = await this.command('shutdown');
      if (error !== '') throw new Error(error);
    }
  }
}
export const cs30Usb = new Cs30Usb();
