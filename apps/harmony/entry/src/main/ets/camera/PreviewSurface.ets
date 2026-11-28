import { image } from '@kit.ImageKit';

export class PreviewTile {
  token: number;
  map: image.PixelMap | undefined;
  constructor(token: number = 0, map: image.PixelMap | undefined = undefined) { this.token = token; this.map = map; }
}
export class PreviewView {
  revision: number;
  front: number;
  first: PreviewTile;
  second: PreviewTile;
  constructor(revision: number = 0, front: number = -1,
    first: PreviewTile = new PreviewTile(), second: PreviewTile = new PreviewTile()) {
    this.revision = revision; this.front = front; this.first = first; this.second = second;
  }
}

// Image readiness and UI commits are independent acknowledgements. A rendered
// UI frame alone never promotes an unloaded source or increments presentation.
export class PreviewSurface {
  private slots: PreviewTile[] = [new PreviewTile(), new PreviewTile()];
  private front: number = -1;
  private back: number = 0;
  private revision: number = 0;
  private phase: string = 'idle';
  private bound: number[] = [];
  private resetTokens: number[] = [];
  private retiring: number = 0;
  private queued: PreviewTile | undefined = undefined;
  private readyToken: number = 0;
  private failedToken: number = 0;
  private failureMessage: string = '';
  private change: (view: PreviewView) => void;
  private attach: (token: number) => void;
  private detach: (token: number) => void;
  private displayed: (token: number) => void;
  private rejected: (token: number, message: string) => void;
  private wake: (revision: number) => void;
  constructor(change: (view: PreviewView) => void, attach: (token: number) => void,
    detach: (token: number) => void, displayed: (token: number) => void,
    rejected: (token: number, message: string) => void, wake: (revision: number) => void) {
    this.change = change; this.attach = attach; this.detach = detach; this.displayed = displayed;
    this.rejected = rejected; this.wake = wake;
  }
  private bind(token: number): void {
    if (token === 0 || this.bound.indexOf(token) >= 0) return;
    this.bound.push(token); this.attach(token);
  }
  private unbind(token: number): void {
    const index = this.bound.indexOf(token);
    if (index < 0) return;
    this.bound.splice(index, 1); this.detach(token);
  }
  private emit(): void {
    this.change(new PreviewView(++this.revision, this.front, this.slots[0], this.slots[1]));
  }
  offer(tile: PreviewTile): void {
    if (tile.token === 0 || tile.map === undefined) return;
    if (this.slots.some((s: PreviewTile) => s.token === tile.token) || this.queued?.token === tile.token) return;
    // CameraPreview allows one presentation per channel. Only a reconnect can
    // offer a new source while an earlier reset is awaiting a UI commit.
    if (this.phase === 'reset') { this.queued = tile; this.bind(tile.token); return; }
    if (this.phase !== 'idle') return;
    this.back = this.front === 0 ? 1 : 0;
    this.slots[this.back] = tile; this.bind(tile.token);
    this.readyToken = 0; this.failedToken = 0; this.failureMessage = '';
    this.phase = 'load'; this.emit();
  }
  loaded(slot: number, token: number, status: number, width: number, height: number,
    contentWidth: number, contentHeight: number): boolean {
    if (this.phase !== 'load' || slot !== this.back || token !== this.slots[this.back].token ||
      token === 0 || this.readyToken === token || this.failedToken !== 0) return false;
    // Stage 0 only reports loaded data and can precede a decoding failure.
    // Require the documented decoded stage and valid source dimensions.
    // Drawn-content dimensions can still be zero before the next layout pass;
    // the independent UI commit fence handles that stage.
    if (status !== 1 ||
      ![width, height].every((n: number) => Number.isFinite(n) && n > 0)) return false;
    this.readyToken = token;
    // syncLoad may call back during a UI update. Defer observable state changes
    // to the next frame instead of mutating @State while Image is building.
    this.wake(this.revision); return true;
  }
  failed(slot: number, token: number, message: string): boolean {
    if (this.phase !== 'load' || slot !== this.back || token !== this.slots[this.back].token ||
      token === 0 || this.failedToken !== 0) return false;
    this.failedToken = token; this.failureMessage = message;
    this.wake(this.revision); return true;
  }
  clear(): void {
    if (this.phase === 'reset' && this.queued === undefined) return;
    this.resetTokens = this.bound.slice(); this.queued = undefined;
    this.slots = [new PreviewTile(), new PreviewTile()];
    this.front = -1; this.retiring = 0; this.readyToken = 0; this.failedToken = 0;
    this.phase = 'reset'; this.emit();
  }
  committed(revision: number): void {
    if (revision !== this.revision) return;
    if (this.phase === 'reset') {
      for (const token of this.resetTokens) this.unbind(token);
      this.resetTokens = []; this.phase = 'idle';
      const next = this.queued; this.queued = undefined;
      if (next !== undefined) this.offer(next);
    } else if (this.phase === 'load') {
      if (this.failedToken !== 0) {
        this.retiring = this.failedToken; this.slots[this.back] = new PreviewTile();
        this.phase = 'reject'; this.emit(); return;
      }
      if (this.readyToken !== this.slots[this.back].token) return;
      // Both sources stay bound while the prepared back slot becomes front.
      this.front = this.back; this.phase = 'swap'; this.emit();
    } else if (this.phase === 'swap') {
      const old = this.front === 0 ? 1 : 0;
      this.retiring = this.slots[old].token;
      if (this.retiring !== 0) {
        this.slots[old] = new PreviewTile(); this.phase = 'clear'; this.emit();
      } else this.finish();
    } else if (this.phase === 'clear') {
      // The old slot has committed an empty source. Only now release its map.
      this.unbind(this.retiring); this.retiring = 0; this.finish();
    } else if (this.phase === 'reject') {
      const token = this.retiring, message = this.failureMessage;
      this.unbind(token); this.retiring = 0; this.readyToken = 0; this.failedToken = 0;
      this.phase = 'idle'; this.rejected(token, message);
    }
  }
  private finish(): void {
    this.phase = 'idle'; this.displayed(this.slots[this.front].token);
  }
}
