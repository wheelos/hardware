#!/usr/bin/env bash
# End-to-end Jetson Orin native zero-copy + dynamic stream control test:
#   - True 0-copy cross-process NVMM DMA-BUF FD IPC (AF_UNIX SCM_RIGHTS +
#     NvBufSurfaceImport + CUDA texture kernel directly on BL CUarray)
#   - Dynamic streaming control via Cyber Service RPC ONLY:
#       1) Sticky enable/disable
#       2) lease_ttl_ms auto-stop

set -euo pipefail

BIN="${DMABUF_TEST_BIN:-}"
DEVICES="${DEVICES:-/dev/video0,/dev/video1,/dev/video2,/dev/video3}"
BASE_PORT="${BASE_PORT:-5620}"
SOCKET_PREFIX="${SOCKET_PREFIX:-/tmp/camera_gst_dmabuf}"
DURATION_SEC="${DURATION_SEC:-16}"
RESULT_DIR="${RESULT_DIR:-/tmp/camera_gst_dmabuf_integration}"

export CYBER_DOMAIN_ID="${CYBER_DOMAIN_ID:-98}"
export CYBER_IP="${CYBER_IP:-127.0.0.1}"
export GLOG_logtostderr="${GLOG_logtostderr:-1}"
if [[ -z "${WHEELOS_RUNTIME_ROOT:-}" && -d "$(dirname "$0")/../../../core/cyber/conf" ]]; then
  WHEELOS_RUNTIME_ROOT="$(cd "$(dirname "$0")/../../../core/cyber" && pwd)"
  export WHEELOS_RUNTIME_ROOT
fi

if [[ -z "${BIN}" ]]; then
  echo "Usage: DMABUF_TEST_BIN=... $0" >&2
  exit 2
fi

mkdir -p "${RESULT_DIR}"
rm -f "${SOCKET_PREFIX}"_cam*.sock

PROD_LOG="${RESULT_DIR}/producer.log"
CONS_LOG="${RESULT_DIR}/consumer.log"
CTRL_LOG="${RESULT_DIR}/control.log"
CPU_LOG="${RESULT_DIR}/cpu.csv"

IFS=',' read -r -a DEV_LIST <<< "${DEVICES}"
NUM_CAMS="${#DEV_LIST[@]}"

PIDS=()
cleanup() {
  for pid in "${PIDS[@]:-}"; do
    kill "${pid}" >/dev/null 2>&1 || true
  done
  wait >/dev/null 2>&1 || true
  rm -f "${SOCKET_PREFIX}"_cam*.sock
}
trap cleanup EXIT

# 1. Producer starts with streams OFF (auto_start=false)
"${BIN}" --mode producer --devices "${DEVICES}" --base_port "${BASE_PORT}" \
  --socket_prefix "${SOCKET_PREFIX}" --duration_sec "${DURATION_SEC}" \
  > "${PROD_LOG}" 2>&1 &
PROD_PID=$!
PIDS+=("${PROD_PID}")

# 2. Separate-process true 0-copy consumer
"${BIN}" --mode consumer --num_cameras "${NUM_CAMS}" \
  --socket_prefix "${SOCKET_PREFIX}" --duration_sec "$((DURATION_SEC - 1))" \
  > "${CONS_LOG}" 2>&1 &
CONS_PID=$!
PIDS+=("${CONS_PID}")

# 3. Sample producer/consumer CPU
: > "${CPU_LOG}"
(
  for _ in $(seq 1 "${DURATION_SEC}"); do
    [ -d "/proc/${PROD_PID}" ] || break
    p_cpu="$(ps -p "${PROD_PID}" -o %cpu= 2>/dev/null | awk '{print $1}' || echo 0)"
    c_cpu="$(ps -p "${CONS_PID}" -o %cpu= 2>/dev/null | awk '{print $1}' || echo 0)"
    printf '%s,%s\n' "${p_cpu}" "${c_cpu}" >> "${CPU_LOG}"
    sleep 1
  done
) &
PIDS+=($!)

# 4. Run dynamic streaming control test (Service RPC sticky + Lease TTL)
CTRL_RC=0
"${BIN}" --mode control_test --num_cameras "${NUM_CAMS}" \
  --base_port "${BASE_PORT}" > "${CTRL_LOG}" 2>&1 || CTRL_RC=$?

CONS_RC=0
wait "${CONS_PID}" || CONS_RC=$?
PROD_RC=0
wait "${PROD_PID}" || PROD_RC=$?

echo "=== PRODUCER ==="
grep -E '^\[DMABUF_PROD' "${PROD_LOG}" || true
echo "=== CONSUMER ==="
grep -E '^\[DMABUF_CONS' "${CONS_LOG}" || true
echo "=== CONTROL ==="
grep -E '^\[CTRL_' "${CTRL_LOG}" || true
awk -F, '{p+=$1;c+=$2;n++} END {printf("[CPU] producer_avg_cpu=%.1f%% consumer_avg_cpu=%.1f%%\n", n?p/n:0, n?c/n:0)}' "${CPU_LOG}"

if [[ "${CTRL_RC}" -ne 0 || "${CONS_RC}" -ne 0 || "${PROD_RC}" -ne 0 ]]; then
  echo "DMABUF ZERO-COPY INTEGRATION TEST FAILED (ctrl_rc=${CTRL_RC} cons_rc=${CONS_RC} prod_rc=${PROD_RC})" >&2
  exit 1
fi

python3 - "${PROD_LOG}" "${CONS_LOG}" "${CTRL_LOG}" "${NUM_CAMS}" <<'PY'
import re, sys
prod_t = open(sys.argv[1], encoding="utf-8").read()
cons_t = open(sys.argv[2], encoding="utf-8").read()
ctrl_t = open(sys.argv[3], encoding="utf-8").read()
num_cams = int(sys.argv[4])
kv = lambda l: dict(re.findall(r"(\w+)=([^\s]+)", l))

errors = []
cs = [kv(l) for l in ctrl_t.splitlines() if l.startswith("[CTRL_SUMMARY]")]
if not cs or cs[-1].get("all_ok") != "1":
    errors.append(f"control summary not ok: {cs}")

ps = [kv(l) for l in prod_t.splitlines() if l.startswith("[DMABUF_PROD_SUMMARY]")]
if not ps or int(ps[-1].get("fd_delta", "999")) > 8:
    errors.append(f"unexpected fd_delta: {ps}")

pc = [kv(l) for l in prod_t.splitlines() if l.startswith("[DMABUF_PROD_CAM]")]
cc = [kv(l) for l in cons_t.splitlines() if l.startswith("[DMABUF_CONS_CAM]")]
if len(pc) != num_cams or len(cc) != num_cams:
    errors.append(f"cam count mismatch prod={len(pc)} cons={len(cc)}")

for c in pc:
    if int(c.get("gst_err", "1")) > 0:
        errors.append(f"{c['name']}: gst_err={c['gst_err']}")
    if int(c.get("send_err", "1")) > 0:
        errors.append(f"{c['name']}: send_err={c['send_err']}")
    if int(c.get("busy_drop", "1")) > 0:
        errors.append(f"{c['name']}: busy_drop={c['busy_drop']}")
for c in cc:
    if float(c.get("fps", "0")) < 25.0:
        errors.append(f"{c['name']}: fps={c['fps']} < 25.0")
    if int(c.get("invalid", "1")) > 0:
        errors.append(f"{c['name']}: invalid={c['invalid']}")
    if int(c.get("seq_gaps", "1")) > 0:
        errors.append(f"{c['name']}: seq_gaps={c['seq_gaps']}")
    if int(c.get("imports", "0")) > 8:
        errors.append(f"{c['name']}: excessive slot imports={c['imports']}")
    if int(c.get("zero_luma", "0")) == int(c.get("frames", "0")):
        errors.append(f"{c['name']}: all frames zero luma")

if errors:
    print("FAIL:", errors)
    sys.exit(1)
print("DMABUF ZERO-COPY INTEGRATION TEST PASSED")
PY
