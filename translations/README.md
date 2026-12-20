# Translations

Help OpenScope speak your language. You don't need an instrument or any tools,
only a browser.

1. Open the [simulator](https://davidclawson.github.io/OpenScope-2C53T/sim/) and
   choose your language.
2. Correct or add texts in the table. The screen changes as you type, and each
   line says whether the text fits.
3. Press **Copy file**, then **Open on GitHub**, and replace the whole file there
   with what you copied. **Commit changes** helps you send it as a pull request.

A few good corrections are as welcome as a whole language. If yours isn't in the
list, open an issue.

**The firmware is still English only.** These files feed the simulator for now;
the plan for the instrument is in
[issue #124](https://github.com/DavidClawson/OpenScope-2C53T/issues/124).

## The files

One UTF-8 file per language, English text to translation:

```json
{
  "Settings": "Ajustes",
  "Min %s    Max %s": "Mín %s    Máx %s"
}
```

- A text that isn't in the file stays English.
- Keep every `%s`, `%u` and similar code, in the same order.
- Please don't copy the original FNIRSI firmware's translations: those texts are
  FNIRSI's.
- The English text is the key until the firmware has text ids. A script will then
  switch the files over, so no work is lost.

`languages.json` lists the languages. `"draft": true` marks one that no native
speaker has checked yet. Spanish and Russian started as AI drafts.
