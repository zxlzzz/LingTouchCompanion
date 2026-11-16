export class FindTarget {
  id: number;
  name: string;
  aliases: string[];
  contactOnly: boolean;
  constructor(id: number, name: string, aliases: string[], contactOnly: boolean = false) {
    this.id = id; this.name = name; this.aliases = aliases; this.contactOnly = contactOnly;
  }
}

// COCO category indices, not output-channel indices. Target choice is independent of geometry.
export const FIND_TARGETS: FindTarget[] = [
  new FindTarget(46, '香蕉', ['香蕉']),
  new FindTarget(41, '杯子', ['杯子', '水杯', '咖啡杯', '保温杯'], true),
  new FindTarget(39, '瓶子', ['瓶子', '水瓶', '饮料瓶'], true),
  new FindTarget(47, '苹果', ['苹果']),
  new FindTarget(49, '橙子', ['橙子', '橘子']),
  new FindTarget(67, '手机', ['手机']),
  new FindTarget(64, '鼠标', ['鼠标']),
  new FindTarget(56, '椅子', ['椅子'])
];
export const DEFAULT_TARGET_ID = 39;
export const FIND_CELL_METERS = 0.05;
export const FIND_AUTO_FINE = true;
export const FIND_MODEL = 'models/yolov8s_640x480_ms2.1.0.ms';
const BANANA_DETECTION_SCORE = 0.08;

// Share the core settings and baseline switch. Banana has an app-side detection override.
export class FindSettings {
  private text: string = '';
  load(text: string): void { this.text=text; }
  value(key: string, category: number = -1): number {
    let name='FIND_'+key;
    if (this.text.includes('FIND_USE_CLASS_OVERRIDES = true')) {
      if (category === 46 && key === 'SCORE') { return BANANA_DETECTION_SCORE; }
      if (category===39) { name='FIND_BOTTLE_'+key; }
      if (category===41) { name='FIND_CUP_'+key; }
    }
    const row=this.text.split('\n').find((s: string) => s.startsWith(name+' = '));
    if (row===undefined) { throw new Error('Missing find setting '+name); }
    return Number(row.split('=')[1].trim());
  }
}
export const FIND_SETTINGS = new FindSettings();
