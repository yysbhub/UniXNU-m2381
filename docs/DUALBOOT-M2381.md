# Meizu 20 Classic (`m2381`, 256 GB UFS) Non-Destructive Dual-Boot & First-Boot Guide

> **Verification status**: Stage 0 non-destructive real-device verification **PASSED 100%** on the target Meizu 20 Classic (`M2381-10`, Flyme `10.2.0.0A`, 16 GiB LPDDR5X, 256 GB UFS) with zero brick and zero Android data loss: Slot B AVB-preserving UEFI menu → 16K LZMA `DarwinBoot` (`TGran16=1`) → XNU 24A446 16K MMU + 8-core SM8550 AMP → `corecrypto` POST → IOKit → `NativeUfs` SMMU bank-68 VA64 takeover of Meizu `UFSDxe` (`SMR2 -> CBNDX=2`) → 19 live SCSI `READ(10)` UFS 4.0 DMA transfers verifying exact GPT `userdata` span `0x238f68..0x3a9b3fa`, plus clean rollback to Stock Flyme Slot A.

---

## 1. Hardware Storage Constraints & Real Live Partition Layout

### 1.1 ABL Boot Constraint (Why `payload.img` Lives on a FAT32 Partition)
Unlike Xiaomi Pad 6S Pro (`sheng`), Meizu 20 Classic's stock ABL (`LinuxLoader`) constrains its gunzip window to `[0x80080000, 0x85580000)` (~85 MiB total for kernel + ramdisk + DT gap). Therefore:
- `boot-adsp.img` (~30.4 MiB: BootShim + gzipped `SILICIUM_UEFI.fd` + appended squashed stock `adsp.mbn`/`adsp_dtb.mbn`) stays well below the ABL gunzip window.
- `payload.img` (99 MiB FAT32 volume `M2381ESP`, ~21 MiB used / ~77 MiB free using LZMA-compressed `kernel.macho` + 16K `NativeMetal` `gpuaddon.bin` + trustcache + ADT + `data.dbr`) is loaded by UEFI `DarwinBoot` via `EFI_SIMPLE_FILE_SYSTEM_PROTOCOL` scanning for `\EFI\UniXNU\unixnu.toml`.

### 1.2 Live `sde` (LUN 4, 4.0 GiB, 4096 B Sectors) — Active Slot A vs Idle Slot B
Active stock Flyme Android runs on **Slot A** (`boot_a` + `recovery_a`), leaving **Slot B completely idle**:

| Partition | LBA Range (4 KiB) | Size | Current Role | Dual-Boot Role |
|---|---:|---:|---|---|
| `sde13` `boot_a` | `114,054..138,629` | 96.0 MiB | Stock Flyme boot (active) | **UNTOUCHED (Stock Flyme)** |
| `sde27` `recovery_a` | `316,006..341,605` | 100.0 MiB | Stock Flyme recovery (active) | **UNTOUCHED (Stock Flyme)** |
| `sde43` `boot_b` | `458,227..482,802` | 96.0 MiB | Inactive Slot B boot | Optional UniXNU `boot-adsp.img` (~30.4 MiB) |
| `sde56` `recovery_b` | `652,499..678,098` | 100.0 MiB | Inactive Slot B recovery | **UniXNU `payload.img` (99.0 MiB FAT32 `M2381ESP`)** |

### 1.3 Live `sda` (LUN 0, 234.4 GiB, 4096 B Sectors, 32 GPT Slots)
- Total sectors: `61,453,312` (`first usable = 6`, `last usable = 61,453,306`).
- Used GPT entries: `22 / 32` (**10 free GPT slots available**).
- `sda22` `userdata`: LBA `2,330,472..61,453,306` (`0x238f68..0x3a9b3fa`), **225.5 GiB**, formatted as **`f2fs` with `inlinecrypt` (FBE)** mounted via `/dev/block/dm-44` (~71 GiB used / 154 GiB free).

> **Critical F2FS constraint**: `resize.f2fs` only supports **growing** an F2FS filesystem and cannot shrink `sda22` in-place; additionally, Android FBE (`inlinecrypt`) ties key metadata on `sda20 (/metadata)` to `sda22`. Therefore, carving out a dedicated `sda23` (`linux`) partition requires a verified backup (already completed and SHA-256 verified) before repartitioning `sda22` + `sda23` and restoring Android data.

---

## 2. Two-Stage Rollout Plan

### Stage 0 — Zero-Data-Touch First Bringup (**Hardware-Verified ✅**)
**Touches ZERO Android Slot A boot partitions and ZERO `userdata` blocks.**

- **Meizu ABL Fastboot & AVB Findings (Binary & Hardware Verified)**:
  - Stock Flyme `10.2.0.0A` ABL strips `fastboot boot` (`unknown command`); Slot B (`boot_b` + `recovery_b`) must be flashed and activated via `fastboot --set-active=b`.
  - `vbmeta_b` carries a `CHAIN` descriptor for `recovery_b` (`rbi=1`). Flashing a bare 99 MiB FAT32 image onto 100 MiB `recovery_b` leaves an orphaned stock `AVBf` footer whose `vbmeta_offset` points into overwritten FAT32 data, causing `avb_slot_verify` to return fatal `ERROR_INVALID_METADATA (6)` and mark Slot B `unbootable`.
  - **Fix (100% verified on device)**: Wrap the 99.00 MiB FAT32 ESP (`0x0000000..0x6300000`) into a 100.00 MiB image placing the genuine stock Meizu-signed 2,240-byte `AVB0` block verbatim at `0x6380000` (99.50 MiB, outside FAT32) and updating only `vbmeta_offset = 0x6380000` in the 64-byte `AVBf` footer at `0x63fffc0`. Both Slot A (Stock Flyme Android) and Slot B (UniXNU) remain valid simultaneously.
- **What stays 100% untouched**: `boot_a`, `recovery_a`, `vbmeta_*`, `sda` GPT, `sda20 (/metadata)`, `sda22 (userdata)`.
- **What Stage 0 verified on real hardware**:
  - ABL → `BootShim` → `SILICIUM_UEFI.fd` GOP (`0xB8000000`, 1080×2400 BOE OLED) → `DarwinBoot` 16K + raw LZMA decompression (`kernel.macho` 24A446 16K + `NativeMetal`).
  - Hardware `ID_AA64MMFR0_EL1 = 0x22200101122` (`PARange=2`, `TGran16=1 [supported]`), 16K MMU enable, 8-core SM8550 AMP (`cluster-type` E/P), `arm_vm_init` (`0x4a256` 16K pages ≈ 4.63 GiB), `corecrypto` POST HMAC, IOKit, and OLED `panic_screen`.
  - `NativeUfs` (`HC ver=0x400`, `hce=1`) cleanly retook Meizu `UFSDxe`'s `SMR2 (0x80000060) -> CBNDX=2` onto bank 68 (`0x44`) with `VA64=1` and zero SMMU faults, executing 19 SCSI `READ(10)` DMA reads (`DMA=0x8c96ac000`) and confirming `userdata=0x238f68..0x3a9b3fa` with zero writes (`log=0 data-persist=0`).
- **Instant return to Flyme Android**:
  ```bash
  fastboot --set-active=a && fastboot reboot
  ```
- **Full Stage 0 rollback**:
  ```bash
  fastboot flash boot_b <backup_dir>/partitions/boot_b.img
  fastboot flash recovery_b <backup_dir>/partitions/recovery_b.img
  fastboot --set-active=a && fastboot reboot
  ```

---

### Stage 1 — Full Non-Destructive Dual-Boot (Flyme Android + iPadOS 27 Coexistence)

#### 2.1 Exact 1 MiB-Aligned `sda` GPT Split Plan (4096 B Sectors)

| Partition | GPT Name | Start LBA (dec / hex) | End LBA (dec / hex) | Sectors | Size | Purpose |
|---|---|---:|---:|---:|---:|---|
| `sda1..sda21` | *(stock)* | `6` .. `2,330,471` | *(unchanged)* | — | ~8.9 GiB | 100% stock Flyme/QCOM partitions |
| `sda22` | `userdata` | `2,330,472` (`0x238f68`) | `44,676,095` (`0x2a9b3ff`) | `42,345,624` | **161.54 GiB** | Stock Flyme Android F2FS (`inlinecrypt`) — fits 71 GiB data + 90 GiB headroom |
| `sda23` | `linux` | `44,676,096` (`0x2a9b400`) | `61,453,306` (`0x3a9b3fa`) | `16,777,211` | **64.00 GiB** | UniXNU iPadOS 27 root (`SHNGROOT`: OS + SystemOS ~10 GiB) + persistent APFS Data (`16`–`32` GiB) + 1 GiB UFS log reserve |

Boundary verification:
- `44,676,096 = 0x2a9b400`, divisible by `256` (exact **1 MiB** alignment on 4 KiB sectors).
- `sda22` ends at `44,676,095` (`0x2a9b3ff`), contiguous with `sda23` start `44,676,096`, zero overlap.
- `sda23` ends at `61,453,306` (`0x3a9b3fa`), matching the exact `last usable sector` of `sda`.
- GPT entry count becomes `23 / 32` (9 slots remain free).

#### 2.2 Built-In Kernel & Build Support (`target_partition = "linux"`)
`UniXNU` and `UniXNU-m2381/drivers/ShengUfs/RootLayout.h` already support targeting the `linux` GPT partition on LUN 0 with **zero code patches**:
- Setting `target_partition = "linux"` in `board.toml` `[userdata]` makes `scripts/unixnu/kernel.py` pass `UNIXNU_SHENG_ROOT_PARTITION=linux` to both `ShengUfs` (`NativeUfs.cpp` / `RootLayout.h`) and `SourceStorage.cpp`.
- At boot, `ShengUfs` validates the LUN 0 GPT CRC32, locates the UTF-16LE `"linux"` partition (`sda23`), verifies the `SHNGROOT` manifest SHA-256, and never writes outside `sda23`.

To switch a build to Stage 1 dual-boot, update `[userdata]` in `board.toml`:
```toml
[userdata]
target_partition = "linux"
first_lba = 0x2a9b400              # 44676096 (sda23 start, 1 MiB aligned)
last_lba  = 0x3a9b3fa              # 61453306 (sda23 end, 64.00 GiB)
lba_bytes = 4096
windows = [
  { name = "OS", component = "OS" },
  { name = "SystemOS", component = "Cryptex1,SystemOS", optional = true },
]
```
> **IMPORTANT**: `UniXNU/scripts/unixnu/userdata.py` prints a generic `fastboot flash userdata ...` hint at the end of `unixnu build userdata`. When using Stage 1 dual-boot, **ALWAYS flash to `linux` (`fastboot flash linux userdata-root.img`), NEVER `fastboot flash userdata`!**

#### 2.3 Prerequisites Before Any Repartitioning
1. **Verified device backup** (already stored locally on PC under `backups/m2381-20261231/`):
   - All 39 critical raw partitions (`boot_a/b`, `recovery_a/b`, `vendor_boot_a/b`, `init_boot_a/b`, `vbmeta*`, `dtbo*`, `metadata`, `persist`, `modemst1/2`, `fsg`, `fsc`, `devinfo`, `proinfo`, etc.) + `sda`–`sdf` GPT backups.
   - Decrypted Android `userdata` archives (5 `.tar.zst` volumes, 130,103 members, SHA-256 verified).
2. **Real 24A446 installation seed (`data-24A446.dbr`)**:
   - Generated once on macOS 26 via `.github/workflows/build-ios27-data-seed.yml` (encrypted with `UNIXNU_DATA_SEED_PASSPHRASE`) or a local Mac (see Section 3).
   - **Immutable installation state**: keep `data-24A446.dbr` safely on PC; its APFS volume UUID binds `CONFIG_XNU_OWNER_DATA_VOLUME_UUID` in the kernel build.
3. **24A446 root image (`userdata-root.img`) + verified-root policies (`root-policies.bin`)**:
   - Built from the 24A446 IPSW (`OS` + `Cryptex1,SystemOS`, volume UUIDs `2F8E6EED-68D5-4261-B8A3-12571BAA2DD4` & `F914C62A-AD00-47C6-8281-5746291C339A`; decrypting AEA DMGs requires macOS `/usr/bin/aea` once).
4. **Device ECID (`unique_chip_id`)**:
   - Pass `--unique-chip-id <ECID>` (or `UNIXNU_UNIQUE_CHIP_ID`) locally when running `./unixnu build payload`; never commit to Git.

#### 2.4 High-Level Stage 1 Procedure (Execute Only When Ready to Flash)
1. Boot a root-capable recovery / Linux ramdisk (do **not** modify `sda` while Flyme has `sda22` mounted).
2. Back up live GPT of `/dev/block/sda` (`sgdisk --backup=sda-pre-split.gpt /dev/block/sda`).
3. Recreate `sda22` (`2330472:44676095`, type `A03A`, name `userdata`) and create `sda23` (`44676096:61453306`, type `8300`, name `linux`); verify with `sgdisk -p /dev/block/sda`.
4. Format `sda22` cleanly via stock recovery / `fastboot -w` (only `userdata` + `metadata`), boot Flyme once to re-initialize FBE keys, and restore user files/apps from the verified 5-volume `.tar.zst` backup.
5. Flash UniXNU images to their dedicated partitions only (never touching `_a` or `userdata`):
   ```bash
   fastboot flash linux userdata-root.img
   fastboot flash boot_b boot-adsp-v2.img
   fastboot flash recovery_b recovery_b-stage1-linux-avb.img
   fastboot --set-active=b && fastboot reboot
   ```
   - On the **very first boot** onto a freshly created `sda23 (linux)`, select menu entry **`Init iPadOS 27 Data (1st boot)`** (`data-reset=1`) once to initialize the persistent 16 GiB APFS Data store on `sda23`. On every subsequent boot, use the default entry **`m2381 iPadOS 27 (linux)`** (`data-persist=2`, `log=1`).
6. **Switching back to Flyme Android** (and reading persistent XNU UFS logs from Slot A root):
   ```bash
   fastboot --set-active=a && fastboot reboot
   # From rooted Android, pull the last 32 MiB of sda23 (linux) to parse full BootLog:
   # adb shell su -c "dd if=/dev/block/sda23 bs=4096 skip=$((16777211-8192)) count=8192" > ufs-log.img
   # python3 scripts/read-m2381-ufs-log.py ufs-log.img --all
   ```
7. **Complete Rollback to Pure Stock Flyme**:
   - Restore `sda` GPT (`sgdisk --load-backup=sda.gpt /dev/block/sda`), restore `recovery_b.img` (and `boot_b.img` if flashed), ensure Slot A is active, and restore `userdata`.

---

## 3. Generating the Real 24A446 `data-24A446.dbr` Seed Safely (Zero Public Leak)

Because `yysbhub/UniXNU-m2381` is a **public repository**, unencrypted Apple IPSW-derived bytes (`data.dbr` or decrypted DMGs) must **never** be committed to Git or uploaded as unencrypted public GitHub Actions artifacts.

### Method A — Encrypted macOS 26 CI Workflow (`.github/workflows/build-ios27-data-seed.yml`)
1. Create a strong random passphrase (≥ 24 chars) and save it as a GitHub Actions Repository Secret named **`UNIXNU_DATA_SEED_PASSPHRASE`**:
   ```bash
   gh secret set UNIXNU_DATA_SEED_PASSPHRASE -R yysbhub/UniXNU-m2381
   ```
   - The workflow **refuses to run** if `UNIXNU_DATA_SEED_PASSPHRASE` is missing or shorter than 16 characters.
2. Trigger `Build iPadOS 27 Encrypted Data Seed (24A446)` manually (`workflow_dispatch`, default runner `macos-26`, `data_gib = 16` or `32`).
   - Fetches 24A446 `OS` DMG directly from Apple CDN via `UniXNU` range requests, decrypts with `/usr/bin/aea`, mounts read-only, runs `scripts/make-data-seed.py --gib <N> --build 24A446 --skip-setup`, extracts the APFS volume UUID, encrypts `data-24A446.dbr` with `AES-256-CBC` (`PBKDF2`, 600,000 iterations), wipes plaintext immediately, and uploads ONLY `data-24A446.dbr.enc` + `data-seed-meta.json` (3-day retention).
3. Download and decrypt locally inside WSL2:
   ```bash
   gh run download <RUN_ID> -R yysbhub/UniXNU-m2381 -n m2381-data-seed-24A446-enc -D ~/work/m2381/inputs/seed-enc
   openssl enc -d -aes-256-cbc -pbkdf2 -iter 600000 \
     -in ~/work/m2381/inputs/seed-enc/data-24A446.dbr.enc \
     -out ~/work/m2381/inputs/data-24A446.dbr
   sha256sum ~/work/m2381/inputs/data-24A446.dbr   # compare against data-seed-meta.json plaintext_sha256
   ```
4. Rebuild the kernel once with `--data-ramdisk ~/work/m2381/inputs/data-24A446.dbr` so `runtime.py` binds `CONFIG_XNU_OWNER_DATA_VOLUME_UUID` to your seed's exact APFS volume UUID, then assemble `payload.img`.

### Method B — Local Mac or Private Repository (Alternative)
On any Mac running macOS 26 with `blacktop/tap/ipsw` installed:
```bash
# Inside a local clone of UniXNU:
# 1. Extract & decrypt 24A446 OS DMG via UniXNU ipsw.py
# 2. Mount read-only and run:
python3 scripts/make-data-seed.py /Volumes/OSMount data-24A446.dbr --gib 16 --build 24A446 --skip-setup
```
Copy `data-24A446.dbr` directly to WSL2 `~/work/m2381/inputs/data-24A446.dbr` without touching any cloud storage.
