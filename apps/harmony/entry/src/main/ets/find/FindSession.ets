import core, { CameraState } from 'libentry.so';
import { common } from '@kit.AbilityKit';
import { Trial, TargetBox } from './Trial';

// Require spatial agreement on two different captures. A miss clears immediately.
export function agrees(a: TargetBox, b: TargetBox): boolean {
  const w = Math.min(a.w,b.w), h = Math.min(a.h,b.h);
  return Math.abs(a.x-b.x) <= Math.min(0.14,0.6*w) &&
    Math.abs(a.y-b.y) <= Math.min(0.14,0.6*h) &&
    Math.max(a.w,b.w) <= 2*w && Math.max(a.h,b.h) <= 2*h;
}

export class FindSession {
  private trial: Trial | undefined = undefined;
  private target: string = '';
  private epoch: number = -1;
  private previous: TargetBox | undefined = undefined;
  private count: number = 0;
  private last: number = 0;
  private busy: boolean = false;
  private notify: (s: string) => void;
  private clearDots: () => void;
  private near: boolean = false;

  constructor(notify: (s: string) => void, clearDots: () => void) {
    this.notify = notify;
    this.clearDots = clearDots;
  }

  private clear(): void {
    this.previous = undefined;
    if (this.near) this.clearDots();
    this.near = false;
  }

  stop(): void {
    if (this.trial) {
      this.trial.cancelled = true;
      this.trial = undefined;
      core.findReset();
      core.streamRelease();
    }
    this.clear();
    this.target = '';
    this.last = 0;
    this.count = 0;
  }

  running(): boolean { return this.busy; }

  poll(ctx: common.UIAbilityContext, target: string, camera: CameraState): void {
    if (!target || target !== this.target || this.epoch !== camera.previewEpoch) this.stop();
    if (!target) return;
    if (!camera.receiving || camera.lastFrameAgeMs < 0 || camera.lastFrameAgeMs > 900) {
      this.stop();
      this.notify('等待 CS30 深度和彩色流');
      return;
    }
    if (this.last > 0 && Date.now()-this.last > 1800) {
      this.clear();
      core.findReset();
      this.last = 0;
      this.notify('等待新的彩色帧，已清除旧目标');
    }
    if (this.busy) return;
    if (!this.trial) {
      this.trial = new Trial(ctx);
      this.trial.streaming = true;
      this.target = target;
      this.epoch = camera.previewEpoch;
      this.notify('等待同步彩色和深度帧');
    }
    const frame = core.findTake();
    if (!frame) return;
    this.busy = true;
    this.step(this.trial,frame).catch((e: Error) => {
      this.notify('连续寻物异常：'+e.message);
    });
  }

  private async step(trial: Trial, frame: ArrayBuffer): Promise<void> {
    const start = Date.now();
    try {
      const result = await trial.snapshot(frame,this.target,false);
      if (trial !== this.trial) return;
      if (!trial.metrics.length) throw new Error(result);
      const b = trial.box;
      const prior = this.previous;
      const confirmed = b !== undefined && prior !== undefined && agrees(prior,b);
      const rect = confirmed && b ? b : new TargetBox();
      const range = core.findFinish(rect.x,rect.y,rect.w,rect.h,trial.width,trial.height);
      this.last = Date.now();
      if (range === '已失效' || range === '已超时' || range === '彩色尺寸不匹配') {
        this.clear();
        this.notify(range+'，等待新帧');
        return;
      }
      const near = range.includes('近距点位');
      if (this.near && !near) this.clearDots();
      this.near = near;
      this.previous = b;
      this.count++;
      const label = !b ? result : (confirmed ? result+' · '+range : '候选待下一帧确认');
      this.notify('第 '+this.count+' 帧 · '+label+'\n本次 '+(this.last-start)+' ms · '+trial.metrics.join('\n'));
    } catch (e) {
      if (this.trial === trial) {
        this.stop();
        core.submitText('不找了');
        this.notify('连续寻物停止：'+(e as Error).message);
      }
    } finally {
      this.busy = false;
    }
  }
}
