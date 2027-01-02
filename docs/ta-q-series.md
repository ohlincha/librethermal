# TA Instruments Q series data files (.001, .002 ...)

Our own description, worked out from two files of an SDT Q600 (TGA and DSC at once, header version 2.0). **No file of
a TGA Q500 has been tried.** Reader: `src/core/ta_qseries.cpp`. TRIOS files (.tri) are something else: see [ta-trios.md](ta-trios.md).
All numbers are little-endian.

## Layout

| Part | Content |
|---|---|
| Header | UTF-16 with byte order mark, lines ending CR LF. Line 1 `CLOSED`, line 2 `VERSION 2.0`, then `Key value` lines |
| End of header | form feed (U+000C) at the start of a line |
| 1 byte | number of columns, the same as `Nsig` |
| Rows | one float32 per signal, in the order `Sig1` ... `SigN`, units as named there; no padding |
| End row | first column -100, second 20, the others 0 |
| Method steps | 20 bytes each to the end of the file: step number (1 byte), kind (1 byte), three float32 (or an integer) parameters, 2 bytes, end time (uint32, seconds since 1970) |

The second value of the end row equals the length of a step record. The step records are not used by the reader;
only their total length, the first number (1) and the order of the end times are checked. An end row with another second value is refused.

Header lines used: `Instrument`, `Sample`, `Size`, `Method`, `OrgMethod n: ...` (the method's steps), `Date`, `Time`,
`Exotherm`, `Controls Gas n`, `Xcomment Gasn: name flow`, `Nsig`, `Sig1` ... The operator is not read.

## Established (Q600 files)

- With 1 byte before the rows and `Nsig` columns, the time never goes back, starts near 0 and has steps equal to the
  sampling interval; every other column stays in a sensible range; no byte is left over.
- The first weight equals `Size` to 0.01 %, or 0.001 mg.
- The temperature rises at the rate of the method's ramp to its final temperature, and the purge flow column equals
  the method's mass flow.
- The end times of the step records differ by the duration of the run, and their parameters are the method's.
- `Exotherm Up`: the melting of a polymer is a dip in the heat flow, so exothermic is up in the stored numbers.

## Inferred

- **TGA Q500.** That it writes the same layout with its own signals. Its header and columns (time, temperature, weight,
  balance purge flow, sample purge flow) are known from a *text export* of a Q500 published with pyTGA (MIT licence,
  https://github.com/MyonicS/pyTGA, `example_data/manufacturers/TAInstruments_example_file.txt`; no code used).
  The header lines there are the same as in the Q600 files, with version 2.0.
- **Marker rows.** That text export has rows with a negative whole number as time and zeros after the second
  column: -3 where the method selects a gas (second value: gas number), -1 at the end, where storage stops. The reader
  leaves out such rows and says so. The Q600 files have none except the end row.
- That the byte before the rows is the number of columns (7 in both files). Another value is refused.
- `Exotherm Down` has not been seen: the sign convention is then given as not stated.

## Refused, with the reason

Another version, a file that is not `CLOSED`, a header without a form feed, signal names that do not match `Nsig`, a
different column count in the data, no end row, step records of the wrong length, a time that goes back, values that are
not numbers, impossible temperatures, unknown units of time or temperature.

## Atmosphere

The purge gas comes from the gas numbers that the method selects (or `Controls`), and any -3 row, and the names given for those numbers. It
is never assumed. When a run uses gases of different kinds the segments stay "not stated" and the user
enters them.

## Text export

The same software writes a text export: the header as `Key<tab>value` lines (`CLOSED`, `Version 2.0`, the same keys
as above, values after a tab), a line `StartOfData`, then one line per row, tab-separated numbers in the order `Sig1` ...
`SigN`. Rows with a negative whole number as time and zeros from the third column on are events (-3: gas selected, the
second value its number; -1: storage off) and are left out. Seen in the TGA Q500 example published with pyTGA
(UTF-16 with byte order mark; the reader also takes UTF-8 or Latin-1). Reader: `readTaQText` in
`src/core/ta_qseries.cpp`; the header, columns, units, sample mass and purge gas as for the data files. Refused: a state
other than `CLOSED`, another version, a row with another number of values, a value that is not a number, a time that
goes back. When the header is not one of these, the file is read as a plain table if it can be.
