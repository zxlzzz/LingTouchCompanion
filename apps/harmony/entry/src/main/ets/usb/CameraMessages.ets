import { CameraState, CameraPreviewFrame } from '../../cpp/types/libentry/index';
import { BusinessError } from '@kit.BasicServicesKit';

// FD is the only capture transport. System USB supplies permission and the fd.
export const CAMERA_READ_TIMEOUT_MS: number = 2500;
export interface CameraGridCounts {
  pixels: number;
  value_valid: number;
  after_wrap: number;
  after_flying: number;
  in_grid: number;
}
export interface CameraGroundDiagnostics { ok: boolean; candidates: number; inliers: number; }
export interface CameraGridDiagnostics {
  status: string;
  failure: string;
  frame_id: number | null;
  counts: CameraGridCounts;
  ground: CameraGroundDiagnostics;
}
export class CameraCode {
  static readonly OK: number = 0;
  static readonly OPEN_FAILED: number = 3;
  static readonly START_FAILED: number = 5;
  static readonly DISCONNECTED: number = 8;
  static readonly INTERRUPTED: number = 9;
  static readonly IO_ERROR: number = 11;
}
export class UsbOperation {
  static readonly ENUMERATE: number = 0;
  static readonly OPEN: number = 1;
  static readonly CLOSE: number = 7;
  static readonly GET_FD: number = 8;
}
export function cameraErrorText(error: Error): string {
  if (error === undefined || error === null) return '未知错误';
  const detail = error as BusinessError;
  const message = typeof detail.message === 'string' ? detail.message : '未知错误';
  return (typeof detail.code === 'number' ? detail.code + ' ' : '') + message;
}
export interface CameraRequest {
  id: number;
  operation: string;
  afterFrame: number;
  channels: number;
}
export interface CameraSnapshot {
  status: string;
  path: string;
  callbacks: number;
  callbackErrors: number;
  diagnostics: string;
  capture: CameraState;
  completed: CameraControlResult[];
}
export interface CameraControlResult { id: number; operation: string; error: string; }
export interface CameraReply {
  id: number;
  operation: string;
  error: string;
  snapshot: CameraSnapshot;
  frame?: CameraPreviewFrame;
}
export interface CameraEngineStats {
  frames_processed: number;
  frames_dropped_busy: number;
  last_process_ms: number;
  total_process_ms: number;
  max_process_ms: number;
  last_queue_wait_ms: number;
  last_frame_age_ms: number;
  last_processed_frame_id: number;
}
export function validCameraRequest(request: CameraRequest): boolean {
  if (request === undefined || request === null || typeof request !== 'object') return false;
  const operations: string[] = ['connect', 'connectFd', 'restart', 'stop', 'shutdown', 'snapshot', 'preview'];
  return Number.isSafeInteger(request.id) && request.id > 0 && operations.indexOf(request.operation) >= 0 &&
    Number.isSafeInteger(request.afterFrame) && request.afterFrame >= 0 &&
    Number.isInteger(request.channels) && request.channels >= 1 && request.channels <= 3;
}
export function isCameraControl(operation: string): boolean {
  return ['connect', 'connectFd', 'restart', 'stop', 'shutdown'].indexOf(operation) >= 0;
}
export function validCameraReply(reply: CameraReply): boolean {
  if (reply === undefined || reply === null || typeof reply !== 'object' ||
    !Number.isSafeInteger(reply.id) || reply.id <= 0 || typeof reply.operation !== 'string' ||
    typeof reply.error !== 'string') return false;
  const snapshot = reply.snapshot;
  if (snapshot === undefined || snapshot === null || typeof snapshot.status !== 'string' ||
    typeof snapshot.path !== 'string' || typeof snapshot.diagnostics !== 'string') return false;
  const state = snapshot.capture;
  if (!Array.isArray(snapshot.completed) || snapshot.completed.length > 2) return false;
  for (const result of snapshot.completed) {
    if (result === undefined || result === null || !Number.isSafeInteger(result.id) || result.id <= 0 ||
      !isCameraControl(result.operation) || typeof result.error !== 'string') return false;
  }
  return state !== undefined && state !== null && typeof state.receiving === 'boolean' &&
    Number.isSafeInteger(state.previewEpoch) && state.previewEpoch >= 0 &&
    Number.isSafeInteger(state.captureFrameId) && state.captureFrameId >= 0;
}
export function emptyCapture(): CameraState {
  return { code: 0, message: '未连接', receiving: false, diagnostics: '', previewEpoch: 0,
    receivedFrames: 0, captureFrameId: 0, previewCopies: 0, lastFrameAgeMs: -1 };
}
