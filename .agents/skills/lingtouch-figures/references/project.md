# LingTouch evidence and examples

Resolve these paths from the repository root. Use the version relevant to the brief. For a standalone installation, work from supplied materials and ask for specific missing facts only when they affect the drawing.

| Question | Start here | Check |
|---|---|---|
| Which devices exchange what? | README.md, core/include/lingtouch/modules.h | Physical boundaries, USB vs BLE, inputs and outputs. |
| What does the user hear or feel? | core/include/lingtouch/session.h | Mode, trigger, overrides and return path. Check core/src/session.cpp before claiming runtime support. |
| Which cell is closest? | core/include/lingtouch/types.h, core/config/lingtouch_defaults.conf | View, units, orientation, row/column order and overrides. A blank parameter is unset. |
| Which dots rise? | core/include/lingtouch/tactile.h, core/src/tactile_pcb12.cpp, hardware/tools/pcb1_2_player.html (方向 A) | Separate physical touch view, array indices and wire order. Check the signal area independently. |
| Has this been measured? | docs/device_tests.md, perception/docs/vision/validation/ and the relevant original log | A test plan does not prove a result. Match platform, build, date, population, exclusions and denominator. |

A proposed feature can appear in a design drawing. Mark planned behavior where it might be mistaken for a demonstrated result. For a current implementation, verify the relevant path. For results, retain the source and calculation with the figure. If an older experiment and current design disagree, label the version or resolve the conflict before combining them.

## Worked examples

Open only the relevant previews. Matching PPTX files in examples/ contain the editable sources. Borrow the reasoning, choose a fresh composition for a new brief.

- [Device boundaries](../examples/travel.png). Read from camera to handset to handle. The mobile processing steps sit inside the handset. USB and BLE are labels on links. The displayed pattern is illustrative.
- [Spatial mapping](../examples/mapping.png). In the travel view the upper edge is far, the left column is camera-left. Tie each occupied square to the same main-array position. An asymmetric example reveals mirroring. Check the miniature 3-column by 2-row signal area separately.
- [Aggregation](../examples/signal.png). For ordinary binary travel input a raised point in a 3-by-3 region raises its corresponding signal point. This example isolates one region. Do not generalize this rule to warnings or height mode.
- [Touch surface](../examples/modules.png). View from the user's fingers, with a magnified module. This drawing shows topology, not manufacturing dimensions, pin pitch or board wiring.
- [Stair alignment](../examples/stairs.png). Distinguish voice and hand feedback over time. The vertical pointer illustrates correct heading. Use the session contract for other directions.
- [Rotation measurements](../examples/rotation.png). Android app, 7 Dec 2026. Source directory perception/docs/vision/validation/camera-rotation/. In rotation-1796643554972.jsonl, rotation-1796643988821.jsonl and rotation-1796644095525.jsonl, count events where type is rotation and estimate.status is time_mismatch, divided by all rotation events per file. Results are 26/113, 28/145, 23/92. The app polled the latest capture. These are neither dropped-frame percentages nor angular errors. Keep the chart workbook and any adjacent count labels in sync when revising.

All six examples use native editable geometry or a chart. The first five illustrate design intent. Only the last uses measured data.
