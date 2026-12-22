#!/usr/bin/env bash
# One-command demo: build everything in the dev container, run the unit tests, then fly one fault
# scenario (default S01, ADCS sign flip) on plain F' and on WARDEN with the same seed, show the
# ground view of both, and verify the guard's audit log against the ground's authenticated anchor.
#
#   tools/demo.sh [scenario-id] [seed]        e.g. tools/demo.sh S09_payload_fire 2
#
# Needs Docker. First run builds the image (tools/docker/Dockerfile) and F' (takes several minutes).
set -euo pipefail
cd "$(dirname "$0")/.."
SCEN=${1:-S01_sign_flip}
SEED=${2:-1}
NAME=${WARDEN_CONTAINER:-wdev}
IMAGE=${WARDEN_IMAGE:-warden-dev:2}

if ! docker image inspect "$IMAGE" >/dev/null 2>&1; then
  echo "== building dev image $IMAGE"
  docker build -t "$IMAGE" tools/docker
fi
if ! docker ps --format '{{.Names}}' | grep -qx "$NAME"; then
  docker rm -f "$NAME" >/dev/null 2>&1 || true
  echo "== starting container $NAME"
  bash tools/dock.sh --start
fi

bash tools/dock.sh "set -e
  if [ ! -x fprime-app/build-artifacts/Linux/WardenCore/bin/WardenCore ]; then
    echo '== building F prime deployments'
    (cd fprime-app && . /opt/venv/bin/activate && fprime-util generate -f >/dev/null && fprime-util build >/dev/null)
    (cd fprime-app && . /opt/venv/bin/activate && fprime-util generate -f WardenPayload >/dev/null 2>&1 || true)
  fi
  echo '== building trusted components (warnings are errors)'
  cmake -S . -B build -G Ninja >/dev/null && cmake --build build | tail -1
  echo '== unit tests'
  ctest --test-dir build --output-on-failure | tail -3
  echo '== provisioning (test keys, signed policy, golden state, signed manifest)'
  python3 tools/provision.py
  S=\$(ls scenarios/fault/${SCEN}.yaml scenarios/heldout/${SCEN}.yaml 2>/dev/null | head -1)
  echo \"== flying \$S on plain F' and on WARDEN (seed ${SEED})\"
  rm -rf results/demo/runs/${SCEN}
  python3 tools/campaign.py run --scenarios \$S --modes plain warden --seeds ${SEED} --out results/demo --jobs 2 >/dev/null
  python3 tools/ground_view.py results/demo/runs/${SCEN}/plain_s${SEED} results/demo/runs/${SCEN}/warden_s${SEED} \
     --png results/demo/${SCEN}.png --events 25
  W=results/demo/runs/${SCEN}/warden_s${SEED}
  A=\$(python3 -c \"import json;print(json.load(open('\$W/summary.json'))['ground']['audit_anchor'] or '')\")
  echo \"== audit log verification (ground anchor \$A)\"
  python3 tools/audit_verify.py \$W/audit.log --head \$W/audit.head \${A:+--anchor \$A}
"
mkdir -p results/demo
docker cp "$NAME:/work/results/demo/${SCEN}.png" "results/demo/${SCEN}.png" >/dev/null 2>&1 && \
  echo "plot copied to results/demo/${SCEN}.png"
