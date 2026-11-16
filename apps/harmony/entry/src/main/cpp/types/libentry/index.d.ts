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

export const init: (findOnly?: boolean) => string;
export const protocolInfo: () => ProtocolInfo;
export const startupStepCount: () => number;
export const startupStep: (index: number) => StartupStep;
export const onStartupResponse: (index: number, data: ArrayBuffer) => string;
export const finishStartup: () => string;
export const resetStream: () => void;
// descs：每 3 个数一组 [申请长度, 实际长度, 状态]
export const pushIsoTransfer: (buffer: ArrayBuffer, descs: Int32Array) => void;
// 下次开流是否同时开彩色；开流中改不生效
export const setColorEnabled: (on: boolean) => void;
// 比上次取走的更新的一张 640×480 JPEG；没有新的返回 undefined
export const latestColorJpeg: () => ArrayBuffer | undefined;
export interface FindPair { id: number; jpeg: ArrayBuffer; ageMs: number; }
export const latestFindPair: (after: number, previewOnly?: boolean) => FindPair | undefined;
export interface TravelResult { cells: string; error: string; }
export const travelDepth: (id: number, process: boolean) => Promise<TravelResult> | undefined;
export const resetTravelHistory: () => void;
export const locateFind: (id: number, x0: number, y0: number, x1: number, y1: number,
  rgba: ArrayBuffer, cellMeters: number, autoFine: boolean, contactOnly: boolean, category: number, temporal: boolean, reset: boolean) => string;
// 把最近一对同帧的彩色和深度存成 prefix.jpg、prefix.depth.raw；空串表示成功
export const saveColorPair: (prefix: string) => string;
export const gridJson: () => string;
export const statsJson: () => string;
export const deviceSummary: () => string;
export const configText: () => string;
export const configUnknownPolicy: () => number;
export const encodeLatest: (policy: number) => ArrayBuffer | undefined;
export const lastError: () => string;
export const planeCheck: () => string;
export const saveLatestFrame: (path: string) => string;
export const processFrameFile: (path: string) => string;
export const openFd: (fd: number) => Promise<string>;
export const closeFd: () => Promise<string>;
export const fdTransportIssue: () => string;
export const libusbLog: () => string;

export const startImu: () => string;
export const stopImu: () => void;
export const pushImuNotify: (data: ArrayBuffer) => void;
export const latestImu: () => string;
