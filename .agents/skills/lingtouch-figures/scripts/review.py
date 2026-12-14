"""Render a saved PPTX or FIG and create a print-width proof."""
import argparse
import math
from pathlib import Path
import shutil
import subprocess
import tempfile
from PIL import Image

def ppt(path, out, width, alerts):
    import win32com.client
    app = win32com.client.Dispatch("PowerPoint.Application")
    deck = app.Presentations.Open(str(path), ReadOnly=True, WithWindow=False)
    try:
        w, h = deck.PageSetup.SlideWidth, deck.PageSetup.SlideHeight
        for slide in deck.Slides:
            i = slide.SlideIndex
            slide.Export(str(out / f"{i}.png"), "PNG", width, round(width*h/w))
            def inspect(shapes):
                count = 0
                for s in shapes:
                    label = f"{i}: {s.Name}"
                    if min(s.Left, s.Top, w-s.Left-s.Width, h-s.Top-s.Height) < -0.5:
                        alerts.append(label+" outside slide")
                    if s.Type == 6:
                        count += inspect(s.GroupItems)
                    elif s.HasTextFrame and s.TextFrame.HasText:
                        count += 1
                        t = s.TextFrame.TextRange
                        if min(t.BoundLeft-s.Left, t.BoundTop-s.Top,
                               s.Left+s.Width-t.BoundLeft-t.BoundWidth,
                               s.Top+s.Height-t.BoundTop-t.BoundHeight) < -1:
                            alerts.append(label+" check text bounds")
                return count
            n = inspect(slide.Shapes)
            print(f"Slide {i}: {n} native text shapes")
            if not n:
                alerts.append(f"{i}: verify editable labels or chart")
    finally:
        deck.Close()

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("--mm", type=float, default=150)
    args = parser.parse_args()
    path = args.source.resolve(strict=True)
    if not 0 < args.mm <= 1000:
        parser.error("Expected width in mm (0, 1000]")
    out = Path(tempfile.mkdtemp(prefix=path.stem+"-review-", dir=path.parent))
    print(out, flush=True)
    width = math.ceil(args.mm*300/25.4)
    alerts = []
    ext = path.suffix.lower()
    if ext == ".pptx":
        ppt(path, out, width, alerts)
    elif ext == ".fig":
        cli = shutil.which("openpencil")
        if not cli:
            parser.error("Install OpenPencil CLI or supply an exported PNG")
        subprocess.run([cli, "tree", str(path)], check=True)
        subprocess.run([cli, "export", str(path), "-f", "png", "-s", "4",
                        "-o", str(out/"1.png")], check=True)
    elif ext == ".png":
        print("Image only. Verify source editability separately.")
        shutil.copyfile(path, out/"1.png")
    else:
        parser.error("Expected PPTX, FIG or PNG")
    images = sorted(out.glob("*.png"))
    if not images:
        raise SystemExit("No PNG rendered")
    for p in images:
        with Image.open(p) as im:
            if im.width < width:
                alerts.append(f"{p.name}: below 300 dpi at {args.mm} mm")
            size = max(1, round(args.mm*96/25.4))
            im.convert("RGBA").resize((size, max(1, round(size*im.height/im.width))),
                                      Image.Resampling.LANCZOS).save(out/(p.stem+"-proof.png"))
    for msg in alerts:
        print("REVIEW:", msg)
    print("Open each PNG and proof. Inspect the inserted page and source manually.")
    return int(bool(alerts))

if __name__ == "__main__":
    raise SystemExit(main())
