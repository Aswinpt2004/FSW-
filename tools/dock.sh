#!/usr/bin/env bash
# Run a command inside the WARDEN dev container after syncing sources into its work volume.
# Usage: tools/dock.sh '<command>'      (runs in /work, the synced copy of the repo)
# Start the container once with: tools/dock.sh --start
set -euo pipefail
NAME=${WARDEN_CONTAINER:-wdev}
IMAGE=${WARDEN_IMAGE:-warden-dev:2}
if [[ "${1:-}" == "--start" ]]; then
  REPO=$(cd "$(dirname "$0")/.." && pwd -W 2>/dev/null || pwd)
  MSYS_NO_PATHCONV=1 docker run -d --name "$NAME" --privileged --cgroupns=private \
    -v "$REPO:/src:ro" -v warden-work:/work "$IMAGE" sleep infinity
  exit 0
fi
MSYS_NO_PATHCONV=1 docker exec "$NAME" bash -c \
  "rsync -a --delete --exclude 'build*/' --exclude '.git/' --exclude 'results/runs/' --exclude 'fprime-app/build-*' \
     --exclude '__pycache__/' --filter 'P build*/' --filter 'P fprime-app/build-*' --filter 'P results/runs/' /src/ /work/ && cd /work && $*"
