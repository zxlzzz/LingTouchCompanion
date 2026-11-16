import { FrontendState, frontendState, RecognitionBox } from './FrontendState';
import { Palette } from './Palette';

// Replace the placeholder layer here with a real preview surface later.
// Overlay data and its accessibility description remain driven by the same state.
@ComponentV2
export struct CameraPreview {
  @Param state: FrontendState = frontendState;
  @Param wide: boolean = false;
  @Local previewWidth: number = 358;
  @Local previewHeight: number = 186;

  build() {
    Stack({ alignContent: Alignment.TopStart }) {
      Row({ space: 6 }) {
        Image(this.state.nearGrid ? $r('app.media.lt_photo') : $r('app.media.lt_camera')).width(22).height(22)
        Text(this.state.cameraLabel).fontSize(this.wide ? 15 : 13).fontColor('#8A7868')
      }
      .width('100%').justifyContent(FlexAlign.Center)
      .position({ x: 0, y: this.wide || this.state.nearGrid ? 22 : this.previewHeight / 2 - 11 })

      if (this.state.nearGrid) {
        Column().width(1).height('100%').backgroundColor('#40E46800').position({ x: '50%', y: 0 })
      }
      ForEach(this.state.boxes, (box: RecognitionBox) => {
        if (this.state.nearGrid) {
          Column()
            .width(this.previewWidth * (this.wide ? box.padWidth : box.width) + 10)
            .height(this.previewHeight * (this.wide ? box.padHeight : box.height) + 10)
            .border({ width: 5, color: '#22E46800' }).borderRadius(this.wide ? 15 : 11)
            .position({ x: this.previewWidth * (this.wide ? box.padX : box.x) - 5,
              y: this.previewHeight * (this.wide ? box.padY : box.y) - 5 })
        }
        Column()
          .width(this.previewWidth * (this.wide ? box.padWidth : box.width))
          .height(this.previewHeight * (this.wide ? box.padHeight : box.height))
          .border({ width: this.state.nearGrid ? 3 : 2, color: box.warning ? Palette.Warning : Palette.Strong })
          .borderRadius(this.wide ? 8 : 6)
          .position({ x: this.previewWidth * (this.wide ? box.padX : box.x),
            y: this.previewHeight * (this.wide ? box.padY : box.y) })
        Text(`${box.label}  ${box.value}`)
          .fontSize(this.wide ? 14 : 12).fontColor(Palette.Card)
          .height(this.wide ? 28 : 22).padding({ left: 7, right: 7 })
          .backgroundColor(box.warning ? Palette.Warning : Palette.Strong).borderRadius(6)
          .position({ x: this.previewWidth * (this.wide ? box.padX : box.labelX),
            y: this.previewHeight * (this.wide ? box.padY : box.y) - (this.wide ? 32 : 26) })
      }, (box: RecognitionBox) => box.id)

      if (!this.wide && !this.state.nearGrid && this.state.cameraStatus.length > 0) {
        Row({ space: 5 }) {
          Column().width(6).height(6).backgroundColor(Palette.Orange).borderRadius(3)
          Text(this.state.cameraStatus).fontSize(11).fontColor(Palette.Secondary)
        }.height(22).padding({ left: 8, right: 8 }).borderRadius(6)
        .backgroundColor('#E6FFFFFF').position({ x: 10, y: 10 })
      }
      if (this.state.nearGrid) {
        Text(`${this.state.bearingDegrees >= 0 ? '+' : ''}${this.state.bearingDegrees}° · ${this.state.distanceMeters.toFixed(2)} m · 高 ${this.state.heightMeters.toFixed(2)} m`)
          .fontSize(this.wide ? 14 : 12).fontColor(Palette.Secondary)
          .height(this.wide ? 32 : 24).padding({ left: 9, right: 9 }).borderRadius(7)
          .backgroundColor('#E6FFFFFF')
          .position({ x: this.wide ? 16 : 10, y: this.previewHeight - (this.wide ? 48 : 34) })
      }
    }
    .width('100%').height('100%').backgroundColor(Palette.Camera)
    .border({ width: 1, color: Palette.Border }).borderRadius(this.wide ? 20 : 16).clip(true)
    .onAreaChange((_old: Area, area: Area) => {
      this.previewWidth = Number(area.width);
      this.previewHeight = Number(area.height);
    })
    .accessibilityGroup(true).accessibilityText(this.state.cameraSummary)
  }
}
