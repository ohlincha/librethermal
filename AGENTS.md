# LibreThermal for scripts and AI agents

`librethermal-cli --report FILE...` analyses files without a window. The open window is driven with
`librethermal-cli --remote COMMAND [arguments]`.

The window listens from the start on a local socket of this user (same computer only): in a private folder of the user on Linux and
macOS (`$XDG_RUNTIME_DIR/librethermal-UID/remote`, or under the temporary folder), a pipe for this user only on Windows. What a command does is seen in the window. Answers are JSON:
`"ok":true` with the result, or `"ok":false` with `error` and, where there is a question, `choices`.
Exit code: 0 done, 1 refused, 2 no window. Only the window opened first listens (one per user); a second one says so in its status line.
`LIBRETHERMAL_REMOTE` sets another socket name for both. At most 8 connections at once; a command must arrive whole within 10 s.

    librethermal-cli --remote help                 # all commands, arguments, examples
    librethermal-cli --remote open run.csv         # replaces the run shown
    librethermal-cli --remote state                # run, segments, settings, answers
    librethermal-cli --remote gas all inert        # atmosphere of all segments
    librethermal-cli --remote basis 120            # mass % of the mass at 120 °C
    librethermal-cli --remote page DSC
    librethermal-cli --remote mass 5.2             # sample mass in mg
    librethermal-cli --remote glass add 40 90 2    # glass-transition window, °C, segment 2
    librethermal-cli --remote table                # columns with their meaning, rows
    librethermal-cli --remote report report.txt    # an existing file is a question: add --replace
    librethermal-cli --remote simulate tga-air     # answers "busy"; then: wait 30
    librethermal-cli --remote picture window.png
    librethermal-cli --remote reference remove 2   # also: reference name N NAME, reference content N PERCENT
    librethermal-cli --remote range 250 auto       # composition range; auto for either end or both
    librethermal-cli --remote quit                 # while a simulation is played a question: wait, or quit --anyway

- A file is never written through a link; an existing one is a question (`--replace`), and a new one is never put over a file that
  appeared meanwhile. While `quit` closes the window every command but `state` and `help` answers `closing`; `state` says `quit` when
  the window did not close.

- Read `answers` before using a number: "Do not report" and "Check first" say what to do.
- DTG is dm/dT: negative while mass is lost.
- The commands are listed once, in `src/gui/remote.cpp`. A new control needs its `commands` property; the test `window-remote` fails without it.
