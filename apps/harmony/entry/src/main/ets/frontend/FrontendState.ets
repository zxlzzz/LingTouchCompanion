export type TravelMode = 'travel' | 'find' | 'navigate';
export type OutputChannel = 'voice' | 'tactile';

export interface RecognitionBox {
  id: string;
  label: string;
  value: string;
  warning: boolean;
  // Normalized coordinates, with separate compositions from the phone/pad drafts.
  x: number;
  y: number;
  width: number;
  height: number;
  labelX: number;
  padX: number;
  padY: number;
  padWidth: number;
  padHeight: number;
}

export interface DeviceValue { key: string; value: string; }
export interface DeviceStatus { id: string; name: string; status: string; values: DeviceValue[]; }
export interface PipelineStage { number: string; name: string; kit: string; padKit: string; ms: number; }

// The only product state. Producers replace array entries/arrays when updating nested records.
@ObservedV2
export class FrontendState {
  @Trace mode: TravelMode = 'travel';
  @Trace companion: boolean = false;
  @Trace settingsOpen: boolean = false;
  @Trace statusText: string = '';
  @Trace announcementTitle: string = '';
  @Trace announcementMain: string = '';
  @Trace announcementDetail: string = '';
  @Trace channel: OutputChannel = 'voice';
  @Trace dots: boolean[] = Array<boolean>(54).fill(false);
  @Trace signals: boolean[] = Array<boolean>(6).fill(false);
  @Trace dotSummary: string = '';
  @Trace signalSummary: string = '';
  @Trace nearGrid: boolean = false;
  @Trace rangeText: string = '';
  @Trace padRangeText: string = '';
  @Trace boxes: RecognitionBox[] = [];
  @Trace cameraLabel: string = '';
  @Trace cameraStatus: string = '';
  @Trace cameraSummary: string = '';
  @Trace findTarget: string = '';
  @Trace findPhase: string = '';
  @Trace bearingDegrees: number = 0;
  @Trace distanceMeters: number = 0;
  @Trace heightMeters: number = 0;
  @Trace devices: DeviceStatus[] = [];
  @Trace stages: PipelineStage[] = [];
  @Trace pipelineMs: number = 0;
  @Trace pipelineDescription: string = '';
  @Trace kits: string[] = [];
  @Trace padKits: string[] = [];
}

export const frontendState: FrontendState = new FrontendState();
