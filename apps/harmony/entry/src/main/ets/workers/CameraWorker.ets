import { worker, MessageEvents } from '@kit.ArkTS';
import nativeEntry from 'libentry.so';
import { NativeEntry, CameraState } from '../../cpp/types/libentry/index';
import { Cs30UsbController } from '../usb/Cs30UsbController';
import { CameraRequest, CameraReply, CameraSnapshot, emptyCapture,
  validCameraRequest, cameraErrorText, CameraCode, CameraControlResult, isCameraControl,
  CameraEngineStats, CameraGridDiagnostics } from '../usb/CameraMessages';

const core: NativeEntry = nativeEntry as NativeEntry;

// Only this environment owns the camera API and system pipe. The UI uses the
// same native Engine for BLE/grid operations but does not open a second camera.
const port = worker.workerPort;
const camera: Cs30UsbController = new Cs30UsbController();
const initError: string = core.init();
const completed: CameraControlResult[] = [];
let lastPerfAt: number = 0;
let lastPerfEpoch: number = -1;
let lastReceived: number = 0;
let lastProcessed: number = 0;
let lastComputeTotal: number = 0;
function logPerformance(capture: CameraState): void {
  const now = Date.now();
  if (now - lastPerfAt < 5000) return;
  try {
    const stats = JSON.parse(core.statsJson()) as CameraEngineStats;
    const sameSession = capture.previewEpoch === lastPerfEpoch;
    const seconds = sameSession && lastPerfAt > 0 ? (now - lastPerfAt) / 1000 : 0;
    const processed = stats.frames_processed - lastProcessed;
    console.info('[LTCameraCapture] ' + JSON.stringify({ transport: capture.transport,
      requestedTransport: camera.requestedTransport(),
      epoch: capture.previewEpoch, receiving: capture.receiving, code: capture.code,
      received: capture.receivedFrames, captureFrame: capture.captureFrameId,
      captureFps: seconds > 0 ? (capture.receivedFrames - lastReceived) / seconds : -1,
      processed: stats.frames_processed, processFps: seconds > 0 ? processed / seconds : -1,
      computeAverageMs: sameSession && processed > 0 ? (stats.total_process_ms - lastComputeTotal) / processed : -1,
      computeLastMs: stats.last_process_ms, computeMaxMs: stats.max_process_ms,
      queueWaitMs: stats.last_queue_wait_ms, resultAgeMs: stats.last_frame_age_ms,
      resultFrame: stats.last_processed_frame_id, captureAgeMs: capture.lastFrameAgeMs,
      busyReplaced: stats.frames_dropped_busy, callbacks: camera.callbacks, callbackErrors: camera.callbackErrors,
      diagnostics: camera.diagnostics }));
    const grid = JSON.parse(core.gridJson()) as CameraGridDiagnostics;
    console.info('[LTCameraGrid] ' + JSON.stringify({ epoch: capture.previewEpoch, frameId: grid.frame_id,
      status: grid.status, failure: grid.failure, counts: grid.counts, ground: grid.ground }));
    lastPerfAt = now; lastPerfEpoch = capture.previewEpoch; lastReceived = capture.receivedFrames;
    lastProcessed = stats.frames_processed; lastComputeTotal = stats.total_process_ms;
  } catch (e) { lastPerfAt = now; console.warn('[LTCameraCapture] ' + cameraErrorText(e as Error)); }
}
function snapshot(): CameraSnapshot {
  let capture: CameraState = emptyCapture();
  try { capture = core.cameraStatus(); }
  catch (e) { capture.code = CameraCode.IO_ERROR; capture.message = cameraErrorText(e as Error); }
  logPerformance(capture);
  return { status: camera.status, path: camera.path, callbacks: camera.callbacks,
    callbackErrors: camera.callbackErrors, diagnostics: camera.diagnostics, capture: capture, completed: completed.slice() };
}
async function handle(request: CameraRequest): Promise<void> {
  let error: string = initError;
  if (!validCameraRequest(request)) {
    if (request === undefined || request === null || !Number.isSafeInteger(request.id) || request.id <= 0) return;
    error = '相机请求参数无效';
  }
  if (error === '') {
    try {
      if (request.operation === 'connect' || request.operation === 'connectFd') error = await camera.startCapture();
      else if (request.operation === 'restart') error = await camera.restart();
      else if (request.operation === 'stop') await camera.stop();
      else if (request.operation === 'shutdown') await camera.shutdown();
      else if (request.operation !== 'snapshot' && request.operation !== 'preview') error = '未知相机命令';
      if (error === '' && ['connect', 'connectFd', 'restart'].indexOf(request.operation) >= 0) {
        const actual: CameraState = core.cameraStatus();
        const requested: string = camera.requestedTransport();
        console.info('[LTCameraMode] ' + JSON.stringify({ requested: requested,
          actual: actual.transport, receiving: actual.receiving, code: actual.code }));
        if (actual.transport !== requested) {
          error = '请求 ' + requested + ' 通道，但原生库报告 ' + (actual.transport ?? '未知') + '；已停止取流';
          try { await camera.stop(); }
          catch (e) { error += '；清理失败：' + cameraErrorText(e as Error); }
          camera.status = error;
        }
      }
    } catch (e) { error = cameraErrorText(e as Error); }
  }
  if (isCameraControl(request.operation)) {
    completed.push({ id: request.id, operation: request.operation, error: error });
    if (completed.length > 2) completed.shift();
  }
  const reply: CameraReply = { id: request.id, operation: request.operation, error: error, snapshot: snapshot() };
  if (request.operation === 'preview' && error === '') {
    try {
      reply.frame = core.cameraPreview(request.afterFrame, request.channels);
      if (reply.frame?.depthDiagnostics !== undefined) console.info('[LTCameraDepthNative] ' +
        JSON.stringify({ epoch: reply.frame.epoch, frameId: reply.frame.frameId, depth: reply.frame.depthDiagnostics }));
    }
    catch (e) { reply.error = cameraErrorText(e as Error); }
  }
  // Pull only: UI permits one outstanding preview. A hidden/slow page cannot
  // accumulate transferred JPEG/depth buffers in its message queue.
  try {
    if (reply.frame !== undefined) {
      reply.frame.workerSentAtMs = Date.now();
      port.postMessage(reply, [reply.frame.colorJpeg, reply.frame.depthRgba]);
    }
    else port.postMessage(reply);
  } catch (e) {
    // A failed transfer may detach buffers; the fallback owns no image data.
    reply.frame = undefined;
    const deliveryError = '发送相机回复失败：' + cameraErrorText(e as Error);
    // Delivery failure must not turn a successfully completed USB control
    // operation into a business failure (or hide its actual failure).
    if (isCameraControl(request.operation)) reply.snapshot.diagnostics += '；' + deliveryError;
    else reply.error = deliveryError;
    try { port.postMessage(reply); }
    catch (fallback) { console.error('相机回复无法送达：' + cameraErrorText(fallback as Error)); }
  }
}
port.onmessage = (event: MessageEvents) => {
  handle(event.data as CameraRequest).catch((e: Error) => { console.error('相机 Worker 请求失败：' + e.message); });
};
