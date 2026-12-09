#!/usr/bin/env python3
"""Builds the app's search index (Ctrl K) from docs/feature-map.yaml.

    python3 -I tools/make_search_index.py           write app/resources/search-index.json
    python3 -I tools/make_search_index.py --check   fail if that file is out of date (CI)

The index is committed, so building the app needs neither Python nor PyYAML.
"""
import json
import sys
from pathlib import Path

import yaml

ROOT = Path(__file__).resolve().parent.parent
FEATURE_MAP = ROOT / "docs" / "feature-map.yaml"
INDEX = ROOT / "app" / "resources" / "search-index.json"


def build():
    features = yaml.safe_load(FEATURE_MAP.read_text(encoding="utf-8"))["features"]
    entries = []
    for f in features:
        entries.append({
            "id": f["id"],
            "title": f["title"],
            "place": f["place"],
            "milestone": f["milestone"],
            "status": f["status"],
            "writes": bool(f.get("writes", False)),
            "expert": bool(f.get("expert", False)),
            "platforms": f.get("platforms", ["linux", "windows"]),
            "terms": [str(t) for t in f.get("terms", [])],
        })
    return json.dumps({"features": entries}, ensure_ascii=False, indent=1) + "\n"


def main():
    text = build()
    if "--check" in sys.argv[1:]:
        current = INDEX.read_text(encoding="utf-8") if INDEX.exists() else ""
        if current != text:
            sys.exit("app/resources/search-index.json is out of date: run python3 -I tools/make_search_index.py")
        print("search index: up to date")
        return
    INDEX.parent.mkdir(parents=True, exist_ok=True)
    INDEX.write_text(text, encoding="utf-8")
    count = len(json.loads(text)["features"])
    print(f"search index: {count} features written to {INDEX.relative_to(ROOT)}")


if __name__ == "__main__":
    main()
