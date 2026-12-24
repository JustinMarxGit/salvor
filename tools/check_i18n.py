#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks Salvor's translations (docs/translating.md).

    python3 -I tools/check_i18n.py --lupdate /usr/lib/qt6/bin/lupdate

1. No plural made by hand: `n === 1 ? qsTr("1 file") : qsTr("%1 files").arg(n)` can't be
   translated into a language with more than two forms. A plural message passes n to
   qsTr: `qsTr("%1 files", "", n)`.
2. app/i18n/salvor_en.ts, the English forms of every plural message, has every plural
   message in the code (lupdate finds them) and nothing else, each with both forms.
3. In every .ts file, each finished translation keeps the source's %1 to %9: the code
   fills them in with .arg(). A plural form may leave out %n ("One more damaged part").
"""
import argparse
import pathlib
import re
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET

ROOT = pathlib.Path(__file__).resolve().parent.parent
APP = ROOT / "app"
PLURALS = APP / "i18n" / "salvor_en.ts"
STRING = r'"(?:[^"\\]|\\.)*"'
# n === 1 ? qsTr(...) <up to the next branch> : qsTr("...%1...").arg(<something with n>)
QML_HAND = re.compile(r'([A-Za-z_][\w.\[\]]*) ===? 1 \? qsTr\(' + STRING + r'\)[^:]{0,200}?:\s*(?:[^?:]{0,80}\? )?qsTr\('
                      + r'("(?:[^"\\]|\\.)*%\d(?:[^"\\]|\\.)*")\)((?:\.arg\([^\n]*?\))+)')
CPP_HAND = re.compile(r'([A-Za-z_][\w.\[\]>-]*) == 1 \? tr\(' + STRING + r'\)[^:]{0,200}?:\s*tr\('
                      + r'("(?:[^"\\]|\\.)*%\d(?:[^"\\]|\\.)*")\)((?:\.arg\([^\n]*?\))+)')
MARKER = re.compile(r"%(\d)")


def hand_made_plurals():
    problems = []
    for path in sorted(APP.rglob("*")):
        if path.suffix not in (".qml", ".mjs", ".js", ".cpp", ".h"):
            continue
        text = path.read_text(encoding="utf-8")
        pattern = QML_HAND if path.suffix in (".qml", ".mjs", ".js") else CPP_HAND
        for m in pattern.finditer(text):
            name = m.group(1)
            # The count itself goes into the plural branch: a plural made by hand.
            if re.search(r"(?<![\w.])" + re.escape(name) + r"(?![\w])", m.group(3)):
                line = text.count("\n", 0, m.start()) + 1
                problems.append(f"{path.relative_to(ROOT)}:{line}: a plural made by hand; "
                                f"pass the number to qsTr instead (docs/translating.md)")
    return problems


def plural_messages(ts):
    """(context, source) -> [forms] for the plural messages of a .ts file still in use."""
    found = {}
    for context in ET.parse(ts).getroot().iter("context"):
        name = context.findtext("name")
        for message in context.iter("message"):
            if message.get("numerus") != "yes":
                continue
            translation = message.find("translation")
            if translation is not None and translation.get("type") in ("obsolete", "vanished"):
                continue
            forms = [] if translation is None or translation.get("type") == "unfinished" else \
                [f.text or "" for f in translation.findall("numerusform")]
            found[(name, message.findtext("source"))] = forms
    return found


def plural_file(lupdate):
    problems = []
    have = plural_messages(PLURALS)
    with tempfile.TemporaryDirectory() as folder:
        fresh = pathlib.Path(folder) / "fresh.ts"
        run = subprocess.run([lupdate, "-silent", "-pluralonly", "-locations", "none", "-source-language", "en",
                              "-target-language", "en", str(APP / "qml"), str(APP / "src"), "-ts", str(fresh)],
                             capture_output=True, text=True)
        if run.returncode != 0:
            return [f"lupdate failed: {run.stderr.strip()}"]
        wanted = plural_messages(fresh)
    rel = PLURALS.relative_to(ROOT)
    for key in sorted(wanted.keys() - have.keys()):
        problems.append(f"{rel}: missing the plural message {key[0]}: {key[1]!r}")
    for key in sorted(have.keys() - wanted.keys()):
        problems.append(f"{rel}: {key[0]}: {key[1]!r} is no longer in the code")
    if problems:
        problems.append("Bring it up to date with: cmake --build <build folder> --target update_translations,"
                        " then give each new message its English forms (docs/translating.md).")
    for key, forms in sorted(have.items()):
        if len(forms) != 2 or not all(forms):
            problems.append(f"{rel}: {key[0]}: {key[1]!r} needs both English forms")
    return problems


def markers():
    problems = []
    for ts in sorted((APP / "i18n").glob("*.ts")):
        for context in ET.parse(ts).getroot().iter("context"):
            for message in context.iter("message"):
                translation = message.find("translation")
                if translation is None or translation.get("type") in ("unfinished", "obsolete", "vanished"):
                    continue
                source = message.findtext("source") or ""
                wanted = set(MARKER.findall(source))
                forms = [f.text or "" for f in translation.findall("numerusform")] or [translation.text or ""]
                for form in forms:
                    if set(MARKER.findall(form)) != wanted:
                        problems.append(f"{ts.relative_to(ROOT)}: {context.findtext('name')}: {form!r} should have "
                                        f"the same %1 to %9 as {source!r}")
    return problems


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--lupdate", help="Qt's lupdate; without it, the plural file isn't compared with the code")
    args = parser.parse_args()
    problems = hand_made_plurals() + markers()
    if args.lupdate:
        problems += plural_file(args.lupdate)
    for problem in problems:
        print(problem, file=sys.stderr)
    if problems:
        return 1
    print(f"translations: no plurals made by hand; {len(plural_messages(PLURALS))} plural messages, each with "
          f"its English forms" + ("" if args.lupdate else " (not compared with the code: no --lupdate)"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
