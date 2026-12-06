# AGENTS.md（SplashBox）

- 実機（CoreS3・StopWatch）へ書く前に、ランチャーの決まり（souten-yd/M5BootLoader の `docs/rules.md`）を読む。
  - `pio run -t upload` は使わない。ランチャー入りの env（`*-launcher`）は、ランチャーから入れるか、`esptool write_flash <面の開始> firmware.bin` で書く。
  - 書く前に、機器（MAC）・`fuser`・区画表・`grep -ac "CDLAUNCHER-SHIM:1" firmware.bin` を確かめる。
  - `src/launcher_shim.h` は M5BootLoader の `shim/launcher_shim.h` の写し。直すときは向こうを正本にする。
- 結論・報告・PR 本文は日本語で書く。
