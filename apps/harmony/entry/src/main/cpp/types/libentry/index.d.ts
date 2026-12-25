// libentry.so（apps/harmony/entry/src/main/cpp/napi_init.cpp）导出的接口。
export interface ProtocolInfo {
  vendorId: number;
  productId: number;
  isoEndpoint: number;
  controlTimeoutMs: number;
  libusbAvailable: boolean;
}

export interface StartupStep {
  kind: string;  // 'control' | 'alt' | 'queue_iso'
  isIn: boolean;
  requestType: number;
  request: number;
  value: number;
  index: number;
  length: number;
  data: ArrayBuffer;  // OUT 请求的数据（IN 请求为空）
  interfaceNumber: number;
  altSetting: number;
  isoTransfers: number;
  isoTransferBytes: number;
  isoPackets: number;
  isoTimeoutMs: number;
  settleMs: number;  // 这一步之后、下一步之前要等的毫秒数
}

export const init: () => string;
export const protocolInfo: () => ProtocolInfo;
export const startupStepCount: () => number;
export const startupStep: (index: number) => StartupStep;
export const onStartupResponse: (index: number, data: ArrayBuffer) => string;
export const finishStartup: () => string;
export const resetStream: () => void;
// descs：每 3 个数一组 [申请长度, 实际长度, 状态]
export const pushIsoTransfer: (buffer: ArrayBuffer, descs: Int32Array) => void;
export const gridJson: () => string;
export const statsJson: () => string;
export const deviceSummary: () => string;
export const configText: () => string;
export const configUnknownPolicy: () => number;
export const encodeLatest: (policy: number) => ArrayBuffer | undefined;
// 新板 PCB1_2：10 字节；出行图按 C4-AI 决赛版拼帧（信号位 = 主阵缩略），超过 tactile.max_raised_dots 点按规则少凸
export const encodeLatestPcb12: (policy: number) => ArrayBuffer | undefined;
export const lastError: () => string;
export const planeCheck: () => string;
export const saveLatestFrame: (path: string) => string;
export const processFrameFile: (path: string) => string;
export const openFd: (fd: number) => string;
export const closeFd: () => void;
export const libusbLog: () => string;

export const startImu: () => string;
export const stopImu: () => void;
export const pushImuNotify: (data: ArrayBuffer) => void;
export const latestImu: () => string;
export interface RecordingStats {
  active: boolean;
  frames_written: number;
  imu_notifies_written: number;
  frames_dropped: number;
  imu_notifies_dropped: number;
  bytes_written: number;
}
export const recordingTask: (operation: string, directory: string, note: string) => Promise<string>;
export const recordingStats: () => string;
export interface InteractionState {
  mode: number;
  revision: number;
  announcementId: number;
  announcement: string;
  unavailable: string;
  target: string;
  transcript: string;
  frameAvailable: boolean;
  speechReady: boolean;
  listening: boolean;
  waitingForWake: boolean;
  wakeId: number;
  speechError: string;
  helpRequestId: number;
  alignStairs: boolean;
}
export interface VoiceTaskResult { error: string; audio?: ArrayBuffer; }
export const interactionState: () => string;
export const submitText: (text: string) => string;
export const handleButton: () => void;
export const voiceBegin: (mode?: string) => string;
export const voiceCancel: () => void;
export const voiceTask: (operation: string, text: string, pcm: ArrayBuffer) => Promise<VoiceTaskResult>;

export interface CameraUsbDevice { id: string; authorized: boolean; }
export interface CameraResult { code: number; message: string; }
export interface CameraState extends CameraResult {
  transport?: string;
  receiving: boolean;
  diagnostics: string;
  previewEpoch: number;
  receivedFrames: number;
  captureFrameId: number;
  previewCopies: number;
  lastFrameAgeMs: number;
}
// Parsed uint16 millimetres (the capture parser already maps <=10 to zero).
// Sampled at most once per five seconds, independently of Image load success.
export interface CameraDepthDiagnostics {
  pixels: number;
  zeroPixels: number;
  belowPreviewPixels: number;
  inPreviewPixels: number;
  abovePreviewPixels: number;
  minNonZeroMm: number;
  maxMm: number;
  samplesMm: number[];
  previewPixels: number;
  previewNonBlackPixels: number;
  previewMinGray: number;
  previewMaxGray: number;
  previewGrayHash: number;
}
export interface CameraPreviewFrame {
  epoch: number;
  frameId: number;
  colorWidth: number;
  colorHeight: number;
  colorJpeg: ArrayBuffer;
  depthWidth: number;
  depthHeight: number;
  depthRgba: ArrayBuffer;
  depthDiagnostics?: CameraDepthDiagnostics;
  captureAgeMs?: number; // Complete native frame -> native preview return.
  nativePreviewMs?: number;
  workerSentAtMs?: number;
}
export interface CameraUsbCommand {
  requestId: number;
  operation: number; // 0=enumerate, 1=open, 7=close, 8=get borrowed FD (Int32 reply).
  deviceId: string;
  nativeReleased: boolean; // CLOSE only, after native drain and local release.
  deviceRemoved: boolean; // Native libusb has positively reported NO_DEVICE.
}
export const cameraSetUsbHandler: (handler: (command: CameraUsbCommand) => void) => void;
// USB/camera APIs below belong to CameraWorker only; UI uses Cs30Usb's cache.
export const cameraCompleteUsb: (id: number, code: number, message: string, data: ArrayBuffer, devices: CameraUsbDevice[]) => void;
export const cameraOperation: (operation: string, deviceId: string, color: boolean) => Promise<CameraResult>;
// connect/connectFd both use the complete FD dual-stream SensorAdapter.
export const cameraStatus: () => CameraState;
// Demand-driven preview snapshot; 1=color, 2=depth, 3=both (default).
// Undefined after stop/reset/disconnect or while waiting for a newer snapshot.
export const cameraPreview: (afterFrameId: number, channels?: number) => CameraPreviewFrame | undefined;

export const configureImuDepth: (axes: string, height: number) => string;
export const configureRotation: (configText: string) => string;
export const referenceRotation: () => string;
export const startRotationLog: (path: string) => string;
export const stopRotationLog: () => string;
export const rotationSnapshot: () => string;
export interface EdgePrediction {
  data: ArrayBuffer;
  loadMs: number;
  predictMs: number[];
  pssKiB: number;
}
export const edgeRun: (id: number, model: ArrayBuffer, batch: ArrayBuffer, samples?: number) => Promise<EdgePrediction>;

export const streamRun: (id: number, model: ArrayBuffer, input: ArrayBuffer) => Promise<EdgePrediction>;
export const streamRelease: () => void;
export const findTake: () => ArrayBuffer | undefined;
export const findProcess: (rgba: ArrayBuffer, width: number, height: number, directory: string) => Promise<string>;
export const findReset: () => void;

// The native loader exposes the N-API exports as the default module object.
export interface NativeEntry {
  init: () => string;
  protocolInfo: () => ProtocolInfo;
  startupStepCount: () => number;
  startupStep: (index: number) => StartupStep;
  onStartupResponse: (index: number, data: ArrayBuffer) => string;
  finishStartup: () => string;
  resetStream: () => void;
  pushIsoTransfer: (buffer: ArrayBuffer, descs: Int32Array) => void;
  gridJson: () => string;
  statsJson: () => string;
  deviceSummary: () => string;
  configText: () => string;
  configUnknownPolicy: () => number;
  encodeLatest: (policy: number) => ArrayBuffer | undefined;
  encodeLatestPcb12: (policy: number) => ArrayBuffer | undefined;
  lastError: () => string;
  planeCheck: () => string;
  saveLatestFrame: (path: string) => string;
  processFrameFile: (path: string) => string;
  openFd: (fd: number) => string;
  closeFd: () => void;
  libusbLog: () => string;
  startImu: () => string;
  stopImu: () => void;
  pushImuNotify: (data: ArrayBuffer) => void;
  latestImu: () => string;
  recordingTask: (operation: string, directory: string, note: string) => Promise<string>;
  recordingStats: () => string;
  interactionState: () => string;
  submitText: (text: string) => string;
  handleButton: () => void;
  voiceBegin: (mode?: string) => string;
  voiceCancel: () => void;
  voiceTask: (operation: string, text: string, pcm: ArrayBuffer) => Promise<VoiceTaskResult>;
  cameraSetUsbHandler: (handler: (command: CameraUsbCommand) => void) => void;
  cameraCompleteUsb: (id: number, code: number, message: string, data: ArrayBuffer, devices: CameraUsbDevice[]) => void;
  cameraOperation: (operation: string, deviceId: string, color: boolean) => Promise<CameraResult>;
  cameraStatus: () => CameraState;
  cameraPreview: (afterFrameId: number, channels?: number) => CameraPreviewFrame | undefined;
  configureImuDepth: (axes: string, height: number) => string;
  configureRotation: (configText: string) => string;
  referenceRotation: () => string;
  startRotationLog: (path: string) => string;
  stopRotationLog: () => string;
  rotationSnapshot: () => string;
  edgeRun: (id: number, model: ArrayBuffer, batch: ArrayBuffer, samples?: number) => Promise<EdgePrediction>;
  streamRun: (id: number, model: ArrayBuffer, input: ArrayBuffer) => Promise<EdgePrediction>;
  streamRelease: () => void;
  findTake: () => ArrayBuffer | undefined;
  trialPin: (id: number, jpeg: ArrayBuffer) => boolean;
  findSingle: (rgba: ArrayBuffer, width: number, height: number, directory: string, target: string) => Promise<string>;
  readText: (rgba: ArrayBuffer, width: number, height: number, directory: string) => Promise<string>;
  trialRange: (x: number, y: number, w: number, h: number) => number;
  findProcess: (rgba: ArrayBuffer, width: number, height: number, directory: string) => Promise<string>;
  findReset: () => void;
}

declare const core: NativeEntry;
export default core;
