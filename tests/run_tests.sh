#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
RUN_SH="$ROOT_DIR/run.sh"

TMP_DIR="$(mktemp -d)"
cleanup() {
    rm -rf "$TMP_DIR"
}
trap cleanup EXIT

echo "=================================================="
echo "      RUNNING PERSISTENT STORAGE ENGINE TESTS     "
echo "=================================================="

# Test 1: Auto-creation of data-dir + PUT / GET / Overwrite / DELETE / VERIFY
echo "[Test 1] Basic operations and auto-creation of --data-dir..."
DB1="$TMP_DIR/db1"
IN1="$TMP_DIR/in1.jsonl"
OUT1="$TMP_DIR/out1.jsonl"
EXP1="$TMP_DIR/exp1.jsonl"

cat << 'EOF' > "$IN1"
{"id": 1, "op": "put", "key": 91, "value": "abc"}
{"id": 2, "op": "get", "key": 91}
{"id": 3, "op": "get", "key": 999}
{"id": 4, "op": "put", "key": 91, "value": "new_abc"}
{"id": 5, "op": "get", "key": 91}
{"id": 6, "op": "delete", "key": 91}
{"id": 7, "op": "get", "key": 91}
{"id": 8, "op": "delete", "key": 999}
{"id": 9, "op": "verify"}
EOF

cat << 'EOF' > "$EXP1"
{"id": 1, "status": "ok"}
{"id": 2, "status": "ok", "value": "abc"}
{"id": 3, "status": "not_found"}
{"id": 4, "status": "ok"}
{"id": 5, "status": "ok", "value": "new_abc"}
{"id": 6, "status": "ok"}
{"id": 7, "status": "not_found"}
{"id": 8, "status": "not_found"}
{"id": 9, "status": "ok"}
EOF

"$RUN_SH" --data-dir "$DB1" --input "$IN1" --output "$OUT1" > /dev/null
diff -u "$EXP1" "$OUT1"
echo "  -> PASS"

# Test 2: Persistence across restart + reinsertion of deleted key
echo "[Test 2] Persistence across restart and key reinsertion..."
IN2A="$TMP_DIR/in2a.jsonl"
OUT2A="$TMP_DIR/out2a.jsonl"
IN2B="$TMP_DIR/in2b.jsonl"
OUT2B="$TMP_DIR/out2b.jsonl"
EXP2B="$TMP_DIR/exp2b.jsonl"

cat << 'EOF' > "$IN2A"
{"id": 10, "op": "put", "key": 100, "value": "persist_1"}
{"id": 11, "op": "put", "key": 200, "value": "persist_2"}
{"id": 12, "op": "delete", "key": 200}
EOF
"$RUN_SH" --data-dir "$DB1" --input "$IN2A" --output "$OUT2A" > /dev/null

cat << 'EOF' > "$IN2B"
{"id": 20, "op": "get", "key": 100}
{"id": 21, "op": "get", "key": 200}
{"id": 22, "op": "put", "key": 200, "value": "reinserted"}
{"id": 23, "op": "get", "key": 200}
{"id": 24, "op": "verify"}
EOF

cat << 'EOF' > "$EXP2B"
{"id": 20, "status": "ok", "value": "persist_1"}
{"id": 21, "status": "not_found"}
{"id": 22, "status": "ok"}
{"id": 23, "status": "ok", "value": "reinserted"}
{"id": 24, "status": "ok"}
EOF

"$RUN_SH" --data-dir "$DB1" --input "$IN2B" --output "$OUT2B" > /dev/null
diff -u "$EXP2B" "$OUT2B"
echo "  -> PASS"

# Test 3: uint64 max key, empty value, JSON escaping, and large value (~256 KB)
echo "[Test 3] uint64 max key, empty value, JSON escaping, and large value..."
DB3="$TMP_DIR/db3"
IN3A="$TMP_DIR/in3a.jsonl"
OUT3A="$TMP_DIR/out3a.jsonl"
IN3B="$TMP_DIR/in3b.jsonl"
OUT3B="$TMP_DIR/out3b.jsonl"

LARGE_VAL="$(python3 -c 'print("A" * 262144)')"
cat << EOF > "$IN3A"
{"id": 1, "op": "put", "key": 18446744073709551615, "value": "hello \"world\"\nline2\ttab"}
{"id": 2, "op": "put", "key": 0, "value": ""}
{"id": 3, "op": "put", "key": 42, "value": "$LARGE_VAL"}
EOF
"$RUN_SH" --data-dir "$DB3" --input "$IN3A" --output "$OUT3A" > /dev/null

cat << 'EOF' > "$IN3B"
{"id": 4, "op": "get", "key": 18446744073709551615}
{"id": 5, "op": "get", "key": 0}
{"id": 6, "op": "get", "key": 42}
{"id": 7, "op": "verify"}
EOF
"$RUN_SH" --data-dir "$DB3" --input "$IN3B" --output "$OUT3B" > /dev/null

python3 - "$OUT3B" << 'PY'
import json, sys
rows = [json.loads(line) for line in open(sys.argv[1], encoding="utf-8") if line.strip()]
assert len(rows) == 4, rows
assert rows[0] == {"id": 4, "status": "ok", "value": 'hello "world"\nline2\ttab'}
assert rows[1] == {"id": 5, "status": "ok", "value": ""}
assert rows[2] == {"id": 6, "status": "ok", "value": "A" * 262144}
assert rows[3] == {"id": 7, "status": "ok"}
PY
echo "  -> PASS"

# Test 4: Error responses (1-to-1 with input lines, explicit status=error and message)
echo "[Test 4] Explicit error handling with 'message'..."
DB4="$TMP_DIR/db4"
IN4="$TMP_DIR/in4.jsonl"
OUT4="$TMP_DIR/out4.jsonl"

cat << 'EOF' > "$IN4"
{"id": 1, "op": "scan", "key": 10}
{"id": 2, "op": "put", "key": 10}
{"id": 3, "op": "get", "key": -5}
{"id": 4, "op": "get"}
{"id": 5, "op": "put", "key": 18446744073709551616, "value": "overflow"}
{"id": 6, "op": "put", "key": 1, "value": [1, 2, 3]}
not valid json at all
{"id": 8, "op": "verify"}
EOF
"$RUN_SH" --data-dir "$DB4" --input "$IN4" --output "$OUT4" > /dev/null

python3 - "$OUT4" << 'PY'
import json, sys
rows = [json.loads(line) for line in open(sys.argv[1], encoding="utf-8") if line.strip()]
assert len(rows) == 8, f"Expected 8 responses, got {len(rows)}"
for idx, expected_id in enumerate([1, 2, 3, 4, 5, 6, None]):
    assert rows[idx]["id"] == expected_id, rows[idx]
    assert rows[idx]["status"] == "error", rows[idx]
    assert isinstance(rows[idx].get("message"), str) and rows[idx]["message"], rows[idx]
assert rows[7] == {"id": 8, "status": "ok"}, rows[7]
PY
echo "  -> PASS"

# Test 5: Corrupted log detection via CLI 'verify' and JSONL 'verify' (no silent truncation)
echo "[Test 5] Corruption detection without silent truncation..."
printf '\xED\x01\x12\x34' >> "$DB1/data.log"
CORRUPT_SIZE="$(stat -c%s "$DB1/data.log")"

if "$ROOT_DIR/engine" verify --data-dir "$DB1" > /dev/null 2>&1; then
    echo "FAIL: CLI verify should have reported corruption!"
    exit 1
fi

IN5="$TMP_DIR/in5.jsonl"
OUT5="$TMP_DIR/out5.jsonl"

cat << 'EOF' > "$IN5"
{"id": 30, "op": "verify"}
{"id": 31, "op": "get", "key": 100}
EOF

"$RUN_SH" --data-dir "$DB1" --input "$IN5" --output "$OUT5" > /dev/null

AFTER_SIZE="$(stat -c%s "$DB1/data.log")"
if [ "$CORRUPT_SIZE" != "$AFTER_SIZE" ]; then
    echo "FAIL: data.log size changed from $CORRUPT_SIZE to $AFTER_SIZE (silent truncation)!"
    exit 1
fi

python3 - "$OUT5" << 'PY'
import json, sys
rows = [json.loads(line) for line in open(sys.argv[1], encoding="utf-8") if line.strip()]
assert len(rows) == 2, rows
assert rows[0]["id"] == 30 and rows[0]["status"] == "error" and rows[0].get("message"), rows[0]
assert rows[1]["id"] == 31 and rows[1]["status"] == "error" and rows[1].get("message"), rows[1]
PY
echo "  -> PASS"

# Test 6: UTF-8 and JSON UTF-16 surrogate pairs (\uD83D\uDE00) across restart
echo "[Test 6] UTF-8 accents and JSON UTF-16 surrogate pairs..."
DB6="$TMP_DIR/db6"
IN6A="$TMP_DIR/in6a.jsonl"
OUT6A="$TMP_DIR/out6a.jsonl"
IN6B="$TMP_DIR/in6b.jsonl"
OUT6B="$TMP_DIR/out6b.jsonl"

python3 - "$IN6A" << 'PY'
import json, sys
with open(sys.argv[1], "w", encoding="utf-8") as f:
    f.write(json.dumps({"id": 1, "op": "put", "key": 1, "value": "olá ação çãõ"}) + "\n")
    f.write(json.dumps({"id": 2, "op": "put", "key": 2, "value": "emoji 🚀😀"}) + "\n")
PY
"$RUN_SH" --data-dir "$DB6" --input "$IN6A" --output "$OUT6A" > /dev/null

cat << 'EOF' > "$IN6B"
{"id": 3, "op": "get", "key": 1}
{"id": 4, "op": "get", "key": 2}
{"id": 5, "op": "verify"}
EOF
"$RUN_SH" --data-dir "$DB6" --input "$IN6B" --output "$OUT6B" > /dev/null

python3 - "$OUT6B" << 'PY'
import json, sys
rows = [json.loads(line) for line in open(sys.argv[1], encoding="utf-8") if line.strip()]
assert rows == [
    {"id": 3, "status": "ok", "value": "olá ação çãõ"},
    {"id": 4, "status": "ok", "value": "emoji 🚀😀"},
    {"id": 5, "status": "ok"},
], rows
PY
echo "  -> PASS"

echo "=================================================="
echo "            ALL TESTS PASSED SUCCESSFULLY!        "
echo "=================================================="
