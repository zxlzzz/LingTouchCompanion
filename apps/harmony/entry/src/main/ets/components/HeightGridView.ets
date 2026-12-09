/** 正视高度图。每个状态独占等宽格，行标签单独占列。 */
@Component
export struct HeightGridView {
  @Prop cells: string = '';
  @Prop status: string = '等待相机数据';
  @Prop forwardM: number = 2;
  @Prop frameId: number = 0;
  @Prop ageMs: number = -1;
  private rowIndices: number[] = [0, 1, 2, 3, 4, 5];
  private columnIndices: number[] = [0, 1, 2, 3, 4, 5, 6, 7, 8];

  private cell(row: number, column: number): string {
    if (this.cells.length !== 54) return '2';
    return this.cells.charAt(row * 9 + column);
  }

  private color(value: string): string {
    if (value === '1') return '#C65316';
    if (value === '0') return '#D3F1E9';
    return '#E5EAF0';
  }

  private label(value: string): string {
    if (value === '1') return '有障碍';
    if (value === '0') return '可见空域';
    return '未知';
  }

  private heightLabel(row: number): string {
    return `${((5 - row) * 0.4).toFixed(1)}–${((6 - row) * 0.4).toFixed(1)}`;
  }

  @Builder
  legend(value: string) {
    Row({ space: 5 }) {
      Text(value).fontSize(12).fontWeight(FontWeight.Medium)
        .fontColor(value === '1' ? '#FFFFFF' : '#243449')
        .width(22).height(22).textAlign(TextAlign.Center)
        .backgroundColor(this.color(value)).borderRadius(5)
      Text(this.label(value)).fontSize(12).fontColor('#43536A')
    }
  }

  build() {
    Column({ space: 12 }) {
      Row() {
        Text('实时高度图').fontSize(20).fontWeight(FontWeight.Bold).fontColor('#172B45')
        Blank()
        Text(`身前 0–${this.forwardM.toFixed(1)} m`).fontSize(13).fontColor('#43536A')
      }.width('100%')
      Text(this.status).fontSize(13).fontColor('#43536A').width('100%')
      Column({ space: 5 }) {
        Row() {
          Text('离地 / m').fontSize(10).fontColor('#607087').width(62)
          Row() {
            Text('左 −1.8 m').fontSize(10).fontColor('#607087')
            Blank()
            Text('正前方').fontSize(10).fontColor('#607087')
            Blank()
            Text('右 +1.8 m').fontSize(10).fontColor('#607087')
          }.layoutWeight(1)
        }.width('100%')
        ForEach(this.rowIndices, (row: number) => {
          Row() {
            Text(this.heightLabel(row)).fontSize(11).fontColor('#43536A')
              .width(62).maxLines(1)
            Row({ space: 3 }) {
              ForEach(this.columnIndices, (column: number) => {
                Text(this.cell(row, column)).fontSize(14).fontWeight(FontWeight.Medium)
                  .fontColor(this.cell(row, column) === '1' ? '#FFFFFF' : '#43536A')
                  .textAlign(TextAlign.Center).layoutWeight(1).aspectRatio(1)
                  .backgroundColor(this.color(this.cell(row, column))).borderRadius(5)
                  .accessibilityText(`离地 ${this.heightLabel(row)} 米，第 ${column + 1} 列，${this.label(this.cell(row, column))}`)
              }, (column: number) => column.toString())
            }.layoutWeight(1)
          }.width('100%')
        }, (row: number) => row.toString())
      }.width('100%')
      Row() {
        this.legend('0')
        Blank()
        this.legend('1')
        Blank()
        this.legend('2')
      }.width('100%')
      Text('每格 40 × 40 cm · 相机视角').fontSize(11).fontColor('#607087').width('100%')
      Text('0 表示已观测部分空闲；未观测深度区间仍不确定').fontSize(11).fontColor('#607087').width('100%')
      if (this.frameId > 0 && this.ageMs >= 0) {
        Text(`帧 ${this.frameId} · 距采集 ${(this.ageMs / 1000).toFixed(1)} s`)
          .fontSize(11).fontColor('#607087').width('100%')
      }
    }.width('100%').padding(14).backgroundColor('#F7F9FC').borderRadius(14)
  }
}
