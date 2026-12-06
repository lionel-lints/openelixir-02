# Pattern page browsing test (host)

Runs the real pattern page (`menu.c`, `buttonHandler.c`, `ledHandler.c`, `projectBrowse.c`), preset
manager and sequencer on a copy of an SD card (`fatfs_host.c` maps the FatFS calls onto a folder;
everything else they call, such as the sound engine, LCD and UART, is a generated no-op stub).

A pattern of another project is loaded into an empty slot of the own project, where it plays as
unsaved changes. From that state each browsing action is tried: the encoder and bank buttons in
the other project's list, a step button or the encoder on an empty slot there, step and bank
buttons while the project list is shown, back to the own list, the step button and the encoder on
the playing slot, closing and opening the page. After each the sequencer runs on for 10 s: the
same pattern must still play, with hits. Two controls: another pattern of the other project, and
another own slot, do replace it.

```sh
test/patternbrowse/run.sh <copy of an SD card> [own project] [other project]   # default 4 1
```

Linux only (the register ranges are mapped at fixed addresses, like `test/engine`); on a Mac in
Docker. The own project needs an empty slot, the other one two patterns and an empty slot in its
first bank. `SAN=1` builds with AddressSanitizer (only up to the mapping: it reserves that range).
