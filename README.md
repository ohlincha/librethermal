# LibreThermal

**Thermogravimetry (TGA, DTG) and differential scanning calorimetry (DSC), analysis only.** It controls no
instrument. It reads exported runs and reports mass-loss steps, DSC peaks, enthalpies and glass transitions, and
says which numbers can be reported and what to do about the others.

**Latest release: [0.2.0](https://github.com/ohlincha/librethermal/releases/latest)** (2 January 2027). [All versions](CHANGELOG.md)

Opens files of TA Instruments (Q series `.001`, TRIOS `.tri` and `.xls`). Tried on files of the SDT Q600 and the TGA 5500; other instruments
and TRIOS versions may be refused with a reason.

![LibreThermal on its simulated TGA run](docs/screenshot.png)

The screenshot shows the simulator's TGA of calcium oxalate monohydrate in air (not measured data).

## What it reads

- Text and CSV exports from the instrument software. Columns are found by their names and units: time (s, min),
  temperature (°C, K), mass (mg, %, mass change in %), heat flow (mW, W/g, mW/mg), DTG. Comma, semicolon, tab or
  space separated, decimal point or comma, a units row, several segments (a segment column, or one block per
  segment). Sample mass, atmosphere, blank correction and the sign convention are read from the header when stated.
- Its own run files (.json: data, settings and results), opened like a fresh run.
- TA Instruments Q series data files (.001, .002 ...; [layout](docs/ta-q-series.md)): tried on SDT Q600 files; no TGA Q500 file has been tried.
  Their text export (header, `StartOfData`, tab-separated rows): tried on the TGA Q500 example published with pyTGA.
- Excel exports (.xls) of a TGA run from TA Instruments TRIOS ([layout](docs/ta-trios.md)): the sheets of the method steps, with the purge gas of each step.
- TA Instruments TRIOS data files (.tri; [layout](docs/ta-trios.md)) of a TGA: worked out from one file of a TGA5500. Another file version, or a file without weight (DSC), is refused.

## What it reports

- **TGA:** mass in % of the first point or of the mass at a chosen temperature; DTG by Savitzky–Golay (window
  shown); steps from DTG peaks with tangent onset and endset, DTG peak temperature, mass loss and residue; the
  mass loss of a later hold, e.g. carbon burnt in air; the atmosphere of each segment.
- **DSC:** peaks found per heating and cooling segment, a linear or sigmoidal baseline, onset, peak, endset and
  enthalpy (J/g); glass transitions (onset, midpoint, endset, ΔCp) in a chosen window.
- **Composition (TGA):** how much of each of your reference materials the sample holds, in wt% with its uncertainty or a
  limit that counts all unexplained loss, for example polymers or other reference materials.
- **Answers:** mass losses and temperatures (TGA), heat and temperatures (DSC): can be reported, check first or do
  not report, each with its reason and remedy. The step, residue or peak concerned is marked in the table; Details has
  the figures behind it. Checked: noise, overlapping steps, drift, the effect of a missing blank, heating rate, sign,
  unit, sample mass.

The methods and references are in Help ▸ Methods and references.

## Use

File ▸ Open a run, or drop it on the window; check the sample mass, blank and atmospheres on the right. **Simulate**
plays a synthetic TGA (calcium oxalate monohydrate, air or inert) or DSC (indium and tin) quickly. File ▸ Save run keeps
everything in one file; File ▸ Save report writes the results as text.

On the command line:

    librethermal-cli --report FILE...
    librethermal-cli --report --example        (simulated TGA)
    librethermal-cli --report --example-dsc    (simulated DSC)
    librethermal-cli --json OUT.json FILE
    librethermal-cli --compose FILE --reference ps.csv=Polystyrene --reference pvc.csv=PVC [--json]
                                               (how much of each reference is in it)

`librethermal-cli --remote COMMAND` drives the open window: everything in it has a command, and the answers are JSON
(`--remote help` lists them). For scripts and AI agents: [AGENTS.md](AGENTS.md).
The window listens from the start, only for the same user on the same computer; the window opened first takes the commands.

## Build

C++17 and Qt 6 (Core, Widgets):

    cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build

Installers (.deb, Windows Setup.exe, macOS .dmg) are built by GitHub Actions when a `vX.Y.Z` tag is pushed.

## Licence

MIT. C. André Ohlin, Umeå University. Fonts: Inter and JetBrains Mono (SIL Open Font License).
