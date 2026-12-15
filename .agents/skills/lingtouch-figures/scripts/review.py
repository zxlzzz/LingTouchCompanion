"""Render editable figures and inspect their layout at the intended print size."""
import argparse
import json
from itertools import combinations
from math import ceil
from pathlib import Path
import shutil
import subprocess
import tempfile
from PIL import Image, ImageOps, ImageDraw


def overlaps(a, b, margin=1):
    return (min(a[2], b[2]) - max(a[0], b[0]) > margin and
            min(a[3], b[3]) - max(a[1], b[1]) > margin)


def crosses(line, box, margin=1):
    """Clip a straight segment to the interior of a text rectangle."""
    lo, hi = 0., 1.
    for i in (0, 1):
        start, end = box[i]+margin, box[i+2]-margin
        if start >= end:
            return False
        delta = line[i+2]-line[i]
        if abs(delta) < 1e-6:
            if not start < line[i] < end:
                return False
        else:
            a, b = (start-line[i])/delta, (end-line[i])/delta
            lo, hi = max(lo, min(a, b)), min(hi, max(a, b))
    return lo < hi


def inspect(slide, w, h, scale, minimum, warn):
    labels, lines, fonts, charts = [], [], set(), []
    partial = set()

    def visit(shapes):
        for s in shapes:
            name = s.Name
            x, y = s.Left, s.Top
            r, b = x+s.Width, y+s.Height
            if min(x, y, w-r, h-b) < -0.5:
                warn(name+" outside slide")
            if s.Type == 6:
                visit(s.GroupItems)
                continue
            if s.Type in (11, 13) and (r-x)*(b-y) >= .7*w*h:
                warn(name+" large picture; verify editable diagram layers")
            if s.HasChart:
                charts.append(name)
                partial.add("chart labels and embedded data")
            if s.Type == 9:
                if s.Rotation or (s.Connector and s.ConnectorFormat.Type != 1):
                    partial.add("bent or rotated lines")
                    continue
                if s.HorizontalFlip:
                    x, r = r, x
                if s.VerticalFlip:
                    y, b = b, y
                lines.append((name, (x, y, r, b)))
                continue
            if not s.HasTextFrame or not s.TextFrame.HasText:
                continue
            t = s.TextFrame.TextRange
            if not t.Text.strip():
                continue
            left, top = t.BoundLeft, t.BoundTop
            box = left, top, left+t.BoundWidth, top+t.BoundHeight
            labels.append((name, box))
            if min(left-x, top-y, r-box[2], b-box[3]) < -1:
                warn(name+" check text bounds")
            runs = t.Runs()
            for j in range(1, runs.Count+1):
                run = t.Runs(j, 1)
                if not run.Text.strip():
                    continue
                font = run.Font
                pt = font.Size*scale
                if pt <= 0:
                    partial.add("mixed font sizes")
                elif pt < minimum-0.05:
                    warn(f"{name} prints at {pt:.1f} pt")
                if any('\u3400' <= c <= '\u9fff' for c in run.Text):
                    fonts.add(("CJK", font.NameFarEast or font.Name or "unknown"))
                if any(c.isascii() and c.isalnum() for c in run.Text):
                    fonts.add(("Latin", font.Name or "unknown"))

    visit(slide.Shapes)
    print(f"{len(labels)} native text shapes, {len(charts)} native charts; fonts {sorted(fonts)}")
    if partial:
        print("Inspect manually:", ", ".join(sorted(partial)))
    if not labels and not charts:
        warn("no native labels or chart found; check editability")
    for script in ("CJK", "Latin"):
        names = sorted(n for lang, n in fonts if lang == script)
        if len(names) > 1:
            warn(f"check {script} typefaces: {names}")
    for (a, box), (b, other) in combinations(labels, 2):
        if overlaps(box, other):
            warn(f"text overlap: {a} / {b}")
    for a, line in lines:
        for b, box in labels:
            if crosses(line, box):
                warn(f"line through text: {a} / {b}")


def inspect_fig(cli, path, warn):
    query = ("const texts = figma.currentPage.findAll(n => n.type === 'TEXT'); "
             "return texts.map(t => [t.characters, t.fontName.family])")
    result = subprocess.run([cli, "eval", str(path), "--stdin", "--json"],
                            input=query, capture_output=True, encoding="utf-8",
                            errors="replace")
    try:
        rows = json.loads(result.stdout)
        if result.returncode or not isinstance(rows, list):
            raise ValueError()
        if not rows:
            warn("no text layers detected; check editability")
        for label, family in rows:
            if any('\u3400' <= c <= '\u9fff' for c in label):
                if not family or family in ("Inter", "Arial", "Roboto"):
                    warn(f"verify Chinese glyphs: {label[:28]} ({family})")
    except (TypeError, ValueError):
        warn("font inspection unavailable; verify text layers in the editor")


def render(path, out, args, warn):
    ext = path.suffix.lower()
    width = ceil(args.mm*300/25.4)
    if ext == ".pptx":
        import win32com.client
        app = win32com.client.Dispatch("PowerPoint.Application")
        deck = app.Presentations.Open(str(path), ReadOnly=True, WithWindow=False)
        try:
            w, h = deck.PageSetup.SlideWidth, deck.PageSetup.SlideHeight
            for slide in deck.Slides:
                i = slide.SlideIndex
                print("Slide", i)
                slide.Export(str(out/f"{i}.png"), "PNG", width, round(width*h/w))
                inspect(slide, w, h, args.mm*72/25.4/w, args.min_pt,
                        lambda msg: warn(f"slide {i}: {msg}"))
        finally:
            deck.Close()
    elif ext == ".fig":
        cli = shutil.which("openpencil")
        if not cli:
            raise SystemExit("Install OpenPencil CLI or supply an exported PNG")
        subprocess.run([cli, "tree", str(path)], check=True)
        inspect_fig(cli, path, warn)
        subprocess.run([cli, "export", str(path), "-f", "png", "-s", "4",
                        "-o", str(out/"1.png")], check=True)
    else:
        print("PNG only. Verify source editability separately.")
        shutil.copyfile(path, out/"1.png")
    images = sorted(out.glob("*.png"), key=lambda p: (len(p.stem), p.stem))
    if not images:
        raise SystemExit("No PNG rendered")
    for p in images:
        with Image.open(p) as im:
            if im.width < width:
                warn(f"{p.name}: below 300 dpi at {args.mm} mm")
            size = max(1, round(args.mm*96/25.4))
            rgba = im.convert("RGBA")
            paper = Image.new("RGB", im.size, "white")
            paper.paste(rgba, mask=rgba.getchannel("A"))
            proof = paper.resize((size, max(1, round(size*im.height/im.width))),
                                 Image.Resampling.LANCZOS)
            proof.save(out/(p.stem+"-proof.png"))
            ImageOps.grayscale(proof).save(out/(p.stem+"-gray.png"))
            yield proof


def contact(proofs, path):
    thumbs = [ImageOps.contain(p, (500, 320)) for p in proofs]
    n = min(2, len(thumbs))
    h = max(p.height for p in thumbs)+34
    sheet = Image.new("RGB", (n*524, ceil(len(thumbs)/n)*h), "#ececed")
    for i, p in enumerate(thumbs):
        x, y = (i%n)*524, (i//n)*h
        sheet.paste(p, (x+(524-p.width)//2, y+24))
        ImageDraw.Draw(sheet).text((x+12, y+4), str(i+1), fill="black")
    sheet.save(path)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, nargs="+")
    parser.add_argument("--mm", type=float, default=150)
    parser.add_argument("--min-pt", type=float, default=9)
    parser.add_argument("--out", type=Path, help="Parent directory for a new review folder")
    args = parser.parse_args()
    if not 0 < args.mm <= 1000 or not 0 < args.min_pt <= 100:
        parser.error("Invalid width or minimum font size")
    paths = [p.resolve(strict=True) for p in args.source]
    if any(p.suffix.lower() not in (".pptx", ".fig", ".png") for p in paths):
        parser.error("Expected PPTX, FIG or PNG")
    root = Path(tempfile.mkdtemp(prefix="figure-review-", dir=args.out or paths[0].parent))
    print(root, flush=True)
    proofs, warnings = [], []
    for i, path in enumerate(paths, 1):
        folder = root/str(i)
        folder.mkdir()
        print(i, path.name)
        for proof in render(path, folder, args, lambda msg: warnings.append(f"{i}: {msg}")):
            proofs.append(proof)
            print("Overview item", len(proofs))
    contact(proofs, root/"overview.png")
    for msg in warnings:
        print("REVIEW:", msg)
    print("Inspect full renders, proofs, grayscale, overview and original manually.")
    return int(bool(warnings))


if __name__ == "__main__":
    raise SystemExit(main())
