#!/usr/bin/env bash
# Commit pending changes, merge into main (if on a feature branch), tag
# vX.Y.Z-geekmagico, build release binaries, publish the OTA manifest/branch,
# and push main + tag to origin.
#
# Usage:
#   ./scripts/release.sh <version> [message]
#   make release VERSION=1.5.2 [MSG="Release summary"] [SKIP_CHECK=1]

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "${ROOT}"

RAW_VERSION="${1:-}"
MSG="${2:-}"
REMOTE="${REMOTE:-origin}"
MAIN_BRANCH="${MAIN_BRANCH:-main}"
SKIP_CHECK="${SKIP_CHECK:-0}"

if [[ -z "${RAW_VERSION}" ]]; then
  echo "Usage: make release VERSION=1.5.2 [MSG=\"Release summary\"]" >&2
  exit 1
fi

# Normalize "1.5.2", "v1.5.2", or "v1.5.2-geekmagico" -> "v1.5.2-geekmagico".
CLEAN_VER="${RAW_VERSION#v}"
CLEAN_VER="${CLEAN_VER%-geekmagico}"
if ! [[ "${CLEAN_VER}" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
  echo "error: VERSION must look like X.Y.Z (got '${RAW_VERSION}')" >&2
  exit 1
fi
TAG="v${CLEAN_VER}-geekmagico"

if git rev-parse -q --verify "refs/tags/${TAG}" >/dev/null 2>&1; then
  echo "error: tag '${TAG}' already exists locally" >&2
  exit 1
fi
if git ls-remote --tags "${REMOTE}" "refs/tags/${TAG}" | grep -q .; then
  echo "error: tag '${TAG}' already exists on '${REMOTE}'" >&2
  exit 1
fi

if [[ "${SKIP_CHECK}" != "1" ]]; then
  echo "==> Running clang-tidy check..."
  pio check --fail-on-defect high
fi

CURRENT_BRANCH="$(git symbolic-ref --short HEAD)"
COMMIT_MSG="${MSG:-release: ${TAG}}"

# 1. Commit any staged/unstaged/untracked changes on the current branch.
if [[ -n "$(git status --porcelain)" ]]; then
  echo "==> Committing working tree changes on '${CURRENT_BRANCH}'..."
  git add -A
  git commit -m "${COMMIT_MSG}"
fi

# 2. If on a feature branch, merge into main.
if [[ "${CURRENT_BRANCH}" != "${MAIN_BRANCH}" ]]; then
  echo "==> Merging '${CURRENT_BRANCH}' into '${MAIN_BRANCH}'..."
  git checkout "${MAIN_BRANCH}"
  git merge --no-ff "${CURRENT_BRANCH}" -m "Merge branch '${CURRENT_BRANCH}' into ${MAIN_BRANCH}"
fi

# 3. Tag BEFORE building so PROJECT_VER_STR has no -dev suffix.
echo "==> Tagging ${TAG}..."
git tag -a "${TAG}" -m "${COMMIT_MSG}"

# 4. Build release binaries & checksums into build/ and publish the OTA branch.
echo "==> Building binaries and publishing OTA manifest..."
OTA_NOTE_ARGS=()
if [[ -n "${MSG}" ]]; then
  OTA_NOTE_ARGS=(--notes "${MSG}")
fi
./scripts/publish-ota.sh --push "${OTA_NOTE_ARGS[@]}"

if [[ -f ".pio/build/esp12e/firmware.elf" ]]; then
  cp ".pio/build/esp12e/firmware.elf" "build/firmware.elf"
fi
(cd build && (md5 -r firmware.bin littlefs.bin 2>/dev/null || md5sum firmware.bin littlefs.bin) > md5sum.txt)
(cd build && (shasum -a 256 firmware.bin littlefs.bin 2>/dev/null || sha256sum firmware.bin littlefs.bin) > sha256sum.txt)

# 5. Push main and tag.
echo "==> Pushing '${MAIN_BRANCH}' and '${TAG}' to '${REMOTE}'..."
git push "${REMOTE}" "${MAIN_BRANCH}"
git push "${REMOTE}" "${TAG}"

echo "==> Release ${TAG} complete!"
