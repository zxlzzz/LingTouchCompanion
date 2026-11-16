import { FrontendState, frontendState, TravelMode } from './FrontendState';
import { frontendActions } from './FrontendActions';
import { Palette } from './Palette';
import { shortVibration } from './Feedback';

@ComponentV2
export struct ModeButtons {
  @Param state: FrontendState = frontendState;
  @Param compact: boolean = false;
  private modes: TravelMode[] = ['travel', 'find', 'navigate'];

  private label(mode: TravelMode): string {
    return mode === 'travel' ? '出行' : mode === 'find' ? '寻物' : '导航';
  }

  build() {
    Row({ space: 8 }) {
      ForEach(this.modes, (mode: TravelMode) => {
        Button(this.label(mode), { type: ButtonType.Normal })
          .layoutWeight(1).height(this.compact ? 52 : 64).borderRadius(this.compact ? 14 : 16)
          .fontSize(this.compact ? 18 : 22)
          .fontWeight(this.state.mode === mode ? FontWeight.Bold : FontWeight.Normal)
          .fontColor(this.state.mode === mode ? Palette.Strong : Palette.Secondary)
          .backgroundColor(this.state.mode === mode ? Palette.Selected : Palette.Card)
          .border({ width: this.state.mode === mode ? 3 : 1,
            color: this.state.mode === mode ? Palette.Orange : Palette.Border })
          .accessibilityText(`${this.label(mode)}模式`).accessibilitySelected(this.state.mode === mode)
          .onClick(() => { shortVibration(); frontendActions.selectMode(mode); })
      }, (mode: TravelMode) => mode)
    }.width('100%')
  }
}

@ComponentV2
export struct RepeatButton {
  build() {
    Button({ type: ButtonType.Normal }) {
      Row({ space: 8 }) {
        Image($r('app.media.lt_repeat')).width(22).height(22).accessibilityLevel('no')
        Text('再说一遍').fontSize(18).fontColor(Palette.Text)
      }
    }.height(56).width('100%').borderRadius(16).backgroundColor(Palette.Background)
    .border({ width: 1, color: Palette.DotBorder }).accessibilityText('再说一遍，重播当前播报')
    .onClick(() => { shortVibration(); frontendActions.onRepeat(); })
  }
}

@ComponentV2
export struct SpeakButton {
  @Param compact: boolean = false;
  @Param wide: boolean = false;

  build() {
    Button({ type: ButtonType.Normal }) {
      Flex({ direction: !this.wide && !this.compact ? FlexDirection.Column : FlexDirection.Row,
        alignItems: ItemAlign.Center, justifyContent: FlexAlign.Center }) {
        Image($r('app.media.lt_mic')).width(this.compact ? 28 : this.wide ? 36 : 40)
          .height(this.compact ? 28 : this.wide ? 36 : 40)
          .margin(!this.wide && !this.compact ? { bottom: 6 } : { right: 10 }).accessibilityLevel('no')
        Text('点按说话').fontSize(this.compact ? 24 : this.wide ? 30 : 28)
          .fontColor(Palette.Card).fontWeight(FontWeight.Bold)
      }
    }.width('100%').height(this.compact ? 76 : this.wide ? 110 : 132)
    .backgroundColor(Palette.Orange).borderRadius(this.compact ? 22 : this.wide ? 26 : 28)
    .accessibilityText('点按说话').onClick(() => { shortVibration(); frontendActions.onSpeak(); })
  }
}

@ComponentV2
export struct EndFindButton {
  @Param compact: boolean = false;

  build() {
    Button(this.compact ? '结束' : '结束寻物', { type: ButtonType.Normal })
      .width('100%').height(this.compact ? 76 : 64).fontSize(this.compact ? 18 : 20)
      .fontColor(Palette.Text).backgroundColor(Palette.Card).borderRadius(this.compact ? 22 : 16)
      .border({ width: 1, color: Palette.DotBorder }).accessibilityText('结束寻物')
      .onClick(() => frontendActions.onEndFind())
  }
}

@ComponentV2
export struct AnnouncementCard {
  @Param state: FrontendState = frontendState;
  @Param wide: boolean = false;
  @Param compact: boolean = false;
  @Param mainSize: number = 38;

  build() {
    Column({ space: this.compact ? 4 : 16 }) {
      Column({ space: this.compact ? 4 : 16 }) {
        Text(this.compact && this.state.mode === 'travel' ?
          `正在播报 · ${this.state.channel === 'voice' ? '语音优先' : '触觉优先'}` : this.state.announcementTitle)
          .fontSize(this.compact ? 12 : this.wide ? 16 : 15).fontColor('#6E5E50').width('100%')
        Text(this.state.announcementMain).fontSize(this.compact ? (this.state.nearGrid ? 22 : 20) : this.mainSize)
          .fontWeight(900).fontColor(Palette.Text).width('100%')
          .lineHeight(this.compact ? 29 : this.mainSize * 1.3)
        if (!this.compact && this.state.announcementDetail.length > 0) {
          Text(this.state.announcementDetail).fontSize(this.wide ? 20 : 18).lineHeight(this.wide ? 30 : 27)
            .fontColor(Palette.Secondary).width('100%')
        }
      }.width('100%').alignItems(HorizontalAlign.Start)
      .accessibilityGroup(true)
      .accessibilityText(`${this.state.announcementTitle}。${this.state.announcementMain}${this.compact ? '' : this.state.announcementDetail}`)
      if (!this.compact) {
        Blank().constraintSize({ minHeight: 16 }).layoutWeight(1)
        RepeatButton()
      }
    }.width('100%').height(this.compact ? undefined : '100%')
    .alignItems(HorizontalAlign.Start)
    .padding(this.compact ? { top: 12, bottom: 12, left: 16, right: 16 } : this.wide ? 28 : 24)
    .backgroundColor(Palette.Card).border({ width: 1, color: Palette.Border })
    .borderRadius(this.compact ? 16 : 24)
  }
}
