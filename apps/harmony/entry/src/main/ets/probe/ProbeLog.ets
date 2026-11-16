/**
 * 平板一次测全：日志。每行同时写到屏幕和应用沙箱 files/probe/probe_log.txt。
 */
import { fileIo as fs } from '@kit.CoreFileKit';

export class ProbeLog {
  lines: string[] = [];
  dir: string = '';
  onChange: () => void = () => {
  };
  private t0: number = Date.now();

  open(filesDir: string): void {
    this.dir = `${filesDir}/probe`;
    this.mkdir(this.dir);
    this.add(`==== 开始 ${new Date().toString()} ====`);
  }

  mkdir(path: string): void {
    try {
      if (!fs.accessSync(path)) {
        fs.mkdirSync(path);
      }
    } catch (e) {
    }
  }

  add(text: string): void {
    const line = `[${((Date.now() - this.t0) / 1000).toFixed(1)}] ${text}`;
    this.lines.push(line);
    if (this.dir !== '') {
      try {
        const f = fs.openSync(`${this.dir}/probe_log.txt`,
          fs.OpenMode.CREATE | fs.OpenMode.WRITE_ONLY | fs.OpenMode.APPEND);
        fs.writeSync(f.fd, line + '\n');
        fs.closeSync(f);
      } catch (e) {
      }
    }
    this.onChange();
  }

  /** 存一个二进制文件到 files/probe/ 下，返回空串表示成功 */
  writeBytes(name: string, data: ArrayBuffer): string {
    try {
      const f = fs.openSync(`${this.dir}/${name}`, fs.OpenMode.CREATE | fs.OpenMode.WRITE_ONLY | fs.OpenMode.TRUNC);
      fs.writeSync(f.fd, data);
      fs.closeSync(f);
      return '';
    } catch (e) {
      return JSON.stringify(e);
    }
  }

  tail(count: number): string {
    const from = this.lines.length > count ? this.lines.length - count : 0;
    return this.lines.slice(from).join('\n');
  }
}

export function sleepMs(ms: number): Promise<void> {
  return new Promise<void>((resolve) => {
    setTimeout(resolve, ms);
  });
}

export function errText(e: Object | null | undefined): string {
  try {
    return JSON.stringify(e);
  } catch (x) {
    return '（错误对象转不成文字）';
  }
}
