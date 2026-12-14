# Authoring and review

## PowerPoint

Use PowerPoint automation, python-pptx or PptxGenJS. Set a custom page size matching the figure. With python-pptx use Mm for geometry and Pt for typography. With PptxGenJS use inches (mm / 25.4) for geometry. Use native shapes, connectors and text for diagrams. Use editable charts with embedded data for quantitative figures. Name and group objects. Save a new .pptx and reopen it.

## Figma

With Figma access, build a Design frame with native text and vector layers. Load fonts before setting text in a plugin. Use File > Save local copy to produce .fig. Export the selected frame as PNG.

With OpenPencil CLI, author a local UTF-8 HTML file with explicit dimensions and simple CSS. Use local assets, no remote scripts. Example commands:

    openpencil import figure.html -o figure.fig
    openpencil tree figure.fig
    openpencil export figure.fig -f png -s 4 -o figure.png

Check the installed CLI help for version differences. For a 150 mm figure start around 567 CSS pixels at 96 dpi with 13–15 px labels. Export at 4x for 300 dpi or higher. Inspect fonts, line routing, SVGs and text layers after conversion. Use one figure per file for CLI review. Import into Figma Design and try editing a label and moving a group in a disposable copy. If unavailable report that Figma compatibility is unverified. Renaming an SVG or HTML file does not create a FIG.

[OpenPencil CLI](https://openpencil.dev/reference/cli) · [Figma local copies](https://help.figma.com/hc/en-us/articles/8403626871063-Save-a-local-copy-of-files)

## Harness

Run from the skill folder with Python 3.10+ and Pillow >=9.1. PPTX mode requires Windows, desktop PowerPoint and pywin32. FIG mode requires openpencil on PATH. Use a writable working directory for source files.

    python scripts/review.py "path/to/figure.pptx" --mm 150
    python scripts/review.py "path/to/figure.fig" --mm 150
    python scripts/review.py "path/to/export.png" --mm 150

Each run creates a fresh review folder next to the input. Inspect every full PNG and its 96 dpi width simulation. A proof approximates scale on screen. Confirm in the target document where possible. Exit 1 with REVIEW lines means inspect flagged items. Resolve real issues and rerun. Text bounds are approximate, especially for rotated or grouped objects. Geometry checks do not detect semantic errors, connector collisions or every overlap. FIG mode prints the layer tree for manual inspection. PNG mode checks only the raster.

Without PowerPoint, render a trusted PPTX with LibreOffice to PDF and rasterize each page at the target pixel width using pdftoppm. Check for substituted fonts. Run PNG mode and examine editability separately. If a required tool is missing, use an available route within the requested format or disclose the exact remaining check. Do not silently replace a requested source format.
