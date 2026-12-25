import nativeEntry from 'libentry.so';
import { EdgePrediction, NativeEntry } from '../../cpp/types/libentry/index';
import { common } from '@kit.AbilityKit';
import { image } from '@kit.ImageKit';
import { util } from '@kit.ArkTS';

const core: NativeEntry = nativeEntry as NativeEntry;

export const COCO: string[] = '人 自行车 汽车 摩托车 飞机 公交车 火车 卡车 船 红绿灯 消防栓 停止标志 停车计时器 长椅 鸟 猫 狗 马 羊 牛 大象 熊 斑马 长颈鹿 书包 雨伞 手提包 领带 行李箱 飞盘 双板滑雪板 单板滑雪板 球 风筝 棒球棒 棒球手套 滑板 冲浪板 网球拍 瓶子 酒杯 杯子 叉子 刀 勺子 碗 香蕉 苹果 三明治 橙子 西兰花 胡萝卜 热狗 披萨 甜甜圈 蛋糕 椅子 沙发 盆栽 床 餐桌 马桶 电视 笔记本电脑 鼠标 遥控器 键盘 手机 微波炉 烤箱 烤面包机 水槽 冰箱 书 时钟 花瓶 剪刀 泰迪熊 吹风机 牙刷'.split(' ');
export const WORLD: string[] = '钥匙 遥控器 笔记本电脑 耳机 充电器 书包 台灯 眼镜 水壶 插座 空调遥控器 打印机 显示器 键盘'.split(' ');
const files: string[] = ['coco.ms','world14.ms','det.ms','fixed.ms'];

function threshold(id: number): number {
  const index = [39,41,46,47,49,67,64,56].indexOf(id);
  return index < 0 ? 0.35 : [0.32,0.40,0.30,0.33,0.35,0.30,0.33,0.31][index];
}

export class TargetBox {
  x: number = 0;
  y: number = 0;
  w: number = 0;
  h: number = 0;
}

export class Trial {
  box: TargetBox | undefined = undefined;
  width: number = 0;
  height: number = 0;
  benchmark: boolean = false;
  streaming: boolean = false;
  cancelled: boolean = false;
  private resident: string = '';
  metrics: string[] = [];
  private ctx: common.UIAbilityContext;
  constructor(ctx: common.UIAbilityContext) { this.ctx = ctx; }

  private async infer(id: number, input: Float32Array, useM: boolean = false): Promise<Float32Array> {
    const file = useM ? 'world14m.ms' : files[id];
    const keep = this.streaming && id < 2;
    let bytes = new ArrayBuffer(0);
    if (!keep || this.resident !== file) {
      const raw = await this.ctx.resourceManager.getRawFileContent('models/' + file);
      bytes = raw.byteOffset === 0 && raw.byteLength === raw.buffer.byteLength ?
        raw.buffer as ArrayBuffer : raw.buffer.slice(raw.byteOffset, raw.byteOffset + raw.byteLength) as ArrayBuffer;
    }
    if (this.cancelled) throw new Error('寻物已结束');
    const modelId = useM ? 4 : id;
    const batch = input.buffer as ArrayBuffer;
    const result: EdgePrediction = keep ? await core.streamRun(modelId, bytes, batch) :
      (this.benchmark ? await core.edgeRun(modelId, bytes, batch, 25) : await core.edgeRun(modelId, bytes, batch));
    if (keep) this.resident = file;
    const pss = result.pssKiB > 0 ? (result.pssKiB / 1024).toFixed(1) + ' MiB' : '不可读';
    let times: string = result.predictMs.map((ms: number) => ms.toFixed(1)).join(' / ');
    if (this.benchmark) {
      const sorted: number[] = result.predictMs.slice().sort((a: number, b: number) => a - b);
      const p50: number = sorted[Math.ceil(sorted.length * 0.50) - 1];
      const p95: number = sorted[Math.ceil(sorted.length * 0.95) - 1];
      times = 'P50 ' + p50.toFixed(1) + ' ms，P95 ' + p95.toFixed(1) +
        ' ms（预热 3 次，有效 ' + sorted.length + ' 次）\n原始耗时 ' + times;
    }
    this.metrics.push((id === 1 ? (useM ? 'World M · ' : 'World S · ') : '') + file + ' 加载 ' + result.loadMs.toFixed(1) +
      ' ms，逐次推理 ' + times + ' ms，进程 PSS ' + pss);
    return new Float32Array(result.data);
  }

  async snapshot(jpeg: ArrayBuffer, target: string, read: boolean): Promise<string> {
    const source = image.createImageSource(jpeg);
    try {
      const map = await source.createPixelMap({ desiredPixelFormat: image.PixelMapFormat.RGBA_8888 });
      try {
        const info = await map.getImageInfo();
        const w = info.size.width, h = info.size.height;
        const pixels = new ArrayBuffer(w*h*4);
        await map.readPixelsToBuffer(pixels);
        return await this.process(new Uint8Array(pixels), w, h, target, read);
      } finally { await map.release(); }
    } finally { await source.release(); }
  }

  async process(src: Uint8Array, w: number, h: number, query: string, read: boolean): Promise<string> {
    this.metrics = [];
    this.box = undefined;
    this.width = w;
    this.height = h;
    if (this.cancelled) throw new Error('寻物已结束');
    let target = query.trim().replace(/^帮我找/, '').trim();
    const variant = read ? '' : target.substring(0, 1).toUpperCase();
    const manual = variant === 'S' || variant === 'M';
    if (manual) target = target.substring(1).trim();
    const zoom = !read && target.startsWith('放大');
    if (zoom) target = target.substring(2).trim();
    if (target === '水杯') target = '杯子';
    if (target === '水瓶') target = '瓶子';
    if (target === '电脑') target = '笔记本电脑';
    const mean = [0.485,0.456,0.406], std = [0.229,0.224,0.225];
    // Keep the exported World channel order, even for names handled by COCO.
    const cocoIndex = COCO.indexOf(target);
    const id = read ? 2 : (cocoIndex >= 0 ? 0 : 1);
    const cls = id === 0 ? cocoIndex : WORLD.indexOf(target);
    if (!read && cls < 0) return '请按下方词表输入物品名称';
    const height = id===0?480:640, area = height*640;
    if (zoom && id !== 1) return '放大模式仅用于 World 扩展物品';
    const ox = zoom ? Math.floor(w/4) : 0;
    const oy = zoom ? Math.floor(h/4) : 0;
    if (zoom) {
      // Crop the middle half of the camera image before letterboxing.
      const cw = Math.floor(w/2), ch = Math.floor(h/2);
      const crop = new Uint8Array(cw*ch*4);
      for (let row=0;row<ch;row++) {
        const start = ((row+Math.floor(h/4))*w+Math.floor(w/4))*4;
        crop.set(src.subarray(start,start+cw*4),row*cw*4);
      }
      src = crop;
      w = cw;
      h = ch;
    }
    const scale = Math.min(640/w,height/h);
    const dx = (640-w*scale)/2, dy = (height-h*scale)/2;
    const input = new Float32Array(area*3);
    for (let y=0;y<height;y++) {
      const sy = Math.floor((y+0.5-dy)/scale);
      for (let x=0;x<640;x++) {
        const sx = Math.floor((x+0.5-dx)/scale), k = y*640+x;
        const pad = sx<0 || sx>=w || sy<0 || sy>=h;
        for (let c=0;c<3;c++) {
          const v = (pad?114:src[(sy*w+sx)*4+(read?2-c:c)])/255;
          input[id===0?k*3+c:c*area+k] = read?(v-mean[c])/std[c]:v;
        }
      }
    }
    if (manual && id !== 1) return 'S/M 仅用于 World 扩展物品';
    const useM = id === 1 && (manual ? variant === 'M' : target !== '空调遥控器');
    const out = await this.infer(id,input,useM);
    if (read) return this.lines(out,src,w,h,scale,dx,dy);
    const n = id===0?6300:8400;
    const limit = id===0?threshold(cls):0.30;
    let best = -1, score = limit;
    let peak = -1, peakIndex = -1, other = -1, label = '';
    if (out.length !== n*(id===0?84:18)) throw new Error('检测输出长度异常');
    for (let i=0;i<n;i++) {
      const s = out[(cls+4)*n+i];
      if (!Number.isFinite(s) || s<0 || s>1 || !Number.isFinite(out[i]) || !Number.isFinite(out[n+i])) {
        throw new Error('检测输出数值异常');
      }
      if (out[i]<dx || out[i]>=640-dx || out[n+i]<dy || out[n+i]>=height-dy) continue;
      if (s>peak) { peak=s; peakIndex=i; }
      if (s>=score) {
        best=i; score=s;
      }
    }
    if (id===1) {
      if (peakIndex<0) throw new Error('World 没有中心落在画面内的候选框');
      for (let c=0;c<WORLD.length;c++) {
        const value = out[(4+c)*n+peakIndex];
        if (c!==cls && value>other) { other=value; label=WORLD[c]; }
      }
      this.metrics.push((zoom?'中心放大 2×':'全图')+' · '+target+'最高分 '+(100*peak).toFixed(2)+
        '%，阈值 '+(limit*100).toFixed(0)+'%，同框其他类最高 '+label+' '+(other*100).toFixed(2)+'%');
      if (best<0 && !zoom) this.metrics.push('把目标放在画面中央，输入“'+(useM?'M':'S')+'放大'+target+'”再试');
    }
    if (best>=0) {
      const x = (out[best]-dx)/(640-2*dx);
      const rect = new TargetBox();
      rect.x = (ox + x*w)/this.width;
      rect.y = (oy + (out[n+best]-dy)/scale)/this.height;
      rect.w = out[2*n+best]/scale/this.width;
      rect.h = out[3*n+best]/scale/this.height;
      if (!(rect.w>0 && rect.h>0 && rect.w<=2 && rect.h<=2)) return '无效候选框';
      this.box = rect;
      const side = rect.x<0.4?'左':(rect.x>0.6?'右':'中');
      return '找到 '+target+'，置信度 '+(score*100).toFixed(1)+'%，'+side;
    }
    return '未找到 '+target+'（最高置信度 '+(Math.max(0,peak)*100).toFixed(1)+'%）';
  }

  // Single-column panel trial. Group active rows, then crop the original RGBA frame.
  private async lines(prob: Float32Array, src: Uint8Array, w: number, h: number,
    scale: number, dx: number, dy: number): Promise<string> {
    const stride = 48*320;
    const batch = new Float32Array(16*stride*3);
    let count=0, top=-1, left=640, right=-1;
    for (let y=0;y<=640 && count<16;y++) {
      let active = false;
      for (let x=0;x<640 && y<640;x++) {
        if (prob[y*640+x]>0.2) {
          active=true; left=Math.min(left,x); right=Math.max(right,x);
        }
      }
      if (active && top<0) top=y;
      if (active || top<0) continue;
      const bw=right-left+1, bh=y-top, margin=Math.round(0.7*bw*bh/(bw+bh));
      const x0=Math.max(0,(left-margin-dx)/scale), y0=Math.max(0,(top-margin-dy)/scale);
      const rw=Math.min(w,(right+1+margin-dx)/scale)-x0;
      const rh=Math.min(h,(y+margin-dy)/scale)-y0;
      top=-1; left=640; right=-1;
      if (bh<5 || rw<2 || rh<2) continue;
      const width=Math.min(320,Math.round(48*rw/rh));
      for (let j=0;j<48;j++) {
        for (let i=0;i<width;i++) {
          const fx=Math.max(0,x0+(i+0.5)*rw/width-0.5);
          const fy=Math.max(0,y0+(j+0.5)*rh/48-0.5);
          const ix=Math.floor(fx), iy=Math.floor(fy), u=fx-ix, v=fy-iy;
          const stepX=ix<w-1?4:0, stepY=iy<h-1?4*w:0;
          for (let c=0;c<3;c++) {
            const p=(iy*w+ix)*4+2-c;
            const a=src[p]*(1-u)+src[p+stepX]*u;
            const b=src[p+stepY]*(1-u)+src[p+stepY+stepX]*u;
            batch[(count*3+c)*stride+j*320+i]=Math.round(a*(1-v)+b*v)/127.5-1;
          }
        }
      }
      count++;
    }
    if (!count) return '没有检出文字行';
    const raw=await this.ctx.resourceManager.getRawFileContent('models/ctc.json');
    const dict=JSON.parse(util.TextDecoder.create('utf-8').decodeWithStream(raw)) as string[];
    if (dict.length!==6906) throw new Error('字典长度错误');
    const scores=await this.infer(3,batch.slice(0,count*stride*3));
    const results: string[]=[];
    for (let r=0;r<count;r++) {
      let last=0, text='', sum=0, chars=0;
      for (let t=0;t<40;t++) {
        const offset=(r*40+t)*6906;
        let best=0;
        for (let k=1;k<6906;k++) if (scores[offset+k]>scores[offset+best]) best=k;
        if (best!==0 && best!==last) { text+=dict[best]; sum+=scores[offset+best]; chars++; }
        last=best;
      }
      if (chars>0 && sum/chars>=0.5 && !/^[△∇▽▲▼↑↓⇧⇩]+$/.test(text.trim())) results.push(text);
    }
    return results.length?results.join(' · '):'未读到可信文字';
  }
}
