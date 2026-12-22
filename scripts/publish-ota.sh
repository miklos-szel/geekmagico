#!/usr/bin/env bash
# Publish firmware.bin, littlefs.bin, and manifest.json to a single-commit
# orphan branch (default: "ota") without touching the working tree or index.
#
# Usage:
#   ./scripts/publish-ota.sh [options]
#
# Options:
#   --no-build         Skip pio run / buildfs; use existing binaries in build/ or .pio/build/esp12e/
#   --push             Force-push the updated OTA branch to the git remote
#   --requires-fs      Force requires_fs=true in manifest.json
#   --no-requires-fs   Force requires_fs=false in manifest.json
#   --notes TEXT       Short release notes included in manifest.json
#   --branch NAME      Orphan branch name (default: ota)
#   --remote NAME      Git remote name (default: origin)
#   --repo OWNER/REPO  Override GitHub owner/repo (default: derived from remote URL)
#   --allow-oversize   Allow firmware.bin larger than the 540,672-byte stock OTA ceiling
#   -h, --help         Show this help

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "${ROOT}"

BUILD=1
PUSH=0
REQUIRES_FS=""
NOTES=""
BRANCH="ota"
REMOTE="origin"
REPO=""
ALLOW_OVERSIZE=0

while [[ $# -gt 0 ]]; do
  case "$1" in
    --no-build) BUILD=0; shift ;;
    --push) PUSH=1; shift ;;
    --requires-fs) REQUIRES_FS="true"; shift ;;
    --no-requires-fs) REQUIRES_FS="false"; shift ;;
    --notes) NOTES="${2:-}"; shift 2 ;;
    --branch) BRANCH="${2:-}"; shift 2 ;;
    --remote) REMOTE="${2:-}"; shift 2 ;;
    --repo) REPO="${2:-}"; shift 2 ;;
    --allow-oversize) ALLOW_OVERSIZE=1; shift ;;
    -h|--help)
      sed -n '2,18p' "$0" | sed 's/^# \{0,1\}//'
      exit 0
      ;;
    *)
      echo "Unknown option: $1" >&2
      exit 1
      ;;
  esac
done

PIO_DIR=".pio/build/esp12e"
BUILD_DIR="build"

if [[ "${BUILD}" -eq 1 ]]; then
  PIO_BIN="$(command -v pio || true)"
  if [[ -z "${PIO_BIN}" ]]; then
    echo "error: PlatformIO (pio) not found in PATH; install it or pass --no-build" >&2
    exit 1
  fi
  echo "Building firmware.bin and littlefs.bin..."
  "${PIO_BIN}" run
  # Package a copy of data/ without config.json: that file is local, holds real
  # credentials, and everything built here is published.
  STAGE="$(mktemp -d)"
  trap 'rm -rf "${STAGE}"' EXIT
  cp -R data/. "${STAGE}/"
  rm -f "${STAGE}/config.json"
  # Browsers cache assets by this version, see registerGenericStaticFallback().
  ASSET_VERSION="$(git describe --tags --match 'v*-geekmagico' --dirty=-dev --always)"
  sed -i.bak "s/?v=dev\"/?v=${ASSET_VERSION}\"/g" "${STAGE}"/web/*.html
  rm -f "${STAGE}"/web/*.bak
  PLATFORMIO_DATA_DIR="${STAGE}" "${PIO_BIN}" run --target buildfs
  mkdir -p "${BUILD_DIR}"
  cp "${PIO_DIR}/firmware.bin" "${BUILD_DIR}/firmware.bin"
  cp "${PIO_DIR}/littlefs.bin" "${BUILD_DIR}/littlefs.bin"
fi

FW_BIN=""
FS_BIN=""
for candidate in "${BUILD_DIR}/firmware.bin" "${PIO_DIR}/firmware.bin"; do
  if [[ -f "${candidate}" ]]; then FW_BIN="${candidate}"; break; fi
done
for candidate in "${BUILD_DIR}/littlefs.bin" "${PIO_DIR}/littlefs.bin"; do
  if [[ -f "${candidate}" ]]; then FS_BIN="${candidate}"; break; fi
done

if [[ -z "${FW_BIN}" || -z "${FS_BIN}" ]]; then
  echo "error: firmware.bin or littlefs.bin not found (run without --no-build first)" >&2
  exit 1
fi

# Last line of defence, also for --no-build: never publish an image that carries
# real credentials. config.json.example ships on purpose, so its placeholder
# values are the only ones allowed.
python3 - "${FS_BIN}" data/config.json data/config.json.example <<'PY'
import json
import os
import re
import sys

image_path, local_path, sample_path = sys.argv[1:4]
image = open(image_path, "rb").read()
sample = open(sample_path, "rb").read()
KEYS = ("wifi_ssid", "wifi_password", "api_key", "forecast_key")


def values(blob, key):
    return {v for v in re.findall(rb'"%s"\s*:\s*"([^"]*)"' % key.encode(), blob) if v}


found = [f"a real {key}" for key in KEYS if values(image, key) - values(sample, key)]

if os.path.exists(local_path):
    local = open(local_path, "rb").read()
    for key in KEYS:
        if any(value in image for value in values(local, key) - values(sample, key)):
            found.append(f"the {key} from {local_path}")

if found:
    sys.exit(f"error: {image_path} contains {', '.join(found)}; refusing to publish")
PY

# Enforce the stock-migration OTA size ceiling documented in CLAUDE.md.
FW_SIZE="$(wc -c < "${FW_BIN}" | tr -d ' ')"
if [[ "${FW_SIZE}" -gt 540672 && "${ALLOW_OVERSIZE}" -eq 0 ]]; then
  echo "error: ${FW_BIN} is ${FW_SIZE} bytes (> 540,672 stock OTA ceiling). Pass --allow-oversize to override." >&2
  exit 1
elif [[ "${FW_SIZE}" -gt 524288 ]]; then
  echo "warning: ${FW_BIN} is ${FW_SIZE} bytes (> 524,288 working 512KB target)" >&2
fi

VERSION="$(git describe --tags --match 'v*-geekmagico' --dirty=-dev --broken=-dev --abbrev=2 2>/dev/null || echo "0.0.0-$(git rev-parse --short=7 HEAD)")"

if [[ -z "${REPO}" ]]; then
  REMOTE_URL="$(git remote get-url "${REMOTE}" 2>/dev/null || true)"
  REPO="$(python3 -c '
import re, sys
url = sys.argv[1].strip()
m = re.search(r"github\.com[:/]([^/]+/[^/.]+?)(?:\.git)?$", url)
print(m.group(1) if m else "miklos-szel/geekmagico")
' "${REMOTE_URL}")"
fi

# Mechanically determine requires_fs from `git diff <prev-tag>..<ref> -- data/` (see CLAUDE.md).
if [[ -z "${REQUIRES_FS}" ]]; then
  TAGS=()
  while IFS= read -r line; do
    [[ -n "${line}" ]] && TAGS+=("${line}")
  done < <(git tag --list 'v*-geekmagico' --sort=-v:refname)
  if [[ "${#TAGS[@]}" -ge 2 ]]; then
    if git describe --exact-match --tags --match 'v*-geekmagico' HEAD >/dev/null 2>&1; then
      PREV_TAG="${TAGS[1]}"
    else
      PREV_TAG="${TAGS[0]}"
    fi
    if git diff --quiet "${PREV_TAG}" -- data/; then
      REQUIRES_FS="false"
    else
      REQUIRES_FS="true"
    fi
  else
    REQUIRES_FS="true"
  fi
fi

if [[ -z "${NOTES}" ]]; then
  NOTES="$(git log -1 --pretty=%s)"
fi

RELEASE_URL="https://github.com/${REPO}/releases/latest"
if git rev-parse -q --verify "refs/tags/${VERSION}" >/dev/null 2>&1; then
  RELEASE_URL="https://github.com/${REPO}/releases/tag/${VERSION}"
fi

TMP_MANIFEST="$(mktemp)"
trap 'rm -rf "${TMP_MANIFEST}" "${STAGE:-}"' EXIT

python3 - "${FW_BIN}" "${FS_BIN}" "${VERSION}" "${REPO}" "${BRANCH}" "${REQUIRES_FS}" "${RELEASE_URL}" "${NOTES}" "${TMP_MANIFEST}" <<'PY'
import datetime
import hashlib
import json
import os
import sys

fw_path, fs_path, version, repo, branch, req_fs, release_url, notes, out_path = sys.argv[1:10]

def file_info(path, filename):
    with open(path, "rb") as f:
        data = f.read()
    return {
        "url": f"https://raw.githubusercontent.com/{repo}/{branch}/{filename}",
        "size": len(data),
        "md5": hashlib.md5(data).hexdigest(),
    }

manifest = {
    "version": version,
    "published_at": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
    "release_url": release_url,
    "requires_fs": req_fs == "true",
    "notes": notes,
    "firmware": file_info(fw_path, "firmware.bin"),
    "littlefs": file_info(fs_path, "littlefs.bin"),
}

with open(out_path, "w", encoding="utf-8") as f:
    json.dump(manifest, f, indent=2)
    f.write("\n")
PY

# Create a single-commit orphan branch using git plumbing (never touches working tree).
FW_BLOB="$(git hash-object -w "${FW_BIN}")"
FS_BLOB="$(git hash-object -w "${FS_BIN}")"
MANIFEST_BLOB="$(git hash-object -w "${TMP_MANIFEST}")"

TREE_HASH="$(printf '100644 blob %s\tfirmware.bin\n100644 blob %s\tlittlefs.bin\n100644 blob %s\tmanifest.json\n' \
  "${FW_BLOB}" "${FS_BLOB}" "${MANIFEST_BLOB}" | git mktree)"

COMMIT_HASH="$(git commit-tree "${TREE_HASH}" -m "ota: publish ${VERSION}")"
git update-ref "refs/heads/${BRANCH}" "${COMMIT_HASH}"

echo "Updated local orphan branch '${BRANCH}' (${COMMIT_HASH:0:7}):"
cat "${TMP_MANIFEST}"

if [[ "${PUSH}" -eq 1 ]]; then
  echo "Force-pushing '${BRANCH}' to '${REMOTE}'..."
  git push --force "${REMOTE}" "refs/heads/${BRANCH}:refs/heads/${BRANCH}"
  echo "Published! Manifest URL:"
  echo "  https://raw.githubusercontent.com/${REPO}/${BRANCH}/manifest.json"
else
  echo "Local branch '${BRANCH}' is ready. Push it with:"
  echo "  git push --force ${REMOTE} ${BRANCH}"
  echo "Manifest URL once pushed:"
  echo "  https://raw.githubusercontent.com/${REPO}/${BRANCH}/manifest.json"
fi
