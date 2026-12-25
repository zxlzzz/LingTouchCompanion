# Authoring and review

## PowerPoint

Use PowerPoint automation, python-pptx or PptxGenJS. Set a custom page size matching the figure. With python-pptx use Mm for geometry and Pt for type. With PptxGenJS use inches (mm / 25.4) for geometry. Use native shapes, text and charts with embedded data. Set the East Asian typeface for Chinese labels, including chart axes. Check for generated chart titles and stale data labels after edits.

Name objects by meaning. Group one movable component at a time. Attach link endpoints to the relevant shapes or groups where supported. In a disposable copy, move a component, inspect arrows, change a label and check wrapping. For charts, reopen the workbook and compare its series and units with the source. A single screenshot with a text caption does not satisfy an editable diagram request.

## Figma

With Figma Design access, build a frame with native text and vector layers. Load fonts before setting text in a plugin. Use File > Save local copy for .fig. Export the selected frame as PNG.

With OpenPencil CLI, use UTF-8 HTML, explicit dimensions and simple CSS. Prefer local assets and no remote scripts. Inspect the installed CLI help. Example commands for 0.18.0:

    openpencil import figure.html --no-icon-names -o figure.fig
    openpencil tree figure.fig
    openpencil export figure.fig -f png -s 4 -o figure.png

At 150 mm start around 567 CSS pixels wide at 96 dpi with 13–15 px labels. Export at 4x. Keep one top-level figure on the first page for CLI checks.

### Chinese font check

In a Windows test with OpenPencil 0.18.0, HTML declared Microsoft YaHei but imported text layers used Inter. The tree listed correct Chinese strings and export succeeded, yet the PNG showed boxes. Check the actual glyphs and labels at both edges. The CLI may attempt web font lookups. Use an installed CJK font and inspect the saved file.

For a simple single-style figure with short, independent labels, the following example sets a known installed font on a copy. Adapt the family and style to the machine. For mixed typography or wrapped text target individual layers and preserve their styles and box constraints.

    openpencil eval figure.fig -o revised.fig -c "const font={family:'Microsoft YaHei',style:'Regular'}; await figma.loadFontAsync(font); for (const t of figma.currentPage.findAll(n=>n.type==='TEXT')) {t.fontName=font;t.textAutoResize='WIDTH_AND_HEIGHT'}"

Reposition parent frames after text widths change. Check for labels extending beyond the frame, re-export, then reopen. Compare the [tested FIG](../examples/system.fig) and [OpenPencil preview](../examples/system.png). The preview confirms OpenPencil rendering only.

Import into Figma Design and try editing a label and moving a group in a disposable copy. If unavailable, explicitly distinguish OpenPencil checks from Figma verification. Do not silently replace a requested format. [CLI](https://openpencil.dev/reference/cli) · [Local copies](https://help.figma.com/hc/en-us/articles/8403626871063-Save-a-local-copy-of-files)

## Review harness

Run from the skill folder with Python 3.10+ and Pillow >=9.1. PPTX mode needs Windows, desktop PowerPoint and pywin32. FIG mode needs openpencil on PATH. Pass trusted sources and a writable existing output parent. Default output is a new review folder next to the first source.

    python scripts/review.py examples/mapping.pptx examples/signal.pptx --mm 150
    python scripts/review.py "figures/example.fig" --mm 150
    python scripts/review.py "figures/column.png" --mm 75 --out .
    python -B scripts/test_review.py

Batch files with the same target width. Each numbered subfolder matches the input order, with one full PNG per slide, a 96 ppi print-width approximation and a grayscale proof on white. overview.png shows all pages in input order. Inspect the actual page too. The overview scales images to tiles and is unsuitable for judging type size.

- REVIEW lines and exit 1 flag potential issues. Investigate each and rerun after corrections. A traceback or a failed renderer means the check was incomplete.
- For PPTX, check text at final size (source pt × insertion width / slide width in the same units). Default warning threshold is 9 pt. Use --min-pt for an explicit template requirement. The script flags overlapping text bounds, straight lines through labels, off-slide objects, oversized pictures, missing native labels or charts and potential font inconsistencies.
- Bounds are approximate for groups, multiline or rotated text. Deliberate overlaps and photos may be valid. Inspect tables, charts, curved or bent connectors, non-text collisions, mixed fonts and actual editability manually. Neither a high-resolution export nor a text count proves source quality.
- FIG mode shows the layer tree, flags some common Latin-only font choices on Chinese labels and renders the first page. It cannot verify glyph coverage. PNG mode checks pixel width and creates previews. Neither runs PowerPoint geometry checks.
- Without desktop PowerPoint, use a trusted local renderer such as LibreOffice to export a PDF. Rasterize pages with pdftoppm at the intended pixel width. Check for substituted fonts, use PNG mode and verify source editability separately.

## Word delivery

For a document under review, compare saved caption values with the final rendered pages. When authoring in Word, update fields on a copy before export. Check chapter numbering, figure sequence, body references, (a)/(b) correspondence and page breaks. Search both versions for “Error: Reference source not found”, “错误!未找到引用源” and missing bookmarks. If only one renderer fails, check STYLEREF, SEQ and REF results in the target application before diagnosing a broken source. Count visible captions once, including text boxes and alternative drawing representations. Keep dynamic fields intact. Report any unverified rendering separately. The figure harness cannot inspect Word fields.
