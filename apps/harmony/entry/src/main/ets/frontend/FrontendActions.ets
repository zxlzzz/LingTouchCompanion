import { frontendState, TravelMode } from './FrontendState';

// Integration hooks: intentionally no speech, recognition, camera or BLE calls.
export class FrontendActions {
  onSpeak: () => void = () => {};
  onRepeat: () => void = () => {};
  onEndFind: () => void = () => {};
  onHandleTest: () => void = () => {};
  onModeChanged: (mode: TravelMode) => void = () => {};

  selectMode(mode: TravelMode): void {
    if (frontendState.mode === mode) { return; }
    frontendState.mode = mode;
    this.onModeChanged(mode);
  }
}

export const frontendActions: FrontendActions = new FrontendActions();
