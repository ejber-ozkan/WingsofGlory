# WingsofGlory (a Wings of Fury Recomp) — Supported Original Asset Checksums

This project does **not** include copyrighted game assets. To run or build the recompiled game, supply your own legally obtained copy of **Wings of Fury (1990, Broderbund)** for the Commodore Amiga in one of the verified formats below.

## Supported Releases

### 1. Amiga ADF (Floppy Disk Image)

| File | Size (bytes) | CRC32 | MD5 | SHA-256 |
| :--- | ---: | :--- | :--- | :--- |
| `Wings of Fury (1990)(Broderbund).zip` | 350,916 | `3e4d07ca` | `f55e66f02e63dec38d49fe2da63f71f0` | `2c0ee83d6c6f5c13dd2d50ed684189b4eabb0ca18a43a42d31f3243a048a4e1b` |
| `Wings of Fury (1990)(Broderbund).adf` *(inside ZIP)* | 901,120 | `1f355766` | `33373961455aaa64e2b131af9774635` | `d5381b6a1194ee9216e623fe00802f82eb43c14be17449e034b1ce4e0cc08f16` |

### 2. WHDLoad Archive (ZIP)

| File | Size (bytes) | CRC32 | MD5 | SHA-256 |
| :--- | ---: | :--- | :--- | :--- |
| `WingsOfFury_v1.0.zip` | 434,166 | `c42f7326` | `5e8a946a64c383143ee4615a3572f50c` | `a57453f173149aaf0f471d450122c1a0e27ca2ec5e89c5d1cb6c1033a063f9f5` |
| `WingsOfFury/WingsOfFury.Slave` *(v1.0)* | 1,332 | `db4d1821` | `3e68376198d801d10939bd8736d8a234` | `746cb345318a07ff026402b1d2385f05088480acd5c6669abb13e88aa40cc113` |
| `WingsOfFury/data/Disk.1` *(inside ZIP)* | 901,120 | `23c05dc1` | `117935b4137fcd0acf44af2f9e622594` | `654d34be35dea389d470e226308b394f454bf4a7d555b7676ed74faf970ac082` |

### 3. WHDLoad Archive (LHA)

| File | Size (bytes) | CRC32 | MD5 | SHA-256 |
| :--- | ---: | :--- | :--- | :--- |
| `Wings Of Fury.lha` *(file-based WHDLoad install)* | 366,410 | `74a2d476` | `73c3fe42b51274feb632087bdd5bb695` | `59537413d393858489bd426b47f6eb42b660633e8dddb96801bb62e35c6850b5` |

## Notes on Differences Between Supported Sources

- **Broderbund ADF** and **WHDLoad ZIP (`Disk.1`)** are both standard 880 KB AmigaDOS OFS disk images (`DOS\0`) containing the full `Wings_of_Fury/` directory tree (`wings`, `songplay`, `wofsongs`, `shapes/`, `maps/`, `sounds/`, `newarmyfont`).
  - Between the two disk images, the main `Wings_of_Fury/wings` executable (94,292 bytes) differs by only 4 bytes (at file offset `0x00080`), and `shapes/battleship.shp` has a minor size difference (36,070 vs. 35,668 bytes).
- **WHDLoad LHA (`Wings Of Fury.lha`)** contains the game files extracted directly under `WingsOfFury/data/Wings_of_Fury/` (with a 96,716-byte `Wings` executable and matching asset files).
- The asset loader will verify the checksum of the user-supplied archive/disk image (or extracted `Wings_of_Fury/` folder) on first launch before extracting/loading assets.
