import { FrontendState, frontendState } from './FrontendState';
import { Palette } from './Palette';

@ComponentV2
export struct DotMirror {
  @Param state: FrontendState = frontendState;
  @Param wide: boolean = false;
  @Local matrixWidth: number = 238;
  private rows: number[] = [0, 1, 2, 3, 4, 5];
  private columns: number[] = [0, 1, 2, 3, 4, 5, 6, 7, 8];
  private signalRows: number[] = [0, 1];
  private signalColumns: number[] = [0, 1, 2];

  private diameter(): number {
    return Math.max(8, Math.min(this.wide ? 24 : 20, this.matrixWidth / 9 - 7));
  }

  @Builder
  dot(on: boolean, size: number) {
    Stack() {
      if (on) {
        Column().width(size + 6).height(size + 6).backgroundColor('#33E46800').borderRadius((size + 6) / 2)
      }
      Column().width(size).height(size).backgroundColor(on ? Palette.Orange : Palette.Camera)
        .border({ width: on ? 0 : 1, color: Palette.DotBorder }).borderRadius(size / 2)
    }.height(size).accessibilityLevel('no')
  }

  build() {
    Column({ space: this.wide ? 12 : 10 }) {
      Flex({ wrap: FlexWrap.Wrap, justifyContent: FlexAlign.SpaceBetween, alignItems: ItemAlign.Center }) {
        Text('手柄上现在凸起的点').fontSize(this.wide ? 18 : 15).fontWeight(FontWeight.Bold)
          .fontColor(Palette.Text)
        Text(this.state.nearGrid ? '近距细格 · 每格 5 cm' :
          (this.wide ? this.state.padRangeText : this.state.rangeText))
          .fontSize(this.wide ? 13 : 11).fontColor(this.state.nearGrid ? Palette.Strong : Palette.Muted)
          .backgroundColor(this.state.nearGrid ? Palette.Selected : Palette.Card)
          .padding(this.state.nearGrid ? 3 : 0).borderRadius(6)
      }.width('100%')
      Row({ space: this.wide ? 20 : 16 }) {
        Column({ space: this.wide ? 8 : 7 }) {
          ForEach(this.rows, (row: number) => {
            Row() {
              ForEach(this.columns, (column: number) => {
                Stack() { this.dot(this.state.dots[row * 9 + column] === true, this.diameter()) }
                  .layoutWeight(1).height(this.diameter())
              }, (column: number) => column.toString())
            }.width('100%')
          }, (row: number) => row.toString())
        }.layoutWeight(1).padding({ left: this.state.nearGrid && !this.wide ? 24 : 0,
          right: this.state.nearGrid && !this.wide ? 24 : 0 })
        .onAreaChange((_old: Area, area: Area) => {
          this.matrixWidth = Number(area.width) - (this.state.nearGrid && !this.wide ? 48 : 0);
        })
        if (!this.state.nearGrid) {
          Column({ space: 6 }) {
            Column({ space: this.wide ? 7 : 5 }) {
              ForEach(this.signalRows, (row: number) => {
                Row({ space: this.wide ? 7 : 5 }) {
                  ForEach(this.signalColumns, (column: number) => {
                    this.dot(this.state.signals[row * 3 + column] === true, this.wide ? 16 : 12)
                  }, (column: number) => column.toString())
                }
              }, (row: number) => row.toString())
            }
            Text('信号位').fontSize(this.wide ? 13 : 11).fontColor(Palette.Muted)
          }.padding({ left: this.wide ? 20 : 0 })
          .border({ width: { left: this.wide ? 1 : 0 }, color: Palette.Border })
        }
      }.width('100%')
    }.width('100%').padding({ left: this.wide ? 22 : 16, right: this.wide ? 22 : 16,
      top: this.wide ? 18 : 14, bottom: this.wide ? 18 : 14 })
    .backgroundColor(Palette.Card).border({ width: 1, color: Palette.Border }).borderRadius(this.wide ? 20 : 16)
    .accessibilityGroup(true).accessibilityText(this.state.dotSummary +
      (this.state.nearGrid ? '' : this.state.signalSummary))
  }
}
