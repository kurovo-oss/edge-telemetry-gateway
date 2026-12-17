#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="${ROOT_DIR}/build"
DB_PATH="/tmp/edgelink_stress_50.db"
PORT=19050
NODES=50
SAMPLES_PER_NODE=10
INTERVAL_MS=200

export ASAN_OPTIONS="detect_leaks=1:abort_on_error=1"

echo "=== [1/4] Build & run all unit/integration tests (ASan + UBSan) ==="
cmake -S "${ROOT_DIR}" -B "${BUILD_DIR}" -DENABLE_SANITIZERS=ON >/dev/null
cmake --build "${BUILD_DIR}" -j"$(nproc)"
ctest --test-dir "${BUILD_DIR}" --output-on-failure

echo ""
echo "=== [2/4] Launch EdgeLink Gateway + ${NODES} concurrent mock_device nodes ==="
rm -f "${DB_PATH}" "${DB_PATH}-wal" "${DB_PATH}-shm"
GW_LOG="/tmp/edgelink_stress_gw.log"
rm -f "${GW_LOG}"

"${BUILD_DIR}/gateway_linux/edgelink_gateway" \
    --port "${PORT}" \
    --db "${DB_PATH}" \
    --no-cli >"${GW_LOG}" 2>&1 &
GW_PID=$!
sleep 0.3

START_NS=$(date +%s%N)
PIDS=()
for i in $(seq 1 "${NODES}"); do
    "${BUILD_DIR}/tools/mock_device" \
        --port "${PORT}" \
        --id "${i}" \
        --interval "${INTERVAL_MS}" \
        --count "${SAMPLES_PER_NODE}" >/dev/null 2>&1 &
    PIDS+=($!)
done

for pid in "${PIDS[@]}"; do
    wait "${pid}"
done
END_NS=$(date +%s%N)

# Allow worker thread to drain remaining disconnect events
sleep 0.4

RSS_KB=$(awk '/VmHWM:/ {print $2}' "/proc/${GW_PID}/status" 2>/dev/null || echo "0")

kill -INT "${GW_PID}"
wait "${GW_PID}"

ELAPSED_MS=$(( (END_NS - START_NS) / 1000000 ))

echo ""
echo "=== [3/4] Verify persisted SQLite records & zero loss ==="
python3 - "${DB_PATH}" "${NODES}" "${SAMPLES_PER_NODE}" "${ELAPSED_MS}" "${RSS_KB}" "${GW_LOG}" <<'PY'
import re
import sqlite3
import sys

db_path, nodes, samples, elapsed_ms, rss_kb, gw_log = (
    sys.argv[1], int(sys.argv[2]), int(sys.argv[3]),
    int(sys.argv[4]), int(sys.argv[5]), sys.argv[6]
)

conn = sqlite3.connect(db_path)
dev_count = conn.execute("SELECT COUNT(*) FROM devices").fetchone()[0]
online_count = conn.execute("SELECT COUNT(*) FROM devices WHERE online = 1").fetchone()[0]
tel_count = conn.execute("SELECT COUNT(*) FROM telemetry").fetchone()[0]
crc_err_sum = conn.execute("SELECT COALESCE(SUM(crc_errors), 0) FROM devices").fetchone()[0]
conn.close()

expected_tel = nodes * samples
with open(gw_log, "r", encoding="utf-8", errors="replace") as f:
    log_text = f.read()

m = re.search(r"stats: total=(\d+) hb=(\d+) tel=(\d+) ack=(\d+) dropped=(\d+)", log_text)
assert m, f"Gateway stats line not found in log:\n{log_text}"
total_f, hb_f, tel_f, ack_f, dropped_f = map(int, m.groups())

fps = (total_f * 1000.0 / elapsed_ms) if elapsed_ms > 0 else 0.0
loss_rate = (expected_tel - tel_count) * 100.0 / expected_tel

print(f"Nodes connected      : {dev_count} / {nodes}")
print(f"Online after exit    : {online_count} (expected 0)")
print(f"Gateway RX frames    : total={total_f} (hb={hb_f}, tel={tel_f}, ack={ack_f})")
print(f"SQLite telemetry rows: {tel_count} / {expected_tel} (loss={loss_rate:.2f}%)")
print(f"Queue dropped msgs   : {dropped_f}")
print(f"Protocol CRC errors  : {crc_err_sum}")
print(f"Wall-clock duration  : {elapsed_ms} ms ({fps:.1f} frames/s)")
print(f"Gateway peak RSS     : {rss_kb} KB (with ASan/UBSan instrumented)")

assert dev_count == nodes, f"Expected {nodes} devices, got {dev_count}"
assert online_count == 0, f"Expected 0 online after disconnect, got {online_count}"
assert tel_count == expected_tel, f"Expected {expected_tel} telemetry rows, got {tel_count}"
assert dropped_f == 0, f"Expected 0 dropped messages, got {dropped_f}"
assert crc_err_sum == 0, f"Expected 0 CRC errors, got {crc_err_sum}"
print("\n=== [4/4] STRESS TEST PASSED (0 loss, 0 drops, 0 ASan/LSan leaks) ===")
PY

rm -f "${DB_PATH}" "${DB_PATH}-wal" "${DB_PATH}-shm" "${GW_LOG}"
