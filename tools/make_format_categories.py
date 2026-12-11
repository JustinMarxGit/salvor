#!/usr/bin/env python3
"""Builds the app's list of file types by category (Deep scan → File types) from
docs/format-categories.yaml and PhotoRec's own formats in third_party/testdisk.

    python3 -I tools/make_format_categories.py           write app/resources/format-categories.json
    python3 -I tools/make_format_categories.py --check   fail if that file is out of date (CI)

The engine's list_formats names each format by its place in file_list.c, with its
extension and description; the app finds the format here by extension and description
(docs/protocol.md, list_formats). The file is committed, so building the app needs
neither Python nor PyYAML.
"""
import json
import re
import sys
from pathlib import Path

import yaml

TOOLS = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS))  # -I leaves the script's own folder out
from check_feature_map import FORMAT_CATEGORIES, ROOT, extract_formats  # noqa: E402

OUTPUT = ROOT / "app" / "resources" / "format-categories.json"
ESCAPES = {"n": "\n", "t": "\t", "r": "\r"}


def c_text(literal):
    """The text a C string literal's body stands for: \\" is ", \\\\ is \\."""
    return re.sub(r"\\(.)", lambda m: ESCAPES.get(m.group(1), m.group(1)), literal)


def build():
    cats = yaml.safe_load(FORMAT_CATEGORIES.read_text(encoding="utf-8"))
    assigned = cats["formats"]
    formats = []
    for name, hint in extract_formats().items():
        value = assigned.get(name, "other")
        formats.append({
            "name": name,
            "extension": c_text(hint["extension"]),
            "description": c_text(hint["description"]),
            "categories": value if isinstance(value, list) else [value],
        })
    categories = [{"id": key, "title": title} for key, title in cats["categories"].items()]
    return json.dumps({"categories": categories, "formats": formats}, ensure_ascii=False, indent=1) + "\n"


def main():
    text = build()
    if "--check" in sys.argv[1:]:
        current = OUTPUT.read_text(encoding="utf-8") if OUTPUT.exists() else ""
        if current != text:
            sys.exit("app/resources/format-categories.json is out of date: "
                     "run python3 -I tools/make_format_categories.py")
        print("format categories: up to date")
        return
    OUTPUT.write_text(text, encoding="utf-8")
    count = len(json.loads(text)["formats"])
    print(f"format categories: {count} formats written to {OUTPUT.relative_to(ROOT)}")


if __name__ == "__main__":
    main()
