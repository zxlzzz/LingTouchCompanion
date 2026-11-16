import { frontendState, TravelMode } from './FrontendState';
import { frontendActions } from './FrontendActions';

// All illustrative values come from design/*.dc.html. Remove this bootstrap when
// a real producer writes frontendState; the views and action hooks stay unchanged.
let initialized: boolean = false;

function showMode(mode: TravelMode): void {
  const s = frontendState;
  s.channel = 'voice';
  s.nearGrid = mode === 'find';
  s.findTarget = mode === 'find' ? '杯子' : '';
  s.findPhase = mode === 'find' ? '已到跟前' : '';
  s.bearingDegrees = mode === 'find' ? 18 : 0;
  s.distanceMeters = mode === 'find' ? 0.62 : 0;
  s.heightMeters = mode === 'find' ? 0.74 : 0;
  s.announcementTitle = mode === 'find' ? '寻找：杯子 · 已到跟前' :
    mode === 'navigate' ? '导航 · 等待目的地' : '出行中 · 正在播报';
  s.announcementMain = mode === 'find' ? '右前方 0.6 米，在桌面上。' :
    mode === 'navigate' ? '说出目的地' : '右前方有人靠近，请稍向左。';
  s.announcementDetail = mode === 'find' ? '伸手摸手柄凸起的地方，那就是杯子的位置。' :
    mode === 'navigate' ? '' : '左前方两米有椅子，已在手柄上凸起。';
  const rows: string[] = mode === 'find' ?
    ['000000000', '000000000', '000001100', '000001100', '000000000', '000000000'] :
    mode === 'navigate' ? Array<string>(6).fill('000000000') :
    ['000000011', '000000011', '001100000', '001100000', '000000000', '000000000'];
  s.dots = rows.join('').split('').map((v: string) => v === '1');
  s.signals = (mode === 'navigate' ? '000000' : '101010').split('').map((v: string) => v === '1');
  s.signalSummary = mode === 'navigate' ? '信号位全部落下' : '信号位第一、第三、第五点凸起';
  s.dotSummary = mode === 'find' ? '手柄上凸起：右前方一处，表示杯子位置。近距细格，每格五厘米。' :
    mode === 'navigate' ? '手柄触点全部落下，等待目的地。' :
    '手柄上凸起：左前方一处椅子，右前方一处靠近的行人，共两处、八个触点。';
  s.rangeText = '前方 1.0–3.4 m';
  s.padRangeText = '前方 1.0–3.4 m · 左右各 1.8 m';
  s.cameraLabel = mode === 'find' ? '相机实时画面' : '头戴相机画面';
  s.cameraSummary = mode === 'find' ? '相机画面占位，识别到杯子，置信度0.93，右偏18度，距离0.62米，高0.74米。' :
    mode === 'navigate' ? '头戴相机画面占位。' : '头戴相机画面占位，左前方椅子2.3米，右前方行人靠近3.1米。';
  s.boxes = mode === 'find' ? [{ id: 'cup', label: '杯子', value: '0.93', warning: false,
    x: 214 / 358, y: 80 / 206, width: 60 / 358, height: 72 / 206, labelX: 214 / 358,
    padX: 520 / 920, padY: 230 / 580, padWidth: 120 / 920, padHeight: 150 / 580 }] :
    mode === 'navigate' ? [] : [
      { id: 'chair', label: '椅子', value: '2.3m', warning: false,
        x: 74 / 358, y: 74 / 186, width: 64 / 358, height: 84 / 186, labelX: 74 / 358,
        padX: 200 / 920, padY: 240 / 580, padWidth: 150 / 920, padHeight: 200 / 580 },
      { id: 'person', label: '行人靠近', value: '3.1m', warning: true,
        x: 236 / 358, y: 48 / 186, width: 42 / 358, height: 110 / 186, labelX: 206 / 358,
        padX: 560 / 920, padY: 140 / 580, padWidth: 96 / 920, padHeight: 250 / 580 }
    ];
}

export function initializeDemo(): void {
  if (initialized) { return; }
  initialized = true;
  const s = frontendState;
  s.statusText = '手柄已连接，相机正常';
  s.cameraStatus = '手柄、相机正常';
  s.devices = [
    { id: 'handle', name: '触觉手柄', status: '已连接', values: [
      { key: '设备', value: 'LingTouch-PCB12' }, { key: '模组', value: '9 + 1 信号位' },
      { key: '电量', value: '82%' }, { key: '刷新确认', value: '38 ms' }] },
    { id: 'camera', name: '头戴深度相机', status: '取流中', values: [
      { key: '接口', value: 'USB 等时传输' }, { key: '分辨率', value: '640×480' },
      { key: '帧率', value: '30 fps' }, { key: '标定', value: '已加载' }] },
    { id: 'pose', name: '姿态传感器', status: '已连接', values: [
      { key: '俯仰', value: '-18.2°' }, { key: '横滚', value: '1.4°' },
      { key: '航向', value: '272°' }, { key: '连接', value: '蓝牙' }] }
  ];
  s.stages = [
    { number: '01', name: '取流与拆帧', kit: 'USB Service Kit', padKit: 'USB Service Kit · 等时传输', ms: 4 },
    { number: '02', name: '去畸变与反投影', kit: 'SpatialCore 几何模块', padKit: 'SpatialCore 几何模块', ms: 9 },
    { number: '03', name: '地面拟合与姿态融合', kit: 'RANSAC + 姿态传感器', padKit: 'RANSAC + 姿态传感器', ms: 12 },
    { number: '04', name: '9×6 空间栅格', kit: '40 cm 格', padKit: '40 cm 格 · 0 / 1 / 未知', ms: 6 },
    { number: '05', name: '目标识别', kit: 'MindSpore Lite · NPU', padKit: 'MindSpore Lite · NPU', ms: 21 },
    { number: '06', name: 'Agent 仲裁与编码', kit: '语音/触觉通道 · BLE', padKit: '语音 / 触觉通道 · BLE 帧', ms: 11 }
  ];
  s.pipelineMs = 63;
  s.pipelineDescription = '全部在本机运行，断网可用';
  s.kits = ['ArkUI', 'USB Service Kit', 'Connectivity Kit', 'MindSpore Lite Kit',
    'Core Speech Kit', 'Background Tasks Kit', 'Map Kit'];
  s.padKits = s.kits.map((kit: string) => kit === 'Connectivity Kit' ? 'Connectivity Kit · BLE' : kit);
  showMode(s.mode);
  frontendActions.onModeChanged = showMode;
}
