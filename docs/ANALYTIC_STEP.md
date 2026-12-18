# Analytic STEP profiles

## Regular STEP import

Opening or dropping an exact, solid, two-land shaft with one concave
90-degree exterior fillet creates an ordinary turning project. The project
uses the shared stock, tooling, setup, roughing and finishing rules. The
radius follows the smaller land. Edit it under **Размеры** next to its
diameter and length, or select the radius on the section or the 3D model.
Chamfers on other supported parts are in the same list. These two-land shaft
projects use the `paramforge-turning-v2` schema inside **.pfpart**.
An exported STEP contains the reconstructed analytic arc.

The STEP helper returns a full `partMeridian` only for `--read-part`.
The CAD result cannot authorize motion. The application checks the entire
profile and generates and independently reads back the two NC programs.
The reader checks the compensated G2 in G18, including its endpoint,
direction, center and feed. For the 70 mm sample the R1.5 shoulder and a
0.4 mm nose give a 1.1 mm finishing arc for the programmed virtual tip.
The inspector can also display the point of contact on the R1.5 surface.
The maximum supported radius is 10 mm. The fillet must fit the shoulder
and the tool nose must fit the fillet. A sphere, a partial arc or another
unsupported feature stops the ordinary calculation for the whole part.

## Bored shafts

The two 118 mm samples have an external R2 shoulder, two grooves and a
circular recess behind the Ø56 bore entry. The recess reaches Ø58 and
joins the Ø48 cylindrical bore. Its axial span is 22 mm. Both the R25
recess and the external fillet survive a STEP export and reimport.
The compensated internal path uses G3. With a 0.4 mm nose its finishing
radius is 24.6 mm. The generated programs and card data share the same
plan. Static readback does not check the complete tool holder.

A through bore with a circular recess uses `paramforge-turning-v3`.
The blind version uses `paramforge-turning-v4` and stores the drill diameter
and point angle separately. Its 64 mm bore depth is independent of part
length. The 118° point on a Ø45 drill reaches 77.52 mm. The rear end stays
closed. Flat bottoms and opposed blind holes stop calculation.

## Opening a saved .pfarc draft

An explicitly opened draft retains two CAD actions.

- **Save As** records the original STEP bytes and the selected trial radius
  in a new **.pfarc** draft. Reopening verifies the source and replays the
  accepted radius. A failing edit or cancelled operation leaves the previous
  valid preview intact.
- **Export STEP** can write a new, independently reread STEP with the edited
  analytic surface. It does not overwrite the original. An unsupported model
  or a failed readback produces no new file.

A **.pfarc** records only the CAD edit. Reopening the draft requires fresh
machine input for its specialized finish-only workflow.

### Local finish machining in a saved draft

The machining dialog is available for a solid, coaxial two-land shaft with
one concave exterior 90-degree fillet. It is not a general turning cycle:
the blank must already match the target outside the declared local finish
allowance and rear tail. In setup 010 the tool finishes the fillet and its
two tangent leads. The operator parts and turns the workpiece over between
setups. Setup 020 faces the remaining rear tail to the target datum.
Setup 010 can traverse the quarter from cylinder to shoulder (G2), or
reverse the entire pass (G3) when the selected tool's bidirectional finish
feed is explicitly confirmed. Changing just the G number is not equivalent.

1. Open the saved analytic draft. Check the measured outline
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
The specialized draft route uses the same fixed-point primitives but validates actual
STEP and user-supplied conditions, has a separate revision, and does not
accept the test receipt as an input.
