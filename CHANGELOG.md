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
