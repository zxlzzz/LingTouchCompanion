import { Palette } from './Palette';

const AXIS: number[] = [0, 1, 2, 3, 4, 5, 6, 7, 8];
const ROWS: number[] = AXIS.slice(0, 6);

@ComponentV2
export struct OutputPreview {
  @Param cells: string = '';
  @Param title: string = '手柄点阵预览 · 2 Hz';

  build() {
    Column({ space: 8 }) {
      Text(this.title).fontSize(17).fontWeight(FontWeight.Bold).fontColor(Palette.Text)
      Column({ space: 5 }) {
        ForEach(ROWS, (row: number) => {
          Row({ space: 8 }) {
            ForEach(AXIS, (column: number) => {
              Circle().width(14).height(14)
                .fill(this.cells.charAt(row * 9 + column) === '1' ? Palette.Strong : Palette.Camera)
            }, (column: number) => column.toString())
          }
        }, (row: number) => row.toString())
      }.width('100%')
    }.width('100%').padding(12).alignItems(HorizontalAlign.Start).backgroundColor(Palette.Card)
      .border({ width: 1, color: Palette.Border }).borderRadius(16)
  }
}
