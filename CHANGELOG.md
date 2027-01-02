# Changes

## 0.2.1 (2 January 2027)

- Text exports with a separator: a row with an empty or "NaN" cell only in a column that is not used (a derivative that is
  not defined at the first point, or left empty) is read and stays in its segment; a note says how many. A column empty in
  every row is left out with a note, also when the rows stop before it (TA-style "0,30,10,"). A row without a time,
  temperature, mass or heat flow value is still left out and ends its block, as is a short record. Whitespace tables are
  read as before.
- A table of rows with gaps is read too: an all-NaN derivative column, an empty column between two others (also with tabs),
  fewer than five complete rows. A first row without a mass right under the header, and a units row with an empty last
  unit, no longer hide the header. A segment column and a gap together both start a new segment. A mass change that is
  left out (no sample mass) drops no DSC point.
- TA Instruments Q series text exports (header, `StartOfData`, tab-separated rows, event rows -3/-1 left out) are read
  like the data files: sample, Size, method, purge gas. An export not `CLOSED` or of another version is refused.
- The purge gas is named once when two gas numbers carry the same name.

## 0.2.0 (2 January 2027)

- DSC: crystallinity of a polymer, X = (ΔHm − ΔHcc) / (ΔH100 × polymer fraction), from the melting peak on the first heating and the cold crystallization below it. ΔH100 built in for PE (293 J/g), PP (207 J/g) and PET (140 J/g), Wunderlich's values, with the source shown; any other value can be entered, and for other polymers it must be. The result row, the report, the saved run, `--polymer`, `--dh100`, `--polymer-fraction` on the command line and `crystallinity` in the remote give the formula with its numbers. Help says how much published ΔH100 values differ.

## 0.1.10 (2 January 2027)

- Text exports: UTF-16 text without a byte order mark is read. Time columns in min, mins, hr or hours and temperature in °F or
  kelvin written out are converted, under a time or temperature name. A temperature-difference column is not taken as the
  sample temperature.
- The range of a TGA step is the plateau-to-plateau range its loss is measured over; the edge where the DTG falls to 2 % of
  its peak keeps its own name and is not shown. No shown number changes; the drift before the first step already ended at
  the start of this range in 0.1.9.
- The DTG over a narrow step is smoothed over a third of the step's width, as the DSC's slopes on a narrow peak. DTG peak
  heights of narrow steps can come out a few percent higher than before; losses do not change (a logistic step of w = 5 K:
  −0.603 for −0.617 %/°C, was −0.587). Their tangent onset and endset move towards the exact ones (0.3 K at w = 5 K).
- Simulator: tin melts at 231.93 °C with 56.57 J/g (NBS SRM 2220 certificate; was 231.9 °C, 60.4 J/g).

## 0.1.9 (1 January 2027)

- TGA mass losses are read from plateau to plateau: each step was about 1 % of itself too small, because it ended where the DTG had
  fallen to 2 % of its peak (calcium oxalate monohydrate gave 12.23 / 18.99 / 29.82 % for 12.33 / 19.17 / 30.12 %; now exact).
  The drift before the first step, the joining of small parts and the blank uncertainty use the same range. The shown from–to
  temperatures are unchanged. Calculations checked against published formulas and worked examples (new tests).

## 0.1.8 (1 January 2027)

- Driven from outside as LibreXRD: the socket lies in a private folder of the user, only the first window listens (a second says so
  in its status line), files are never written through links or over files that appeared meanwhile, `quit` asks while a simulation
  is played (`quit --anyway`). New: `reference remove|name|content N`, as the reference table; `range FROM auto` and `range auto TO`;
  `state` lists the references and the composition range.

## 0.1.7

- **Which polymer or reference material is in it, and how much:** page Composition and `librethermal-cli --compose`. The sample's mass loss per kelvin is described as a sum of your reference runs. wt% with uncertainty, or "below x"; the residue each polymer leaves is counted; losses that no reference explains are listed. "Below x" counts all unexplained loss in the material's range, so it holds for a material that decomposes less sharply than its reference.
- A reference that loses mass in two steps (PVC, EVA) counts with both in its limit; two references alike in shape but with another residue give their loss together and a wt% range. The dry mass is read on the main heating, after a drying step.
- A limit spans every shift the reference may take. For two alike references the upper end of their wt% range is raised to the limits in the table, never a limit lowered to it. A range that starts after a reference has begun to decompose gives no result for it. In % without the sample mass and without a blank, the limits allow for the drift of a 5 mg sample, and the page says so.
- Reference runs are kept between starts and saved with the run; of several runs of one material the closest in gas and heating rate is used. The report holds the composition.
- Mass in % of the initial mass, the mass at a temperature, the dry mass (plateau) or the final mass (`--basis`).
- Shoulders and further peaks between onset and endset are told at the step, those with the most loss first chosen; a first loss above 125 °C is called volatile (solvent or crystal water?).
- Gas and heating rate written in the file name are offered and used only on request.
- `--compose --json`: amount, uncertainty, limit, range, unexplained losses. Several files: each gets its own composition.

## 0.1.6 (26 December 2026)

DSC only; TGA results are unchanged. Enthalpies with the linear baseline (the default) are unchanged.

- **Corrected: enthalpies with the sigmoidal baseline on a sloping heat flow.** Good lines beside the peak could be refused and replaced by level ones; ΔH was then up to about 25 % wrong. A line is now judged by whether it meets the signal, is straight, and fits the line on the other side.
- **Corrected: two or more overlapping peaks in one window.** Onset and endset were those of the steepest flank, often of the second peak. The onset is now that of the first peak, the endset that of the last, and the row says so.
- **Corrected: ΔCp of a glass transition on cooling had the wrong sign.** It is now positive when Cp is higher above the transition, on heating and on cooling.
- Onsets of narrow peaks (up to 0.2 °C too low) and of samples whose temperature stalls while they melt or crystallise (up to 0.6 °C off).
- Unevenly sampled runs: the 5 K beside a peak are 5 K, whatever the sampling.
- When the baseline leaves ΔH open by 5 % or more, the peak's row says by how much.

## 0.1.5 (26 December 2026)

- The simulated runs are standards: calcium oxalate monohydrate (TGA), indium and tin (DSC).

## 0.1.4 (26 December 2026)

- `librethermal-cli --remote COMMAND` drives the open window: files, pages, every setting, tables, reports, pictures. See AGENTS.md.
- Every number says what it is and of what: basis of the mass %, extrapolated onset and endset, ΔH per gram of sample, segment number of each DSC event. Column titles have tooltips.
- "Sign" is now "Exothermic direction"; "Clear" is "Close run".
- **Corrected: enthalpies with the sigmoidal baseline when two DSC peaks lie close together.** The tangent beside one peak could lie on the flank of the other; ΔH then came out far too large (in the simulated run 85 instead of 55 J/g). Such a tangent is no longer used, and the program says so. The linear baseline, which is the default, was right. All other calculations are unchanged.

## 0.1.3 (24 December 2026)

- The simulated DSC run has a new name; nothing else changed.

## 0.1.2 (23 December 2026)

- Opens TA Instruments files (Q series `.001`; TRIOS `.tri` and `.xls` exports of a TGA).
- A mass loss in air after an inert ramp has its own row, so carbon and ash are told apart.
- Warnings are shown at the number they concern, with two short answers per run.
