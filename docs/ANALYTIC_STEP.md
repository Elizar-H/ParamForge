# Analytic STEP profiles

The desktop can open and inspect a narrow, certified STEP case: one closed
coaxial solid with cylindrical lands, transverse faces, and one supported
90-degree outer toroidal blend. Edges carry the original analytic arc
instead of replacing the curve with short lines. The 2D section uses this
exact curve; the 3D mesh approximates it for display only. The displayed
CAD datum is not a machine zero.

The existing file actions provide two separate CAD workflows:

- **Save As** records the original STEP bytes and the selected trial radius
  in a new **.pfarc** draft. Reopening verifies the source and replays the
  accepted radius. A failing edit or cancelled operation leaves the previous
  valid preview intact.
- **Export STEP** can write a new, independently reread STEP with the edited
  analytic surface. It does not overwrite the original. An unsupported model
  or a failed readback produces no new file.

These CAD paths do not produce a manufacturing project or unlock regular
program and card export. Ordinary linear **.pfpart** projects retain their
existing calculation, export, and file formats. A preview-only STEP and a
supported machining model are intentionally different types.

## Offline engineering checks

The Windows test build contains a separate two-setup qualification for a
synthetic L70/R1.5 shaft. The test explicitly binds exact stock, independent
setup datums, grip and holder envelopes, known starts, and calibrated tool
references to the model. These are test premises, not measured installation
data for a machine. A dedicated native verifier checks both complete program
bodies independently before an isolated test can publish two NC files and
two editable review cards together. If either setup fails, there is no kit.

This exercise covers the identified AxiOMA Control 6.7.014 and SINUMERIK
840D sl 4.91 wire subsets. It does not assert firmware or simulator
equivalence, machine acceptance, or support for arbitrary profiles,
calibration, workholding, or collision scenarios. Neither the qualification
kit writer nor the full offline NC workflow is linked into the regular
desktop Release.
