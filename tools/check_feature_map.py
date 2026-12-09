#!/usr/bin/env python3
"""Check that every TestDisk, PhotoRec and fidentify feature has a place in Salvor.

Reads the upstream source in third_party/testdisk/src and extracts:
  menu entries      every {'K',"Name","Description"} item of every MenuItem array
  /cmd keywords     every check_command(..., "keyword", n) in the scripting parser
  flags             every command-line flag of testdisk, photorec and fidentify
  file formats      every format PhotoRec offers (array_file_enable[] in file_list.c)
  UI sites          every call into the ncurses UI (questions, menus, key reads,
                    messages) in the files salvor-engine builds; each needs a hook
                    or a reason it doesn't

Then checks:
  docs/feature-map.yaml       maps every menu entry, keyword and flag to a Salvor
                              feature, or lists it as not applicable with a reason
  docs/format-categories.yaml gives every file format a category
  docs/ui-sites.yaml          lists every UI site with a status

CI runs it with no arguments; it fails when upstream adds something Salvor hasn't
placed, or when a file refers to something upstream removed.

  check_feature_map.py                   check (default)
  check_feature_map.py --inventory       print everything extracted, as JSON
  check_feature_map.py --update-ui-sites add new UI sites to docs/ui-sites.yaml as
                                         "todo" and drop ones upstream removed
"""
import json
import re
import sys
from pathlib import Path

import yaml

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "third_party" / "testdisk" / "src"
FEATURE_MAP = ROOT / "docs" / "feature-map.yaml"
FORMAT_CATEGORIES = ROOT / "docs" / "format-categories.yaml"
UI_SITES = ROOT / "docs" / "ui-sites.yaml"

# Files left out of salvor-engine (see engine/cmake/TestDiskSources.cmake). Their
# menus and flags still count: they are features Salvor must offer another way.
ENGINE_EXCLUDED = {"testdisk.c", "phmain.c", "partgptro.c"}
FLAG_FILES = {"testdisk": "testdisk.c", "photorec": "phmain.c", "fidentify": "fidentify.c"}

# Calls that ask the user something, show a menu, read a key or show a message.
UI_CALLS = (
    "ask_confirmation", "ask_YN", "ask_number", "ask_int_ncurses", "ask_string_ncurses",
    "ask_log_location", "ask_location", "get_string", "check_enter_key_or_s",
    "wmenuSelect", "wmenuSelect_ext", "wmenuSimple", "screen_buffer_display",
    "screen_buffer_display_ext", "wgetch", "display_message",
)
UI_DEFINITION_FILES = {"intrfn.c", "intrf.c", "askloc.c"}  # where those live

MENU_ARRAY = re.compile(r"struct\s+MenuItem\s+(\w+)\s*\[\s*\w*\s*\]\s*=\s*\{(.*?)\}\s*;", re.S)
# {'K', "Name", "Description"}; either string may be NULL (filled in at run time, e.g.
# "Expert mode : Yes"). The {0, NULL, NULL} terminator has no quoted key, so it never
# matches.
_C_STRING_OR_NULL = r"(NULL|\"(?:\\.|[^\"\\])*\")"
MENU_ENTRY = re.compile(
    r"\{\s*'((?:\\.|[^'\\]))'\s*,\s*" + _C_STRING_OR_NULL + r"\s*,\s*" + _C_STRING_OR_NULL + r"\s*\}")
CHECK_COMMAND = re.compile(r'check_command\(\s*[^,()]+,\s*"([^"]+)"\s*,\s*\d+\s*\)')
# Partition table keywords (partition_i386, partition_gpt, ...): check_command() is
# called with arch->part_name_option, so the keyword is in the arch struct instead.
PART_NAME_OPTION = re.compile(r'\.part_name_option\s*=\s*"([^"]+)"')
FLAG = re.compile(r'str(?:n)?cmp\(\s*argv\[\s*\w+\s*\]\s*,\s*"([-/][^"]*)"')
FILE_HINT = re.compile(r"const\s+file_hint_t\s+file_hint_(\w+)\s*=\s*\{(.*?)\}\s*;", re.S)
FILE_LIST_ENTRY = re.compile(r"\.file_hint\s*=\s*&file_hint_(\w+)")
HINT_FIELD = re.compile(r'\.(extension|description)\s*=\s*"((?:\\.|[^"\\])*)"')
FUNCTION_START = re.compile(r"^(?:static\s+|inline\s+|const\s+)*[A-Za-z_][\w \t\*]*?\b([A-Za-z_]\w*)\s*\([^;]*$")
UI_CALL = re.compile(r"\b(" + "|".join(UI_CALLS) + r")\s*\(")


def c_string(token):
    """The text of a C string literal token, or None for NULL."""
    return None if token == "NULL" else token[1:-1]


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def read(path):
    return path.read_text(encoding="utf-8", errors="replace")


def engine_sources():
    """The .c files salvor-engine builds, read from Makefile.am like the CMake build."""
    makefile = read(SRC / "Makefile.am").replace("\\\n", " ")

    def var(name, seen=()):
        match = re.search(r"(?:^|\n)" + re.escape(name) + r"[ \t]*=([^\n]*)", makefile)
        if not match or name in seen:
            return ""
        return re.sub(r"\$\((\w+)\)", lambda m: var(m.group(1), seen + (name,)), match.group(1))

    files = []
    for name in ("testdisk_SOURCES", "photorec_C_SOURCES"):
        files += [w for w in var(name).split() if w.endswith(".c")]
    return sorted(set(files) - ENGINE_EXCLUDED)


def extract_menus():
    menus = {}
    unplaced = 0
    for path in sorted(SRC.glob("*.c")):
        text = strip_comments(read(path))
        arrays = list(MENU_ARRAY.finditer(text))
        for array in arrays:
            for entry in MENU_ENTRY.finditer(array.group(2)):
                key, name, description = entry.groups()
                ref = f"menu:{path.name}:{array.group(1)}:{key}"
                menus[ref] = {"name": c_string(name), "description": c_string(description)}
        inside = sum(len(MENU_ENTRY.findall(a.group(2))) for a in arrays)
        unplaced += len(MENU_ENTRY.findall(text)) - inside
    return menus, unplaced


def extract_commands():
    commands = {}
    for path in sorted(SRC.glob("*.c")):
        text = strip_comments(read(path))
        for keyword in CHECK_COMMAND.findall(text) + PART_NAME_OPTION.findall(text):
            commands.setdefault(f"cmd:{keyword}", {"files": []})
            if path.name not in commands[f"cmd:{keyword}"]["files"]:
                commands[f"cmd:{keyword}"]["files"].append(path.name)
    return commands


def extract_flags():
    flags = {}
    for tool, filename in FLAG_FILES.items():
        for raw in FLAG.findall(strip_comments(read(SRC / filename))):
            name = raw.lstrip("-/")
            flags.setdefault(f"flag:{tool}:{name}", {"spellings": []})
            if raw not in flags[f"flag:{tool}:{name}"]["spellings"]:
                flags[f"flag:{tool}:{name}"]["spellings"].append(raw)
    return flags


def extract_formats():
    """The formats PhotoRec offers: the entries of array_file_enable[] in file_list.c,
    with each one's extension and description from its file_hint_t. Not every
    file_hint_t counts: file_template.c is a template for new formats and isn't built."""
    hints = {}
    for path in sorted(SRC.glob("file_*.c")):
        for hint in FILE_HINT.finditer(strip_comments(read(path))):
            fields = dict(HINT_FIELD.findall(hint.group(2)))
            hints[hint.group(1)] = {
                "extension": fields.get("extension", ""),
                "description": fields.get("description", ""),
                "file": path.name,
            }
    formats = {}
    for name in FILE_LIST_ENTRY.findall(strip_comments(read(SRC / "file_list.c"))):
        formats[name] = hints.get(name, {"extension": "", "description": "", "file": None})
    return formats


def extract_ui_sites():
    sites = {}
    for filename in engine_sources():
        if filename in UI_DEFINITION_FILES:
            continue
        function = "<file>"
        counts = {}
        for line in strip_comments(read(SRC / filename)).splitlines():
            start = FUNCTION_START.match(line)
            if start and not line.startswith((" ", "\t", "#")):
                function = start.group(1)
            for call in UI_CALL.findall(line):
                key = (function, call)
                counts[key] = counts.get(key, 0) + 1
                sites[f"{filename}:{function}:{call}#{counts[key]}"] = call
    return sites


# M2b: Rebuild fragmented files (framework + Matroska), right after M2.
# R2-R7: more Rebuild formats, built alongside M3-M6.
MILESTONES = {f"M{n}" for n in range(7)} | {"M2b"} | {f"R{n}" for n in range(2, 8)}
STATUSES = ("planned", "in-progress", "done")
PLATFORMS = {"linux", "windows"}
FEATURE_FIELDS = {"id", "title", "place", "milestone", "status", "writes", "expert",
                  "platforms", "terms", "up", "engine", "test", "note"}
MANUAL_REF = re.compile(r"^manual:(testdisk|photorec|fidentify):[\w.+-]+:[\w.+-]+$")


def check_feature(feature, fid):
    problems = []
    for field in ("id", "title", "place", "milestone", "status"):
        if not feature.get(field):
            problems.append(f"feature {fid}: no {field}")
    for field in sorted(set(feature) - FEATURE_FIELDS):
        problems.append(f"feature {fid}: unknown field {field}")
    if feature.get("milestone") and feature["milestone"] not in MILESTONES:
        problems.append(f"feature {fid}: milestone must be M0-M6, M2b or R2-R7")
    if feature.get("status") and feature["status"] not in STATUSES:
        problems.append(f"feature {fid}: status must be one of {', '.join(STATUSES)}")
    if feature.get("status") == "done":
        for field in ("engine", "test"):
            if not feature.get(field):
                problems.append(f"feature {fid}: done, but no {field}")
    for field in ("writes", "expert"):
        if field in feature and not isinstance(feature[field], bool):
            problems.append(f"feature {fid}: {field} must be true or false")
    platforms = feature.get("platforms")
    if platforms is not None and (not platforms or set(platforms) - PLATFORMS):
        problems.append(f"feature {fid}: platforms must be a non-empty list of linux, windows")
    refs = feature.get("up", []) or []
    if len(refs) != len(set(refs)):
        problems.append(f"feature {fid}: an upstream ref is listed twice")
    for ref in refs:
        if ref.startswith("manual:") and not MANUAL_REF.match(ref):
            problems.append(f"feature {fid}: {ref} should be manual:<tool>:<screen>:<what>")
    return problems


def load_yaml(path):
    if not path.exists():
        return None
    with path.open(encoding="utf-8") as handle:
        return yaml.safe_load(handle) or {}


def check():
    problems = []
    menus, unplaced = extract_menus()
    if unplaced:
        problems.append(f"{unplaced} menu entries outside any named MenuItem array; "
                        "the extractor needs updating")
    upstream = {**menus, **extract_commands(), **extract_flags()}

    # ---- feature map ---------------------------------------------------------------
    fmap = load_yaml(FEATURE_MAP)
    if fmap is None:
        problems.append(f"{FEATURE_MAP.relative_to(ROOT)} is missing")
        fmap = {}
    mapped = {}
    seen_ids = set()
    for feature in fmap.get("features", []):
        fid = feature.get("id", "?")
        problems += check_feature(feature, fid)
        if fid in seen_ids:
            problems.append(f"feature {fid}: id used twice")
        seen_ids.add(fid)
        for ref in feature.get("up", []) or []:
            mapped.setdefault(ref, []).append(fid)
    for item in fmap.get("not_applicable", []):
        if not item.get("reason"):
            problems.append(f"not_applicable {item.get('up')}: no reason")
        for ref in item.get("up", []) or []:
            mapped.setdefault(ref, []).append("n/a")
    for ref in sorted(set(upstream) - set(mapped)):
        detail = upstream[ref]
        label = (detail.get("name") or detail.get("description")
                 or ",".join(detail.get("spellings", [])) or "")
        problems.append(f"unmapped upstream item: {ref} {label}".rstrip())
    for ref in sorted(set(mapped) - set(upstream)):
        if not ref.startswith("manual:"):
            problems.append(f"feature-map refers to {ref}, which upstream doesn't have (any more)")

    # ---- formats ---------------------------------------------------------------------
    formats = extract_formats()
    cats = load_yaml(FORMAT_CATEGORIES)
    if cats is None:
        problems.append(f"{FORMAT_CATEGORIES.relative_to(ROOT)} is missing")
        cats = {}
    known = set((cats.get("categories") or {}).keys())
    assigned = cats.get("formats") or {}
    for name in sorted(n for n, f in formats.items() if f["file"] is None):
        problems.append(f"file_list.c offers {name}, but no file_*.c defines file_hint_{name}")
    for name in sorted(set(formats) - set(assigned)):
        problems.append(f"format without a category: {name} ({formats[name]['extension']}, "
                        f"{formats[name]['description']})")
    for name in sorted(set(assigned) - set(formats)):
        problems.append(f"format-categories lists {name}, which upstream doesn't have (any more)")
    for name, value in assigned.items():
        # One category, or a list when a format covers several kinds of file
        # (riff is wav, avi and cdr; zip includes .docx).
        categories = value if isinstance(value, list) else [value]
        if not categories:
            problems.append(f"format {name}: empty category list")
        for category in categories:
            if category not in known:
                problems.append(f"format {name}: unknown category {category}")

    # ---- UI sites --------------------------------------------------------------------
    sites = extract_ui_sites()
    listed = load_yaml(UI_SITES)
    if listed is None:
        problems.append(f"{UI_SITES.relative_to(ROOT)} is missing (run --update-ui-sites)")
        listed = {}
    entries = listed.get("sites") or {}
    for site in sorted(set(sites) - set(entries)):
        problems.append(f"new UI site, needs a hook or a reason: {site}")
    for site in sorted(set(entries) - set(sites)):
        problems.append(f"ui-sites lists {site}, which upstream doesn't have (any more)")
    for site, entry in entries.items():
        status = (entry or {}).get("status")
        if status not in ("todo", "hooked", "waived"):
            problems.append(f"UI site {site}: status must be todo, hooked or waived")
        if status == "waived" and not (entry or {}).get("reason"):
            problems.append(f"UI site {site}: waived without a reason")

    if problems:
        print(f"feature map: {len(problems)} problem(s)")
        for problem in problems:
            print("  " + problem)
        return 1
    todo = sum(1 for e in entries.values() if (e or {}).get("status") == "todo")
    print(f"feature map: {len(upstream)} upstream items mapped to "
          f"{len(fmap.get('features', []))} features; {len(formats)} formats categorised; "
          f"{len(sites)} UI sites listed ({todo} still to hook)")
    return 0


def update_ui_sites():
    sites = extract_ui_sites()
    listed = load_yaml(UI_SITES) or {}
    entries = listed.get("sites") or {}
    added = [s for s in sites if s not in entries]
    removed = [s for s in entries if s not in sites]
    merged = {site: entries.get(site) or {"status": "todo"} for site in sorted(sites)}
    header = (
        "# Every call into TestDisk's ncurses UI in the files salvor-engine builds.\n"
        "# Without ncurses these calls vanish or answer for the user, so each one needs a\n"
        "# hook (status: hooked) or a reason it doesn't (status: waived, reason: ...).\n"
        "# Keys are file:function:call#n. tools/check_feature_map.py keeps this complete;\n"
        "# --update-ui-sites adds new sites as todo and drops removed ones.\n"
    )
    body = yaml.safe_dump({"sites": merged}, sort_keys=False, width=100, allow_unicode=True)
    UI_SITES.write_text(header + body, encoding="utf-8")
    print(f"ui-sites: {len(merged)} sites ({len(added)} added, {len(removed)} removed)")
    return 0


def main(argv):
    if argv[1:] == ["--inventory"]:
        menus, unplaced = extract_menus()
        print(json.dumps({
            "menus": menus, "menu_entries_outside_arrays": unplaced,
            "commands": extract_commands(), "flags": extract_flags(),
            "formats": extract_formats(), "ui_sites": extract_ui_sites(),
        }, indent=1))
        return 0
    if argv[1:] == ["--update-ui-sites"]:
        return update_ui_sites()
    if argv[1:]:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    return check()


if __name__ == "__main__":
    sys.exit(main(sys.argv))
