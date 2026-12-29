# Ways to help

You don't need to write code for most of these. For code, start with
[CONTRIBUTING.md](../CONTRIBUTING.md).

## With just your scope

- **Run it and tell us what happened**, working or not. Include your board
  revision and the build line from Settings › About. Open an
  [issue](https://github.com/DavidClawson/OpenScope-2C53T/issues).
- **Try the new scope menus** and say how they feel
  ([#146](https://github.com/DavidClawson/OpenScope-2C53T/issues/146)).
- **Try our own FPGA design** ([guide](fpga_guide.md#try-it)). It has only run on
  one scope.
- **Suggest what the FPGA should do next**
  ([discussion](https://github.com/DavidClawson/OpenScope-2C53T/discussions/150)).
- **Suggest sounds** for the beeps and chimes
  ([#147](https://github.com/DavidClawson/OpenScope-2C53T/issues/147)).

## With instruments

[Test it yourself](test_it_yourself.md) has the equipment list, the commands and what
to report.

- **A signal source and a good multimeter.** The volts/div for ranges 4 to 7 come
  from two units, the rest from one. Put a 100 Hz sine into the scope, and compare
  the scope's Vrms with the multimeter's AC volts at a few settings.
- **A known current.** We have no check of the meter's current ranges under OpenScope.
- **A logic analyzer.** We don't know what clock FNIRSI's design sends to the
  converters. The candidates are 50, 62.5 and 125 MHz; read the
  [prediction sheet](../reverse_engineering/fpga-bitstream/docs/11-bench-prediction-sheet.md)
  before you probe.
- **Board photos.** Two board revisions are known
  ([details](board_revisions.md)). If yours looks different, photos near the
  FPGA, the flash chip and the input stage are very useful.

## With other skills

- **Translate.** Spanish is being worked out in
  [#124](https://github.com/DavidClawson/OpenScope-2C53T/issues/124).
- **Write a guided procedure** for your trade, such as automotive or HVAC
  ([format](../modules/README.md)). The firmware can't read them yet.
- **Write up your first install** on Windows or Linux.

## Open puzzles

- **Why does only the slow way of loading the FPGA work?** Sending the same bytes
  through the processor's SPI hardware fails, and stock does exactly that. We
  ruled out the obvious difference, the `0x05` erase command.
- **Why do carry chains break our FPGA design?** It simulates correctly and
  answers with constant bytes on the chip
  ([open questions](../fpga/README.md#open-questions)).
- **Where do these FPGA pins go?** Pins 2 and 3 (PLL feedback), 19, 37 and 38
  (DONE and READY), and 40 to 43. A multimeter and patience are enough.
- **What does Gowin's full IDE produce** for a minimal PLL on this part? That
  would confirm the settings we decoded from the free Education edition.

## Solved with your help

- **Loading the FPGA.** [@maksidze](https://github.com/maksidze) captured a full
  stock boot, which showed we had been sending the wrong bytes.
  [@Stlkv](https://github.com/Stlkv) then moved maksidze's loader onto this scope,
  and it started on the first try
  ([#18](https://github.com/DavidClawson/OpenScope-2C53T/issues/18),
  [the story](devlog/2026-08-13-cold-boot-to-scope.md)).
- **The timebase.** It's one register in the FPGA
  ([how we found out](experiments/2026-08-19-17-the-timebase-button-did-nothing.md)).
- **The mystery output on FPGA pin 32.** It tells the processor that a record has
  been handed over.
- **A second board revision**, documented by
  [@saulvalenzuela23](https://github.com/saulvalenzuela23)
  ([#37](https://github.com/DavidClawson/OpenScope-2C53T/issues/37)).
- **Installing from Windows**, step by step with screenshots, by
  [@baraa1936](https://github.com/baraa1936)
  ([#20](https://github.com/DavidClawson/OpenScope-2C53T/issues/20)).
