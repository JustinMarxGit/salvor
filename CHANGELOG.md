# Changelog

Every notable change is listed here. Versions follow semantic versioning and are tagged `vX.Y.Z`;
tags ending in `-test.N` are test builds.

## Unreleased

- Project set up: repository, licences, and the TestDisk fork as a submodule
  (`third_party/testdisk`, branch `salvor-hooks`).
- Engine build: CMake compiles the whole TestDisk/PhotoRec core without its text interface and
  links it into one program, `salvor-engine` (for now it only reports versions and lists
  drives). The source list is read from TestDisk's own `Makefile.am`, and the generated
  `config.h` is checked against the one TestDisk's autotools build makes
  (`tools/check_config_parity.py`, `tools/build_stock_testdisk.sh`).
- Feature map: every TestDisk, PhotoRec and fidentify menu entry, scripting keyword and
  command-line option now has a place in Salvor (`docs/feature-map.yaml`), every PhotoRec file
  format has a category (`docs/format-categories.yaml`), and every point where the core would
  talk to a terminal is listed for a hook (`docs/ui-sites.yaml`). `tools/check_feature_map.py`
  fails when TestDisk adds something Salvor hasn't placed.
- CI builds and tests the engine on every push: Arch Linux, Ubuntu 22.04 (the base of the Linux
  AppImage) and Windows (MSYS2). It also runs the feature-map check and compares `config.h` with
  TestDisk's own build.
