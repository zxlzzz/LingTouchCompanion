import { mindSporeLite } from '@kit.MindSporeLiteKit';
import { image } from '@kit.ImageKit';
import { common } from '@kit.AbilityKit';
import { FIND_MODEL, FIND_SETTINGS } from './FindConfig';

export class FindDetection {
  x0: number = 0; y0: number = 0; x1: number = 0; y1: number = 0;
  score: number = 0;
}
export class FindInference {
  rgba: ArrayBuffer = new ArrayBuffer(0);
  boxes: FindDetection[] = [];
}
export function overlap(a: FindDetection, b: FindDetection): number {
  const area = Math.max(0, Math.min(a.x1, b.x1) - Math.max(a.x0, b.x0)) *
    Math.max(0, Math.min(a.y1, b.y1) - Math.max(a.y0, b.y0));
  return area / Math.max(1, (a.x1-a.x0)*(a.y1-a.y0)+(b.x1-b.x0)*(b.y1-b.y0)-area);
}
export class FindDetector {
  private model: mindSporeLite.Model | undefined = undefined;
  async init(context: common.UIAbilityContext): Promise<void> {
    const raw = context.resourceManager.getRawFileContentSync(FIND_MODEL);
    const c: mindSporeLite.Context = { target: ['cpu'], cpu: { threadNum: 4, precisionMode: 'enforce_fp32' } };
    this.model = await mindSporeLite.loadModelFromBuffer(raw.buffer.slice(raw.byteOffset, raw.byteOffset+raw.byteLength), c);
    const input = this.model.getInputs()[0];
    if (input.shape.join(',') !== '1,480,640,3' || input.elementNum !== 640*480*3) {
      throw new Error('识别模型输入尺寸不符');
    }
  }
  async run(jpeg: ArrayBuffer, category: number): Promise<FindInference> {
    const model = this.model;
    if (model === undefined) { throw new Error('识别模型未就绪'); }
    const out = new FindInference();
    const src = image.createImageSource(jpeg);
    try {
      const pm = await src.createPixelMap({ desiredPixelFormat: image.PixelMapFormat.RGBA_8888 });
      try {
        const info = await pm.getImageInfo();
        if (info.size.width !== 640 || info.size.height !== 480) { throw new Error('相机彩色尺寸不符'); }
        out.rgba = new ArrayBuffer(640*480*4); await pm.readPixelsToBuffer(out.rgba);
      } finally { await pm.release(); }
    } finally { await src.release(); }
    const rgba = new Uint8Array(out.rgba), tensor = new Float32Array(640*480*3);
    for (let i=0; i<640*480; i++) {
      tensor[3*i]=rgba[4*i]/255; tensor[3*i+1]=rgba[4*i+1]/255; tensor[3*i+2]=rgba[4*i+2]/255;
    }
    const inputs = model.getInputs(); inputs[0].setData(tensor.buffer as ArrayBuffer);
    const results = await model.predict(inputs);
    const output = results[0];
    if (output.shape.join(',') !== '1,84,6300') { throw new Error('识别模型输出尺寸不符'); }
    const values = new Float32Array(output.getData()), candidates: FindDetection[] = [];
    const threshold = FIND_SETTINGS.value('SCORE', category);
    for (let i=0; i<6300; i++) {
      const score = values[(4+category)*6300+i];
      if (score < threshold) { continue; }
      const b = new FindDetection(); b.score=score;
      b.x0=Math.max(0, values[i]-values[2*6300+i]/2); b.x1=Math.min(639,values[i]+values[2*6300+i]/2);
      b.y0=Math.max(0, values[6300+i]-values[3*6300+i]/2); b.y1=Math.min(479,values[6300+i]+values[3*6300+i]/2);
      if (b.x1-b.x0 >= 3 && b.y1-b.y0 >= 3) { candidates.push(b); }
    }
    candidates.sort((a: FindDetection,b: FindDetection) => b.score-a.score);
    for (const b of candidates) {
      if (!out.boxes.some((a: FindDetection) => overlap(a,b)>.45)) { out.boxes.push(b); }
      if (out.boxes.length >= 10) { break; }
    }
    return out;
  }
}
