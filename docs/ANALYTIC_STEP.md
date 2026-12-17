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

These CAD paths alone do not authorize a machining kit. Ordinary linear
**.pfpart** projects retain their existing calculation, export, and file
formats. A **.pfarc** records only the CAD edit; machine input is not loaded
from the draft and must be declared again after reopening it.

## Finish machining from a certified outline

The machining dialog is available for a solid, coaxial two-land shaft with
one concave exterior 90-degree fillet. It is not a general turning cycle:
the blank must already match the target outside the declared local finish
allowance and rear tail. In setup 010 the tool finishes the fillet and its
two tangent leads. The operator parts and turns the workpiece over between
setups. Setup 020 faces the remaining rear tail to the target datum.
Setup 010 can traverse the quarter from cylinder to shoulder (G2), or
reverse the entire pass (G3) when the selected tool's bidirectional finish
feed is explicitly confirmed. Changing just the G number is not equivalent.

1. Open a supported STEP or its analytic draft. Check the measured outline
   and confirm that it is the target, not a raw blank. Enter the normal
   allowance and the coated and planned travel lengths along the two
   tangent surfaces; enter the rear axial allowance separately.
2. Select the matching NC version. For each setup declare the G54 datum,
   known start, commanded travel, physically clear envelope, jaw position,
   grip dimensions, tool reference shift, nose radius, holder footprint,
   and speed, feed and depth limits. A geometric silhouette does not prove
   the physical condition. The application does not propose these numbers.
3. Use **Код и траектория** to review both posted programs. The arc on the
   drawing and 3D view is reconstructed from the independent NC reader;
   it is not the analytic edge of the CAD drawing. Selecting it identifies
   the emitted frame, and selecting the frame identifies the arc.
4. **Выпустить комплект** replays the original CAD bytes and any radius edit,
   recalculates both setups, checks the exact NC and clearance again, and
   commits both programs and both editable cards in one new folder.

The controller subset is G18, absolute endpoint X in diameter and Z,
relative I/K in physical radial/axial units. Sources: [AxiOMA programmer
manual §§4.6 and 4.8](https://stankin.ru/nauka-i-innovatsii/chpu-aksioma-kontrol/klyuchevye-vozmozhnosti-i-osobennosti-sistemy/Руководство%20программиста.pdf#page=48)
and [Siemens 840D sl/828D Fundamentals, CNC 4.91, pp. 172, 198–200](https://cache.industry.siemens.com/dl/files/241/109763241/att_971137/v1/840Dsl_fundamentals_progr_man_1218_en-US.pdf#page=199).
The software check covers the given dimensions and declared configuration.
It does not replace checking the actual tool, machine setup, simulator or
trial run. It does not cover solid-bar roughing, inner contours, multiple
fillets, other firmware or alternate position/center modes.

## Offline engineering checks

The Windows test build contains a separate two-setup qualification for a
synthetic L70/R1.5 shaft. The test explicitly binds exact stock, independent
setup datums, grip and holder envelopes, known starts, and calibrated tool
references to the model. These are test premises, not measured installation
data for a machine. A dedicated native verifier checks both complete program
bodies independently before an isolated test can publish two NC files and
two editable review cards together. If either setup fails, there is no kit.

The historical test output keeps its own identity and publication path.
The live route uses the same fixed-point primitives but validates actual
STEP and user-supplied conditions, has a separate revision, and does not
accept the test receipt as an input.
