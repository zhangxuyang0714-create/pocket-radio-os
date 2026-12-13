#!/usr/bin/env bash
# Pocket Radio OS — Safe Local ESP32-S3 Flash, Backup, Partition Check & Rollback Helper (RC2)
# Target: M5Stack Cardputer-ADV (ESP32-S3FN8, 8MB Flash, no PSRAM)
#
# Safety guarantees (RC1 P1-03 + RC2):
#   1. Refuses to auto-select when multiple serial ports exist (requires explicit -p/--port).
#   2. Verifies ESP32-S3 chip_id AND 8MB flash_id BEFORE user authorization or any write.
#   3. Automatically verifies firmware SHA-256 against SHA256SUMS.txt (aborts on mismatch).
#   4. Reads live device partition table (0x8000, 3072 B) and compares SHA-256 against target:
#      - When identical: App-only incremental flash at 0x10000 (Bootloader/Partition/NVS untouched).
#      - When mismatched: STOPS by default! NEVER auto-upgrades to 3-file full write.
#        Modifying bootloader (0x0) + partition table (0x8000) requires explicit --full-write
#        AND interactive user authorization ("yes").
#   5. Backs up full 8MB Flash by default with chmod 600, verifies exact 8,388,608-byte size,
#      generates <backup>.sha256 (chmod 600), and verifies sha256sum -c before flashing.
#   6. NEVER runs erase_flash.
#   7. Safe --sync-sd <mount> mode backs up user configs and NEVER overwrites existing
#      wifi.json, favorites.json, stations.json, presets.json, or recordings/ by default.
#      Optional --merge-stations performs a non-destructive JSON merge; --overwrite-stations
#      requires explicit interactive "yes" authorization after backup.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

PORT=""
BAUD="460800"
DO_BACKUP=1
FULL_WRITE=0
ROLLBACK_STAGE3=0
SYNC_SD_PATH=""
MERGE_STATIONS=0
OVERWRITE_STATIONS=0

usage() {
  cat <<'EOF'
Usage:
  ./tools/local_flash_and_backup.sh [options]

Options:
  -p, --port <dev>       Serial port (REQUIRED if >1 /dev/ttyACM* or /dev/ttyUSB* exist)
  -b, --baud <rate>      Baud rate (default: 460800)
  --no-backup            Skip default 8MB full flash backup (NOT recommended on first flash)
  --full-write           Explicitly authorize writing bootloader (0x0) + partition table (0x8000)
                         + app (0x10000). Without this flag, any partition table mismatch STOPS.
  --rollback-stage3      Flash preserved Stage 3 audited baseline (stage3_rollback/*.bin)
  --sync-sd <mount_dir>  Safely sync sd_payload/pocketradio to SD card (backs up user data;
                         NEVER overwrites existing wifi.json, favorites.json, stations.json,
                         presets.json, or recordings/ by default)
  --merge-stations       (With --sync-sd) Non-destructively merge missing default stations into
                         existing stations.json while preserving all user-defined stations
  --overwrite-stations   (With --sync-sd) Replace existing stations.json ONLY after backup AND
                         explicit interactive "yes" confirmation
  -h, --help             Show this help
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    -p|--port) PORT="$2"; shift 2 ;;
    -b|--baud) BAUD="$2"; shift 2 ;;
    --no-backup) DO_BACKUP=0; shift ;;
    --full-write) FULL_WRITE=1; shift ;;
    --rollback-stage3) ROLLBACK_STAGE3=1; shift ;;
    --sync-sd) SYNC_SD_PATH="$2"; shift 2 ;;
    --merge-stations) MERGE_STATIONS=1; shift ;;
    --overwrite-stations) OVERWRITE_STATIONS=1; shift ;;
    -h|--help) usage; exit 0 ;;
    *) echo "[ERROR] Unknown option: $1" >&2; usage; exit 1 ;;
  esac
done

if [[ "${MERGE_STATIONS}" -eq 1 && "${OVERWRITE_STATIONS}" -eq 1 ]]; then
  echo "[ERROR] --merge-stations and --overwrite-stations are mutually exclusive." >&2
  exit 1
fi

# Safe SD card sync mode (RC2: never overwrites existing stations.json by default)
if [[ -n "${SYNC_SD_PATH}" ]]; then
  if [[ ! -d "${SYNC_SD_PATH}" ]]; then
    echo "[ERROR] SD mount directory does not exist: ${SYNC_SD_PATH}" >&2
    exit 1
  fi
  SRC_SD="${REPO_ROOT}/sd_payload/pocketradio"
  DST_SD="${SYNC_SD_PATH%/}/pocketradio"
  TS="$(date +%Y%m%d_%H%M%S)"
  BACKUP_DIR="${REPO_ROOT}/sd_user_backup_${TS}"

  echo "[SD SYNC] Backing up existing user configuration & presets to ${BACKUP_DIR}..."
  umask 077
  mkdir -p "${BACKUP_DIR}"
  for rel in wifi.json radio/favorites.json radio/stations.json synth/presets.json; do
    if [[ -f "${DST_SD}/${rel}" ]]; then
      mkdir -p "${BACKUP_DIR}/$(dirname "${rel}")"
      cp -p "${DST_SD}/${rel}" "${BACKUP_DIR}/${rel}"
      chmod 600 "${BACKUP_DIR}/${rel}" 2>/dev/null || true
    fi
  done

  echo "[SD SYNC] Preparing directories in ${DST_SD} (preserving wifi.json, favorites.json, presets.json, recordings/)..."
  mkdir -p "${DST_SD}/radio" "${DST_SD}/synth" "${DST_SD}/recordings" "${DST_SD}/ambient"

  # Handle stations.json safely
  SRC_STATIONS="${SRC_SD}/radio/stations.json"
  DST_STATIONS="${DST_SD}/radio/stations.json"
  if [[ -f "${SRC_STATIONS}" ]]; then
    if [[ ! -f "${DST_STATIONS}" ]]; then
      cp -p "${SRC_STATIONS}" "${DST_STATIONS}"
      echo "  [COPY] Installed default radio/stations.json (no existing file)."
    elif [[ "${MERGE_STATIONS}" -eq 1 ]]; then
      python3 - "${SRC_STATIONS}" "${DST_STATIONS}" <<'PYEOF'
import json, sys, pathlib
src_p, dst_p = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
src = json.loads(src_p.read_text(encoding="utf-8"))
dst = json.loads(dst_p.read_text(encoding="utf-8"))
if not isinstance(dst, dict) or not isinstance(dst.get("stations"), list):
    raise SystemExit("[ERROR] Existing stations.json is not a valid object with 'stations' array; refusing merge.")
src_list = src.get("stations", []) if isinstance(src, dict) else []
existing_ids = {s.get("id") for s in dst["stations"] if isinstance(s, dict)}
existing_urls = {s.get("url") for s in dst["stations"] if isinstance(s, dict) and s.get("url")}
added = 0
for s in src_list:
    if not isinstance(s, dict):
        continue
    if s.get("id") in existing_ids or (s.get("url") and s.get("url") in existing_urls):
        continue
    dst["stations"].append(s)
    existing_ids.add(s.get("id"))
    if s.get("url"):
        existing_urls.add(s.get("url"))
    added += 1
tmp = dst_p.with_suffix(".json.tmp")
tmp.write_text(json.dumps(dst, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
tmp.replace(dst_p)
print(f"  [MERGE] Preserved all existing user stations; appended {added} new default station(s).")
PYEOF
    elif [[ "${OVERWRITE_STATIONS}" -eq 1 ]]; then
      echo "  [WARN] Existing ${DST_STATIONS} was backed up to ${BACKUP_DIR}/radio/stations.json."
      read -r -p "Type 'yes' to authorize overwriting existing stations.json: " ans
      if [[ "${ans}" == "yes" ]]; then
        cp -p "${SRC_STATIONS}" "${DST_STATIONS}"
        echo "  [OVERWRITE] Replaced radio/stations.json per explicit user authorization."
      else
        echo "  [KEEP] Existing radio/stations.json preserved untouched."
      fi
    else
      echo "  [KEEP] Existing radio/stations.json preserved untouched (pass --merge-stations to merge new defaults, or --overwrite-stations to replace with confirmation)."
    fi
  fi

  for preserve_rel in radio/favorites.json synth/presets.json; do
    if [[ -f "${SRC_SD}/${preserve_rel}" && ! -f "${DST_SD}/${preserve_rel}" ]]; then
      cp -p "${SRC_SD}/${preserve_rel}" "${DST_SD}/${preserve_rel}"
      echo "  [COPY] Installed default ${preserve_rel} (no existing file)."
    fi
  done
  echo "[SD SYNC] Done. Backup saved in ${BACKUP_DIR} (keep wifi.json private!)."
  exit 0
fi

# 1. Strict serial port discovery (refuse ambiguous multi-port auto-select)
if [[ -z "${PORT}" ]]; then
  mapfile -t FOUND_PORTS < <(ls -1 /dev/ttyACM* /dev/ttyUSB* 2>/dev/null || true)
  if [[ "${#FOUND_PORTS[@]}" -eq 0 ]]; then
    echo "[ERROR] No /dev/ttyACM* or /dev/ttyUSB* detected. Connect Cardputer-ADV and pass -p <port>." >&2
    exit 1
  elif [[ "${#FOUND_PORTS[@]}" -gt 1 ]]; then
    echo "[ERROR] Multiple serial ports detected:" >&2
    printf '  - %s\n' "${FOUND_PORTS[@]}" >&2
    echo "Refusing to guess. Re-run with explicit: -p /dev/ttyACM0" >&2
    exit 1
  else
    PORT="${FOUND_PORTS[0]}"
  fi
fi

if [[ ! -e "${PORT}" ]]; then
  echo "[ERROR] Specified serial port does not exist: ${PORT}" >&2
  exit 1
fi

# Resolve esptool command
if command -v esptool.py >/dev/null 2>&1; then
  ESPTOOL=(esptool.py)
elif command -v esptool >/dev/null 2>&1; then
  ESPTOOL=(esptool)
elif python3 -m esptool version >/dev/null 2>&1; then
  ESPTOOL=(python3 -m esptool)
else
  echo "[ERROR] esptool not found. Activate ESP-IDF or install esptool." >&2
  exit 1
fi

if [[ "${ROLLBACK_STAGE3}" -eq 1 ]]; then
  BOOT_REL="stage3_rollback/bootloader.bin"
  PART_REL="stage3_rollback/partition-table.bin"
  APP_REL="stage3_rollback/pocket-radio-os.bin"
  TARGET_LABEL="Stage 3 Audited Baseline (Rollback)"
else
  BOOT_REL="build/bootloader/bootloader.bin"
  PART_REL="build/partition_table/partition-table.bin"
  APP_REL="build/pocket-radio-os.bin"
  TARGET_LABEL="Stage 6 RC2 Firmware (0.6.0-rc2)"
fi

BOOT_BIN="${REPO_ROOT}/${BOOT_REL}"
PART_BIN="${REPO_ROOT}/${PART_REL}"
APP_BIN="${REPO_ROOT}/${APP_REL}"

for f in "${BOOT_BIN}" "${PART_BIN}" "${APP_BIN}"; do
  if [[ ! -f "${f}" ]]; then
    echo "[ERROR] Missing required binary: ${f}" >&2
    exit 1
  fi
done

# 2. Mandatory automated SHA-256 verification against SHA256SUMS.txt
SHA_FILE="${REPO_ROOT}/SHA256SUMS.txt"
if [[ ! -f "${SHA_FILE}" ]]; then
  echo "[ERROR] Missing ${SHA_FILE}; refusing to flash unverified binaries." >&2
  exit 1
fi
echo "[1/5] Verifying target firmware SHA-256 against SHA256SUMS.txt..."
(
  cd "${REPO_ROOT}"
  for rel in "${BOOT_REL}" "${PART_REL}" "${APP_REL}"; do
    expected="$(awk -v f="${rel}" '$2 == f {print $1}' "${SHA_FILE}")"
    if [[ -z "${expected}" ]]; then
      echo "[ERROR] No SHA-256 entry for ${rel} in SHA256SUMS.txt" >&2
      exit 1
    fi
    actual="$(sha256sum "${rel}" | awk '{print $1}')"
    if [[ "${expected}" != "${actual}" ]]; then
      echo "[ERROR] SHA-256 MISMATCH for ${rel}!" >&2
      echo "  expected: ${expected}" >&2
      echo "  actual  : ${actual}" >&2
      exit 1
    fi
    echo "  [OK] ${rel}: ${actual}"
  done
)

# 3. Non-destructive ESP32-S3 chip & 8MB Flash capacity verification BEFORE authorization
echo ""
echo "[2/5] Identifying ESP32-S3 chip and Flash capacity on ${PORT}..."
FLASH_ID_OUT="$("${ESPTOOL[@]}" --chip esp32s3 -p "${PORT}" flash_id 2>&1)"
echo "${FLASH_ID_OUT}"
if ! grep -qi "ESP32-S3" <<<"${FLASH_ID_OUT}"; then
  echo "[ERROR] Connected chip is NOT ESP32-S3. Aborting." >&2
  exit 1
fi
if ! grep -qi "Detected flash size: 8MB" <<<"${FLASH_ID_OUT}"; then
  echo "[ERROR] Detected Flash size is NOT 8MB (expected ESP32-S3FN8 8MB). Aborting." >&2
  exit 1
fi

# 4. Read live device partition table (0x8000, 3072 B) to check compatibility
# RC2 rule: STOP on mismatch by default; NEVER auto-upgrade to FULL_3BIN without explicit --full-write!
echo ""
echo "[3/5] Checking device partition table compatibility at 0x8000..."
TMP_PART="$(mktemp /tmp/pr_live_part_XXXXXX.bin)"
trap 'rm -f "${TMP_PART}"' EXIT
"${ESPTOOL[@]}" --chip esp32s3 -p "${PORT}" -b "${BAUD}" read_flash 0x8000 0xc00 "${TMP_PART}" >/dev/null
LIVE_PART_SHA="$(sha256sum "${TMP_PART}" | awk '{print $1}')"
TARGET_PART_SHA="$(sha256sum "${PART_BIN}" | awk '{print $1}')"

if [[ "${LIVE_PART_SHA}" == "${TARGET_PART_SHA}" && "${FULL_WRITE}" -eq 0 ]]; then
  PART_MODE="APP_ONLY"
  echo "  [OK] Live partition table matches target (${LIVE_PART_SHA})."
  echo "  -> Will perform safer App-only incremental flash at 0x10000 (Bootloader/Partition/NVS untouched)."
elif [[ "${LIVE_PART_SHA}" != "${TARGET_PART_SHA}" && "${FULL_WRITE}" -eq 0 ]]; then
  echo "  [STOP] Live partition table (${LIVE_PART_SHA}) DOES NOT MATCH target (${TARGET_PART_SHA})!" >&2
  echo "  Refusing to auto-upgrade to full 3-file write (0x0 + 0x8000 + 0x10000)." >&2
  echo "  Inspect the current device layout first. If you explicitly intend to overwrite Bootloader" >&2
  echo "  and Partition Table, re-run with --full-write (default 8MB backup will run first)." >&2
  exit 1
else
  PART_MODE="FULL_3BIN"
  echo "  [WARN] --full-write explicitly requested."
  echo "  Live partition SHA  : ${LIVE_PART_SHA}"
  echo "  Target partition SHA: ${TARGET_PART_SHA}"
  echo "  -> Will write bootloader (0x0) + partition table (0x8000) + app (0x10000) ONLY after backup & 'yes' authorization."
fi

# 5. Default full 8MB Flash backup with exact size & SHA-256 verification + chmod 600
echo ""
if [[ "${DO_BACKUP}" -eq 1 ]]; then
  TS="$(date +%Y%m%d_%H%M%S)"
  BACKUP_FILE="${REPO_ROOT}/flash_backup_${TS}.bin"
  BACKUP_SHA_FILE="${BACKUP_FILE}.sha256"
  echo "[4/5] Backing up full 8MB Flash to ${BACKUP_FILE} (recommended default; may take ~2-3 min)..."
  umask 077
  "${ESPTOOL[@]}" --chip esp32s3 -p "${PORT}" -b "${BAUD}" read_flash 0x0 0x800000 "${BACKUP_FILE}"
  chmod 600 "${BACKUP_FILE}"
  ACTUAL_BACKUP_SIZE="$(stat -c '%s' "${BACKUP_FILE}")"
  if [[ "${ACTUAL_BACKUP_SIZE}" -ne 8388608 ]]; then
    echo "[ERROR] Flash backup size mismatch: got ${ACTUAL_BACKUP_SIZE} B, expected 8388608 B (8 MiB). Aborting flash." >&2
    exit 1
  fi
  (
    cd "${REPO_ROOT}"
    sha256sum "$(basename "${BACKUP_FILE}")" > "${BACKUP_SHA_FILE}"
    chmod 600 "${BACKUP_SHA_FILE}"
    sha256sum -c "${BACKUP_SHA_FILE}"
  )
  echo "  [OK] Verified 8,388,608 B backup & SHA-256 recorded in ${BACKUP_SHA_FILE}."
  echo "  [PRIVACY] Permissions set to 600. Backup contains NVS Wi-Fi credentials — NEVER share or commit it!"
else
  echo "[4/5] Skipping 8MB Flash backup (--no-backup passed)."
fi

# 6. Mandatory explicit user authorization AFTER target verification & backup (NO erase_flash)
echo ""
echo "================================================================"
echo "READY TO FLASH (NO erase_flash will be executed)"
echo "  Target   : ${TARGET_LABEL}"
echo "  Port     : ${PORT} @ ${BAUD} baud"
echo "  Mode     : ${PART_MODE}"
if [[ "${PART_MODE}" == "FULL_3BIN" ]]; then
  echo "  WARNING  : Bootloader (0x0) and Partition Table (0x8000) WILL BE MODIFIED!"
fi
echo "================================================================"
read -r -p "Type 'yes' to authorize writing Flash on ${PORT}: " ans
if [[ "${ans}" != "yes" ]]; then
  echo "Aborted by user (Flash untouched)."
  exit 0
fi

echo ""
echo "[5/5] Writing Flash..."
if [[ "${PART_MODE}" == "APP_ONLY" ]]; then
  "${ESPTOOL[@]}" --chip esp32s3 -p "${PORT}" -b "${BAUD}" \
    --before default_reset --after hard_reset \
    write_flash --flash_mode dio --flash_size 8MB --flash_freq 80m \
    0x10000 "${APP_BIN}"
else
  "${ESPTOOL[@]}" --chip esp32s3 -p "${PORT}" -b "${BAUD}" \
    --before default_reset --after hard_reset \
    write_flash --flash_mode dio --flash_size 8MB --flash_freq 80m \
    0x0 "${BOOT_BIN}" \
    0x8000 "${PART_BIN}" \
    0x10000 "${APP_BIN}"
fi

echo ""
echo "[DONE] Flash succeeded. Next step:"
echo "  python3 tools/local_hw_verify.py --port ${PORT}"
