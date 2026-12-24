# Translating Salvor

Salvor's window can show its words in other languages. This page is for two groups of
people: translators adding a language, and developers writing text the window shows.

Salvor is only in English so far. **Settings → General → Language** lists the languages there
are translations for. It starts on the system's language, and uses English where there's no
translation.

## What gets translated, and what doesn't yet

Everything Salvor's own window says is translated: buttons, headings, explanations, messages
and the guided recovery.

Not translated yet:

- **What TestDisk and PhotoRec say themselves,** and the messages Salvor's engine sends back
  when something goes wrong. Examples are the questions TestDisk asks during a repair (Repair
  shows them under "What TestDisk asked") and the lines in their logs. Salvor shows these as
  they come.
- **The names of file types** in Deep scan, which come from PhotoRec.
- **The search (Ctrl K).** Its titles and terms come from `docs/feature-map.yaml`, in English.
- **The user guide** (Help → User guide), which is `docs/guide`, in English.
- **What a package installs:** the man page, the AppStream description and the desktop file.

## Adding a language

You need a build of Salvor ([building.md](building.md)) and Qt Linguist, Qt's translation
editor. Qt Linguist is in the `qt6-tools` package on Arch (run it as `linguist6`),
`linguist-qt6` on Debian and Ubuntu, and `qt6-linguist` on Fedora.

1. Choose the language's code: the language alone (`de` for German) or the language and its
   region (`pt_BR` for Brazilian Portuguese). Use the region only when it matters.
2. Add the code to `SALVOR_LANGUAGES` in `app/CMakeLists.txt`:

   ```cmake
   set(SALVOR_LANGUAGES de)
   ```

3. Make the language's file. Configure, then run:

   ```sh
   cmake --build --preset dev --target update_translations
   ```

   This writes `app/i18n/salvor_de.ts` with every message in the window.
4. Open it in Qt Linguist (`linguist6 app/i18n/salvor_de.ts`) and translate. You don't have to
   finish: messages you haven't translated show in English.
5. Build and try it. The translation is built into the program, and Settings → General →
   Language lists it.
6. Run the checks: `ctest --preset dev -R i18n`. They make sure every translation keeps the
   markers described below.
7. Send a pull request with the `.ts` file and the line in `app/CMakeLists.txt`.

When the code changes later, run `update_translations` again. New messages are added as
unfinished, and Qt Linguist shows them first.

### The markers in a message

- **`%1`, `%2` and so on** are filled in by Salvor: a name, a size, a folder, a number.
  Keep every one. You can move them, as your language's word order needs.
- **`%n`** is the number a plural message is about.
- **Plural messages** have one box for each form your language has. Polish has three, for
  example: one for 1, one for 2 to 4, and one for 5 and more. Qt Linguist knows how many
  forms each language has and labels the boxes.

Salvor groups the digits of big numbers itself ("12 345").

## For developers: text the window shows

Every word the window shows goes through `qsTr()` in QML, or `tr()` in C++.

- **Whole sentences.** Don't build a sentence from pieces: word order differs between
  languages. Put markers in one sentence instead:
  `qsTr("Copying from %1 stopped: %2 of %3 files copied")`.
- **Plurals take the number.** Pass it as the third argument, and write the English plural:

  ```qml
  qsTr("%1 files", "", n).arg(Theme.grouped(n))
  qsTr("%n more damaged parts were passed over in the same way.", "", n)
  ```

  Never choose between two messages yourself, as in
  `n === 1 ? qsTr("1 file") : qsTr("%1 files").arg(n)`: a language with three forms can't be
  translated that way. The `i18n` test (`tools/check_i18n.py`) fails when it finds one.
- **A sentence for exactly one can still be its own,** as long as the plural message takes the
  number: `n === 1 ? qsTr("The file it found is in the folder.") : qsTr("The %1 files it found
  are in the folder.", "", n).arg(Theme.grouped(n))`.
- **Help the translator.** A comment starting `//:` on the line before a message reaches the
  translator in Qt Linguist. Use it to say what `%1` is when that isn't obvious.

### English's plural forms

English needs a translation file too: `app/i18n/salvor_en.ts`. It holds only the plural
messages, with their two English forms ("1 file" and "2 files"). After adding or changing a
plural message:

1. Run `cmake --build --preset dev --target update_translations`.
2. Give each new message in `app/i18n/salvor_en.ts` its English forms, in Qt Linguist or in
   the file: the first `numerusform` is for one, the second for any other number. Both forms
   keep every `%1` to `%9` the code fills in. The form for one may leave out `%n`, as in
   "One more damaged part was passed over in the same way."
3. Run `ctest --preset dev -R i18n`. It fails if the file is missing a plural message, still has
   one the code no longer uses, or has a message without both forms.

## How it fits together

- The `.ts` files are in `app/i18n`. The build turns each into a `.qm` file and builds it into
  the program under `:/i18n` (`qt_add_translations` in `app/CMakeLists.txt`).
- When Salvor starts, it loads English's plural file first and the chosen language on top of
  it, so a message a translation doesn't have yet shows in English, plurals included. Qt's own
  translations for its dialogs (the folder picker) are loaded too, where this copy of Qt has
  them. This is `app/src/Languages.cpp`.
- Changing the language in Settings takes effect at once; no restart is needed.
- The `.ts` files don't record where each message is in the code (lupdate's
  `-locations none`), so moving code doesn't change them.
