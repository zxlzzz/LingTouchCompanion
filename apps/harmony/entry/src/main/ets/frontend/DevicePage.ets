import { FrontendState, frontendState, DeviceStatus, DeviceValue, PipelineStage } from './FrontendState';
import { frontendActions } from './FrontendActions';
import { Palette } from './Palette';

@ComponentV2
export struct DevicePage {
  @Param state: FrontendState = frontendState;
  @Param wide: boolean = false;
  @Param viewportWidth: number = 390;
  @Local contentHeight: number = 740;
  private pairs: number[] = [0, 1];

  private describe(device: DeviceStatus): string {
    return `${device.name}，${device.status}。` + device.values.map((v: DeviceValue) => `${v.key}：${v.value}`).join('，');
  }

  @Builder
  deviceCard(device: DeviceStatus) {
    Column({ space: this.wide ? 14 : 10 }) {
      Column({ space: this.wide ? 14 : 10 }) {
        Row({ space: 8 }) {
          Column().width(this.wide ? 10 : 8).height(this.wide ? 10 : 8)
            .backgroundColor(Palette.Orange).borderRadius(5)
          Text(device.name).fontSize(this.wide ? 18 : 16).fontWeight(FontWeight.Medium)
            .fontColor(Palette.Text).layoutWeight(1)
          Text(device.status).fontSize(this.wide ? 13 : 12).fontColor(Palette.Strong)
        }.width('100%')
        if (this.wide && device.id === 'pose' && this.viewportWidth >= 1100) {
          Row({ space: 12 }) {
            ForEach(device.values.slice(0, 3), (value: DeviceValue) => {
              Column({ space: 2 }) {
                Text(value.key).fontSize(12).fontColor(Palette.Muted)
                Text(value.value).fontSize(15).fontColor(Palette.Text)
              }.layoutWeight(1).alignItems(HorizontalAlign.Start)
            }, (value: DeviceValue) => value.key)
          }.width('100%')
        } else {
          ForEach(this.pairs, (pair: number) => {
            Row({ space: 12 }) {
              ForEach(device.values.slice(pair * 2, pair * 2 + 2), (value: DeviceValue) => {
                Column({ space: 2 }) {
                  Text(value.key).fontSize(this.wide ? 12 : 11).fontColor(Palette.Muted)
                  Text(value.value).fontSize(this.wide ? 15 : 14).fontColor(Palette.Text)
                }.layoutWeight(1).alignItems(HorizontalAlign.Start)
              }, (value: DeviceValue) => value.key)
            }.width('100%')
          }, (pair: number) => pair.toString())
        }
      }.width('100%').accessibilityGroup(true).accessibilityText(this.describe(device))
      if (this.wide && device.id === 'handle') {
        Button('触点自检', { type: ButtonType.Normal }).height(48).width('100%')
          .borderRadius(12).backgroundColor(Palette.Card).fontSize(15).fontColor(Palette.Secondary)
          .border({ width: 1, color: Palette.DotBorder }).accessibilityText('触点自检')
          .onClick(() => frontendActions.onHandleTest())
      }
    }.width('100%').padding(this.wide ? 22 : { top: 14, bottom: 14, left: 16, right: 16 })
    .backgroundColor(Palette.Card).borderRadius(this.wide ? 20 : 16)
    .border({ width: 1, color: Palette.Border })
  }

  @Builder
  stage(stage: PipelineStage) {
    Column({ space: 5 }) {
      Row({ space: 8 }) {
        Text(stage.number).fontSize(this.wide ? 14 : 11).fontColor(Palette.Muted)
        if (this.wide && this.viewportWidth >= 1000) {
          Column({ space: 2 }) {
            Text(stage.name).fontSize(16).fontColor(Palette.Text)
            Text(stage.padKit).fontSize(12).fontColor(Palette.Muted)
          }.width('48%').alignItems(HorizontalAlign.Start)
          Progress({ value: stage.ms, total: 24, type: ProgressType.Linear })
            .color(Palette.Orange).backgroundColor(Palette.Border).layoutWeight(1)
            .style({ strokeWidth: 8 })
        } else {
          Text(stage.name).fontSize(this.wide ? 16 : 14).fontColor(Palette.Text).layoutWeight(1)
        }
        Text(`${stage.ms} ms`).fontSize(this.wide ? 15 : 12).fontColor(Palette.Text)
      }.width('100%')
      if (!this.wide || this.viewportWidth < 1000) {
        Row({ space: 8 }) {
          Text(stage.kit).fontSize(11).fontColor(Palette.Muted).width('54%')
          Progress({ value: stage.ms, total: 24, type: ProgressType.Linear })
            .color(Palette.Orange).backgroundColor(Palette.Camera).layoutWeight(1)
            .style({ strokeWidth: 6 })
        }.width('100%')
      }
    }.width('100%').padding(this.wide ? { left: 18, right: 18, top: 12, bottom: 12 } : { top: 8, bottom: 8 })
    .constraintSize({ minHeight: this.wide ? 58 : 0 })
    .backgroundColor(this.wide ? Palette.Background : Palette.Card).borderRadius(this.wide ? 14 : 0)
    .border({ width: this.wide ? 1 : { top: 1 }, color: this.wide ? Palette.Border : Palette.Camera })
    .accessibilityGroup(true).accessibilityText(`${stage.number}，${stage.name}，${this.wide ? stage.padKit : stage.kit}，${stage.ms}毫秒`)
  }

  @Builder
  pipeline() {
    Column({ space: this.wide ? 18 : 10 }) {
      Column({ space: 6 }) {
        if (this.wide && this.viewportWidth >= 1100) {
          Row({ space: 12 }) {
            Text('端侧空间计算流水线').fontSize(20).fontWeight(FontWeight.Bold).fontColor(Palette.Text)
            Text(this.state.pipelineDescription).fontSize(14).fontColor('#6E5E50').layoutWeight(1)
            Text(`端到端 ${this.state.pipelineMs} ms`).fontSize(14).fontColor(Palette.Strong)
          }.width('100%')
        } else {
        Flex({ wrap: FlexWrap.Wrap, justifyContent: FlexAlign.SpaceBetween, alignItems: ItemAlign.Center }) {
          Text('端侧空间计算流水线').fontSize(this.wide ? 20 : 16).fontWeight(FontWeight.Bold)
            .fontColor(Palette.Text)
          Text(`${this.wide ? '端到端 ' : ''}${this.state.pipelineMs} ms`).fontSize(this.wide ? 14 : 12)
            .fontColor(Palette.Strong)
        }.width('100%')
        Text(this.state.pipelineDescription).fontSize(this.wide ? 14 : 12).fontColor('#6E5E50').width('100%')
        }
      }.width('100%').accessibilityGroup(true)
      .accessibilityText(`端侧空间计算流水线，端到端${this.state.pipelineMs}毫秒。${this.state.pipelineDescription}`)
      Column({ space: this.wide ? 10 : 0 }) {
        ForEach(this.state.stages, (stage: PipelineStage) => { this.stage(stage) }, (stage: PipelineStage) => stage.number)
      }.width('100%')
      if (this.wide) { Blank().layoutWeight(1) }
      Flex({ wrap: FlexWrap.Wrap }) {
        ForEach(this.wide ? this.state.padKits : this.state.kits, (kit: string) => {
          Text(kit)
            .fontSize(this.wide ? 14 : 11).fontColor(Palette.Secondary)
            .padding({ left: this.wide ? 14 : 9, right: this.wide ? 14 : 9, top: 6, bottom: 6 })
            .borderRadius(this.wide ? 10 : 8).backgroundColor('#FFF1E4')
            .border({ width: 1, color: Palette.Border }).margin({ right: this.wide ? 10 : 6, bottom: this.wide ? 10 : 6 })
        }, (kit: string) => kit)
      }.width('100%').accessibilityGroup(true)
      .accessibilityText(`技术组件：${(this.wide ? this.state.padKits : this.state.kits).join('，')}`)
    }.width('100%').height(this.wide ? '100%' : undefined).padding(this.wide ? 24 : 16)
    .backgroundColor(Palette.Card).borderRadius(this.wide ? 20 : 16)
    .border({ width: 1, color: Palette.Border })
  }

  build() {
    Column({ space: this.wide ? 20 : 12 }) {
      Row({ space: this.wide ? 12 : 10 }) {
        if (this.wide) {
          Image($r('app.media.lt_mark')).width(36).height(36).accessibilityLevel('no')
        } else {
          Button({ type: ButtonType.Normal }) {
            Image($r('app.media.lt_back')).width(20).height(20).accessibilityLevel('no')
          }.width(48).height(48).borderRadius(12).backgroundColor(Palette.Card)
          .accessibilityText('返回，回到当前模式').onClick(() => { this.state.settingsOpen = false; })
        }
        Column({ space: 2 }) {
          Text(this.wide ? '设备与引擎' : '设置 · 设备与引擎').fontSize(this.wide ? 20 : 18)
            .fontWeight(FontWeight.Bold).fontColor(Palette.Text)
          Text('LingTouch SpatialCore').fontSize(this.wide ? 12 : 11).fontColor('#6E5E50')
        }.layoutWeight(1).alignItems(HorizontalAlign.Start).accessibilityGroup(true)
        if (this.wide) {
          Button('开始出行', { type: ButtonType.Normal }).height(48).padding({ left: 22, right: 22 })
            .backgroundColor(Palette.Strong).borderRadius(12).fontSize(16).fontColor(Palette.Card)
            .accessibilityText('开始出行，返回出行模式').onClick(() => {
              frontendActions.selectMode('travel'); this.state.settingsOpen = false;
            })
        }
      }.width('100%').height(this.wide ? 56 : 48).flexShrink(0)
      Scroll() {
        if (this.wide) {
          Row({ space: 20 }) {
            Column({ space: 20 }) {
              ForEach(this.state.devices, (device: DeviceStatus) => { this.deviceCard(device) }, (device: DeviceStatus) => device.id)
            }.layoutWeight(1)
            Column() { this.pipeline() }.layoutWeight(2).height('100%')
          }.width('100%').height(Math.max(this.contentHeight, this.viewportWidth < 1000 ? 920 : 740))
          .alignItems(VerticalAlign.Top)
        } else {
          Column({ space: 12 }) {
            ForEach(this.state.devices, (device: DeviceStatus) => { this.deviceCard(device) }, (device: DeviceStatus) => device.id)
            this.pipeline()
          }.width('100%')
        }
      }.width('100%').layoutWeight(1).scrollBar(BarState.Off).align(Alignment.Top)
      .onAreaChange((_old: Area, area: Area) => { this.contentHeight = Number(area.height); })
    }.width('100%').height('100%').backgroundColor(Palette.Background)
    .padding(this.wide ? { top: 24, bottom: 24, left: 28, right: 28 } :
      { top: 12, bottom: 20, left: 16, right: 16 })
  }
}
