import { common } from '@kit.AbilityKit';
import { DemoMode, FindSession, FindViewState } from '../find/FindSession';
import { FindTestPage } from '../find/FindTestPage';
import { OutputPreview } from '../frontend/OutputPreview';
import { Palette } from '../frontend/Palette';

const ORANGE_TEXT = '#9E4000';

@Entry
@ComponentV2
struct Home {
  private session: FindSession = new FindSession();
  @Local state: FindViewState = this.session.state;
  @Local testOpen: boolean = false;

  private showTest(open: boolean): void {
    this.session.setTestVisible(open);
    this.testOpen = open;
  }

  aboutToAppear(): void { this.session.start(getContext(this) as common.UIAbilityContext); }
  aboutToDisappear(): void { this.session.close(); }

  private handleConnectionText(): string {
    return this.state.handleGattConnected ? '蓝牙已连接' : '蓝牙未连接';
  }

  private cameraConnectionText(): string {
    return this.state.ready ? '已就绪' : this.state.preparing ? '正在准备' : '等待画面';
  }

  @Builder
  modeButton(label: string, mode: DemoMode) {
    Button(label, { type: ButtonType.Normal })
      .layoutWeight(1).height(52).borderRadius(14).fontSize(22).fontWeight(FontWeight.Bold)
      .backgroundColor(this.state.mode === mode ? Palette.Strong : Palette.Selected)
      .fontColor(this.state.mode === mode ? Palette.Card : ORANGE_TEXT)
      .accessibilitySelected(this.state.mode === mode)
      .onClick(() => this.session.selectMode(mode))
  }

  @Builder
  targetButton(label: string, id: number) {
    Button(label, { type: ButtonType.Normal })
      .layoutWeight(1).height(58).borderRadius(14).fontSize(21).fontWeight(FontWeight.Medium)
      .backgroundColor(this.state.targetId === id ? Palette.Strong : Palette.Selected)
      .fontColor(this.state.targetId === id ? Palette.Card : ORANGE_TEXT)
      .enabled(this.state.ready && this.state.findModelReady)
      .accessibilitySelected(this.state.targetId === id)
      .onClick(() => this.session.chooseTarget(id))
  }

  @Builder
  announcement() {
    Text(this.state.listening ? '请说要找的物品' : this.state.sentence)
      .fontSize(38).fontWeight(FontWeight.Bold).fontColor(Palette.Text)
      .textAlign(TextAlign.Center).width('100%').constraintSize({ minHeight: 132 })
      .padding({ left: 12, right: 12 })
  }

  @Builder
  controls() {
    Column({ space: 14 }) {
      Row({ space: 10 }) {
        this.modeButton('出行', 'travel')
        this.modeButton('寻物', 'find')
      }.width('100%')
      this.announcement()
      if (this.state.mode === 'find' && this.state.playbackError.length > 0) {
        Text(this.state.playbackError).fontSize(17).fontColor(ORANGE_TEXT).width('100%')
      }
      if (this.state.mode === 'find') { this.findControls() }
    }.width('100%').padding(20).backgroundColor(Palette.Card).borderRadius(22)
      .border({ width: 1, color: Palette.Border })
  }

  @Builder
  findControls() {
    if (this.state.findError.length > 0 || !this.state.findModelReady) {
      Text(this.state.findError || '正在加载寻物模型')
        .fontSize(17).fontColor(ORANGE_TEXT).width('100%')
    }
    if (this.state.voiceNotice.length > 0 && this.state.voiceNotice !== this.state.sentence) {
      Text(this.state.voiceNotice).fontSize(17).fontColor(Palette.Secondary).width('100%')
    }
    Row({ space: 10 }) {
      this.targetButton('找杯子', 41)
      this.targetButton('找香蕉', 46)
      this.targetButton('找瓶子', 39)
    }.width('100%')
    Button(this.state.listening ? '正在听' : this.state.voicePending ? '正在准备听写' : '说话',
      { type: ButtonType.Normal })
      .height(62).width('100%').borderRadius(16).fontSize(24).fontWeight(FontWeight.Bold)
      .fontColor(Palette.Card).backgroundColor(Palette.Strong)
      .enabled(this.state.ready && this.state.findModelReady && this.state.voiceReady && !this.state.voicePending)
      .onClick(() => this.session.talk())
    Row({ space: 10 }) {
      Button('再说一遍', { type: ButtonType.Normal }).layoutWeight(1).height(50).borderRadius(14)
        .fontSize(19).backgroundColor(Palette.Selected).fontColor(ORANGE_TEXT)
        .enabled(this.state.canRepeat && !this.state.voicePending)
        .onClick(() => this.session.repeat())
      Button('结束寻物', { type: ButtonType.Normal }).layoutWeight(1).height(50).borderRadius(14)
        .fontSize(19).backgroundColor(Palette.Card).fontColor(Palette.Text)
        .border({ width: 1, color: Palette.Border })
        .enabled(this.state.active || this.state.voicePending)
        .onClick(() => this.session.end())
    }.width('100%')
  }

  @Builder
  deviceStatus(camera: boolean) {
    Column({ space: 5 }) {
      Row({ space: 8 }) {
        Text(camera ? '相机' : '手柄').fontSize(20).fontWeight(FontWeight.Bold).fontColor(Palette.Text).layoutWeight(1)
        Text(camera ? this.cameraConnectionText() : this.handleConnectionText())
          .fontSize(16).fontWeight(FontWeight.Medium)
          .fontColor(Palette.Secondary)
      }.width('100%')
    }.alignItems(HorizontalAlign.Start).width('100%').padding(14)
      .backgroundColor(Palette.Card).borderRadius(16).border({ width: 1, color: Palette.Border })
  }

  @Builder
  devices() {
    Column({ space: 10 }) {
      this.deviceStatus(true)
      this.deviceStatus(false)
      OutputPreview({ cells: this.state.outputCells })
      if (this.state.preview.length > 0) {
        Image(this.state.preview).width('100%').aspectRatio(4 / 3).constraintSize({ maxHeight: 216 })
          .objectFit(ImageFit.Contain).backgroundColor(Palette.Camera).borderRadius(16)
          .accessibilityText('相机实时画面')
      }
    }.width('100%')
  }

  @Builder
  mainPage() {
    Scroll() {
      Column({ space: 16 }) {
        Row() {
          Text('灵触随行').fontSize(26).fontWeight(FontWeight.Bold)
            .fontColor(Palette.Text).layoutWeight(1)
          Button('寻物测试', { type: ButtonType.Normal })
            .height(48).borderRadius(14).margin({ right: 8 })
            .backgroundColor(Palette.Selected).fontColor(ORANGE_TEXT)
            .onClick(() => this.showTest(true))
          Button(this.state.preparing ? '正在准备相机' : '重连设备', { type: ButtonType.Normal })
            .height(48).borderRadius(14).backgroundColor(Palette.Selected).fontColor(ORANGE_TEXT)
            .enabled(!this.state.preparing).onClick(() => this.session.reconnect())
        }.width('100%')
        GridRow({ columns: 12, gutter: { x: 16, y: 12 }, breakpoints: { value: ['680vp'] } }) {
          GridCol({ span: { xs: 12, sm: 7 } }) { this.controls() }
          GridCol({ span: { xs: 12, sm: 5 } }) { this.devices() }
        }.width('100%')
      }.width('100%').constraintSize({ maxWidth: 1120 }).padding(20)
    }.width('100%').height('100%').align(Alignment.Top).backgroundColor(Palette.Background)
  }
  build() {
    if (this.testOpen) {
      FindTestPage({
        state: this.state,
        onBack: () => this.showTest(false),
        onSearch: (input: string) => this.session.submitTestTarget(input),
        onEnd: () => this.session.end(),
        onReconnect: () => { this.session.reconnect(); }
      })
    } else {
      this.mainPage()
    }
  }
}
