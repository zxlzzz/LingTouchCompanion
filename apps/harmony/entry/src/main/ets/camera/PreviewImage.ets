import { image } from '@kit.ImageKit';

interface PreviewLoadEvent {
  width: number;
  height: number;
  componentWidth: number;
  componentHeight: number;
  loadingStatus: number;
  contentWidth: number;
  contentHeight: number;
  contentOffsetX: number;
  contentOffsetY: number;
}

@Component
export struct PreviewImage {
  // Keep native PixelMaps in direct @Link properties. Do not deep-copy them
  // inside a nested @Prop view/slot object on the way into Image.
  @Link firstSource: image.PixelMap | undefined;
  @Link secondSource: image.PixelMap | undefined;
  @Prop firstToken: number = 0;
  @Prop secondToken: number = 0;
  @Prop front: number = -1;
  label: string = '';
  onLoaded: (slot: number, token: number, status: number, width: number, height: number,
    contentWidth: number, contentHeight: number) => void = () => {};
  onFailed: (slot: number, token: number, message: string) => void = () => {};

  private complete(slot: number, token: number): (event?: PreviewLoadEvent) => void {
    // Capture the registration's token, rather than reading a newer token when
    // an older callback arrives. Image source reads themselves stay reactive.
    return (event?: PreviewLoadEvent) => {
      if (event === undefined || token <= 0 || token !== (slot === 0 ? this.firstToken : this.secondToken)) return;
      this.onLoaded(slot, token, event.loadingStatus, event.width, event.height, event.contentWidth, event.contentHeight);
    };
  }
  private failed(slot: number, token: number): ImageErrorCallback {
    return (event: ImageError) => {
      if (token > 0 && token === (slot === 0 ? this.firstToken : this.secondToken))
        this.onFailed(slot, token, event.message);
    };
  }
  build() {
    Stack() {
      // These are already decoded, small PixelMaps. Synchronous source binding
      // avoids an asynchronous placeholder between frames; JPEG decoding stays
      // in CameraPreview's bounded ImageKit job, outside this component.
      // Read @Link inside each reactive Image binding. A by-value @Builder
      // would capture its initial source instead of following later updates.
      Image(this.firstSource)
        .syncLoad(true).width('100%').height(160).objectFit(ImageFit.Contain)
        // An empty Image source can retain its previous native texture. Hide
        // empty slots explicitly; a valid back slot must remain renderable.
        .visibility(this.firstSource !== undefined && this.firstToken > 0 ? Visibility.Visible : Visibility.Hidden)
        .zIndex(this.front === 0 ? 1 : 0).accessibilityLevel('no')
        .onComplete(this.complete(0, this.firstToken)).onError(this.failed(0, this.firstToken))
      Image(this.secondSource)
        .syncLoad(true).width('100%').height(160).objectFit(ImageFit.Contain)
        .visibility(this.secondSource !== undefined && this.secondToken > 0 ? Visibility.Visible : Visibility.Hidden)
        .zIndex(this.front === 1 ? 1 : 0).accessibilityLevel('no')
        .onComplete(this.complete(1, this.secondToken)).onError(this.failed(1, this.secondToken))
      Text('等待画面').fontSize(13).fontColor('#cccccc')
        .zIndex(2).opacity(this.front < 0 ? 1 : 0).accessibilityLevel('no')
    }.width('100%').height(160).backgroundColor('#111111').accessibilityText(this.label)
  }
}
