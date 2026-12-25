# RAR test files

These RAR 4 and RAR 5 archives come from libarchive's own test suite, at commit
[2d3a853910193791ca11e71784542603e17f4924](https://github.com/libarchive/libarchive/tree/2d3a853910193791ca11e71784542603e17f4924/libarchive/test),
where they are kept uuencoded (`<name>.uu`); they are decoded here as they are, byte for
byte. libarchive is BSD-2-Clause; its licence is in [COPYING.libarchive](COPYING.libarchive).
Salvor's own RAR tests (`RarTests` in `tests/engine/test_rebuild.py`) cut them into
pieces, scatter the pieces over a disk image and check that each comes back. No RARLAB
program made or reads anything here: the stored archives those tests make for
themselves are written byte by byte, and libarchive reads them all.

| File | What it holds | Bytes | SHA-256 |
|---|---|---:|---|
| `test_rar_multivolume_uncompressed_files.part01.rar` | RAR 4 volumes, stored: the first | 13312 | `0bb5ce5b32b9cbadca71d2513e5a0477cd1ec5356eafdbe49990c7c114dfc4bf` |
| `test_rar_multivolume_uncompressed_files.part02.rar` | RAR 4 volumes, stored: the second | 13312 | `d4ae265f0bc376b6ea9070aefe78c2619200ec5a5d21560a5b688cac86294c10` |
| `test_rar_multivolume_uncompressed_files.part10.rar` | RAR 4 volumes, stored: the last | 3201 | `ab4088e0848dd4f6427f3100d314748585958c808e362bddc4db62e9e222faf9` |
| `test_read_format_rar4_encrypted.rar` | RAR 4, two of its four files encrypted | 311 | `c30dc6d10e59aaab1c863afa469d188c644a22d67d6e50ac7ca887e520f5fc8b` |
| `test_read_format_rar5_arm.rar` | RAR 5, one packed program (an ARM build of ls) | 41082 | `c5b149097c4f3e17239d80d6c9897c1a5aa98608d4f2e74e711bea5ef8ca85dd` |
| `test_read_format_rar5_blake2.rar` | RAR 5, a file with a BLAKE2 hash and no CRC-32 | 642 | `e2889c7498cb8065b9fd2338b142a135b906576a30d24acaf44850cca6fb845a` |
| `test_read_format_rar5_encrypted.rar` | RAR 5, two of its four files encrypted | 391 | `72b69a1d5f5757511e683a9207166c60e91ce0846ae446b8b332b085f9e0ba48` |
| `test_read_format_rar5_multiarchive.part01.rar` | RAR 5 volumes: the first | 15360 | `2f3894dc4b8a1bba90830ef1f89f457b0295b6f9030c70febd57283721bc2ce3` |
| `test_read_format_rar5_multiarchive.part02.rar` | RAR 5 volumes: one in the middle | 15360 | `0a5b7a8923beb5747d67f708f17bdc4ebfc8cf2c3010523332e1a1633d7a4c72` |
| `test_read_format_rar5_multiarchive.part08.rar` | RAR 5 volumes: the last | 9208 | `b86fa56607d4ee98e0374f84040a0e11ab18bc726a8b772151a1feee9c7045a3` |
| `test_read_format_rar5_multiple_files.rar` | RAR 5, four packed files | 1656 | `65305723965a55a89b7e120d54807c6ae30b69532712aa20d3934296799e923b` |
| `test_read_format_rar5_multiple_files_solid.rar` | RAR 5, solid, four files | 677 | `0aa2c652c06304dedd93019663c1d52d5e85055d5fdb8045bfcc4345b90b4a0f` |
| `test_read_format_rar5_solid.rar` | RAR 5, solid, seven files | 1050 | `1149dda288494ab6c954d0e3f2a8831318aaf9c69e7da741729bb0c681f924b5` |
| `test_read_format_rar5_stored_manyfiles.rar` | RAR 5, three files stored as they are | 2586 | `62687f5b5050c71a754f479dda3803cb06359fdfa7af4e62287ed4ac4ed38e8d` |
| `test_read_format_rar5_win32.rar` | RAR 5, a folder and seven packed files | 2968 | `f33f17c7b3f1a623bba4f81b41565860ae9f1589dfaf7386e62a520543390c49` |
| `test_read_format_rar_compress_best.rar` | RAR 4, the same packed at the best setting | 12186 | `7005b3c6e169ae559f0183c5f0640fdd201b329cf61838c1ca45725949fe0e06` |
| `test_read_format_rar_compress_normal.rar` | RAR 4, packed and stored files, and folders | 14617 | `7d32e2ef511d0ade372345440838165df828197eff4d7816880dafde690cce03` |
| `test_read_format_rar_filter.rar` | RAR 4, one packed program (bsdcat.exe) | 94301 | `b058412adcd3329a868cb66561a224eb0acf22ad2d380ef5d9e17e432a47d6a8` |
| `test_read_format_rar_multi_lzss_blocks.rar` | RAR 4, one packed text file | 19842 | `232593586009149311a21c2a3e509ce32c726322a9d971aee6f55676a4caebf1` |
| `test_read_format_rar_multivolume.part0001.rar` | RAR 4 volumes, packed: the first | 60000 | `6c4d7f55cbf0a44aa0cafb283b0fd954ef625c9afc2fbe1cce4f201fc2508c63` |
| `test_read_format_rar_multivolume.part0004.rar` | RAR 4 volumes, packed: the last | 9201 | `229fb3c528593895f63c220843a0c4d2b88170407adc28f12b988e8f27695801` |
