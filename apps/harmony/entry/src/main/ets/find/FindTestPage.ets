import { FindDetection } from './FindDetector';
import { FindViewState } from './FindSession';
import { OutputPreview } from '../frontend/OutputPreview';
import { Palette } from '../frontend/Palette';

const DETECTED = '#FFAA45';
const LOCATED = '#59E6A4';

@ComponentV2
export struct FindTestPage {
  @Param state: FindViewState = new FindViewState();
  @Param standalone: boolean = false;
  @Event onBack: () => void = () => {};
  @Event onSearch: (input: string) => string = () => '';
  @Event onEnd: () => void = () => {};
  @Event onReconnect: () => void = () => {};
  @Local input: string = '';
  @Local inputError: string = '';

  private submit(): void {
    this.inputError = this.onSearch(this.input);
  }

  private resultText(): string {
    if (this.state.findError.length > 0) { return this.state.findError; }
    if (!this.state.findModelReady) { return '正在加载 YOLO 模型'; }
    if (!this.state.ready) { return this.state.preparing ? '正在准备相机' : '等待相机画面'; }
    if (this.state.mode !== 'find' || !this.state.active) { return '输入物品名称开始寻物'; }
    const frame = this.state.testFrame;
    if (frame === undefined) { return '等待识别画面'; }
    if (frame.position !== undefined) {
      if (frame.position.near && !frame.position.shape_ready) {
        return `已走近${frame.target}，点阵还没就绪 · ${frame.location}`;
      }
      return `已定位${frame.target} · ${frame.location}`;
    }
    if (frame.depthUnavailable) { return `找到${frame.target}，无法测距`; }
    if (frame.boxes.length > 0) { return `检出${frame.target}，正在确认`; }
    return `当前画面未检出${frame.target}`;
  }

  private resultCells(): string {
    const position = this.state.testFrame?.position;
    return position?.near && position.shape_ready ? position.cells : '';
  }

  @Builder
  detectionBox(box: FindDetection) {
    Column() {
      Text(`${this.state.testFrame?.target ?? ''} ${Math.round(box.score * 100)}%`)
        .fontColor('#17241D').fontSize(13).fontWeight(FontWeight.Bold)
        .padding({ left: 4, right: 4 })
        .backgroundColor(this.state.testFrame?.locatedBox === box ? LOCATED : DETECTED)
        .maxLines(1)
    }
    .alignItems(HorizontalAlign.Start)
    .width(`${(box.x1 - box.x0) / 640 * 100}%`)
    .height(`${(box.y1 - box.y0) / 480 * 100}%`)
    .border({ width: 2, color: this.state.testFrame?.locatedBox === box ? LOCATED : DETECTED })
    .position({ x: `${box.x0 / 640 * 100}%`, y: `${box.y0 / 480 * 100}%` })
  }

  build() {
    Scroll() {
      Column({ space: 14 }) {
        Row({ space: 12 }) {
          if (!this.standalone) { Button('返回').onClick(() => this.onBack()) }
          Text('寻物测试').fontSize(26).fontWeight(FontWeight.Bold).fontColor(Palette.Text).layoutWeight(1)
          if (!this.standalone || (!this.state.preparing && !this.state.ready)) {
            Button(this.standalone ? '重连相机' : '重连设备')
              .enabled(!this.state.preparing).onClick(() => this.onReconnect())
          }
        }.width('100%')
        Text(`相机：${this.state.cameraStatus}`)
          .fontSize(16).fontColor(Palette.Secondary).width('100%')
        if (this.state.cameraError.length > 0) {
          Text(this.state.cameraError).fontSize(16).fontColor('#9E4000').width('100%')
        }
        Row({ space: 8 }) {
          TextInput({ text: this.input, placeholder: '输入物品，例如水杯' })
            .layoutWeight(1).height(48).maxLength(24).enterKeyType(EnterKeyType.Search)
            .onChange((value: string) => { this.input = value; this.inputError = ''; })
            .onSubmit(() => this.submit())
          Button('开始寻找').height(48)
            .enabled(this.state.ready && this.state.findModelReady).onClick(() => this.submit())
          Button('结束').height(48).enabled(this.state.mode === 'find' && this.state.active)
            .onClick(() => this.onEnd())
        }.width('100%')
        if (this.inputError.length > 0) {
          Text(this.inputError).fontSize(16).fontColor('#9E4000')
        }
        Text(this.resultText()).fontSize(20).fontWeight(FontWeight.Medium).fontColor(Palette.Text)
        OutputPreview({ cells: this.resultCells(), title: '寻物点阵' })
        Stack({ alignContent: Alignment.Center }) {
          if (this.state.preview.length > 0 || this.state.testFrame !== undefined) {
            Image(this.state.testFrame?.image ?? this.state.preview)
              .width('100%').height('100%').objectFit(ImageFit.Fill)
              .accessibilityText('CS30 相机画面')
          } else {
            Text(this.state.preparing ? '正在准备相机' : '等待相机画面').fontColor(Palette.Secondary)
          }
          ForEach(this.state.testFrame?.boxes ?? [], (box: FindDetection) => {
            this.detectionBox(box)
          }, (box: FindDetection, index: number) =>
            `${index}:${box.x0}:${box.y0}:${box.x1}:${box.y1}:${box.score}:${this.state.testFrame?.locatedBox === box}`)
        }.width('100%').aspectRatio(4 / 3).borderRadius(16).clip(true).backgroundColor(Palette.Camera)
      }.width('100%').constraintSize({ maxWidth: 720 }).padding(20).alignItems(HorizontalAlign.Start)
    }.width('100%').height('100%').align(Alignment.Top).backgroundColor(Palette.Background)
  }
}
