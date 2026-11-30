#!/usr/bin/env bash
set -euo pipefail

nebula_bin="${1:-./nebula}"
nebula_bin="$(realpath "$nebula_bin")"
test_root="$(mktemp -d /tmp/nebula-restart-recovery-XXXXXX)"
workspace="$test_root/workspace"
state="$test_root/state"
port="${NEBULA_RESTART_TEST_PORT:-18777}"
token="restart-recovery-test-token"
log="$test_root/runtime.log"
pid=""

cleanup() {
  if [[ -n "$pid" ]] && kill -0 "$pid" 2>/dev/null; then
    kill -TERM "$pid" 2>/dev/null || true
    wait "$pid" 2>/dev/null || true
  fi
  rm -rf "$test_root"
}
trap cleanup EXIT INT TERM

mkdir -p "$workspace/project" "$state/chats"
printf '{"port":%s,"http_token":"%s"}\n' "$port" "$token" > "$state/config.json"
printf '[{"role":"user","content":"persist me"}]\n' \
  > "$state/chats/recovery.json"
printf '{"cwd":"project","cwd_updated_at_ms":123}\n' \
  > "$state/chats/recovery.session"

start_runtime() {
  : > "$log"
  "$nebula_bin" --serve --workspace "$workspace" --nebula-dir "$state" \
    > "$log" 2>&1 &
  pid=$!
  for _ in $(seq 1 80); do
    if curl -fsS "http://127.0.0.1:$port/health/ready" >/dev/null 2>&1; then
      return
    fi
    if ! kill -0 "$pid" 2>/dev/null; then
      cat "$log" >&2
      echo "runtime exited before becoming ready" >&2
      exit 1
    fi
    sleep 0.05
  done
  cat "$log" >&2
  echo "runtime did not become ready" >&2
  exit 1
}

stop_runtime() {
  kill -TERM "$pid"
  for _ in $(seq 1 80); do
    if ! kill -0 "$pid" 2>/dev/null; then
      wait "$pid"
      pid=""
      return
    fi
    sleep 0.05
  done
  echo "runtime did not stop after SIGTERM" >&2
  exit 1
}

assert_recovered_session() {
  curl -fsS -H "Authorization: Bearer $token" \
    "http://127.0.0.1:$port/chats" | python3 -c '
import json, os, sys
doc = json.load(sys.stdin)
expected = os.path.realpath(sys.argv[1])
chat = next((item for item in doc.get("chats", []) if item.get("name") == "recovery"), None)
if chat is None:
    raise SystemExit("persisted chat was not recovered")
if os.path.realpath(chat.get("cwd", "")) != expected:
    raise SystemExit(f"session cwd was not recovered: {chat.get(chr(99)+chr(119)+chr(100))!r}")
' "$workspace/project"
}

start_runtime
assert_recovered_session
stop_runtime

start_runtime
assert_recovered_session
stop_runtime

printf '{broken json\n' > "$state/chats/recovery.session"
rm -f "$state/chats/recovery.session.bak"
start_runtime
curl -fsS -H "Authorization: Bearer $token" \
  "http://127.0.0.1:$port/chats" | python3 -c '
import json, os, sys
doc = json.load(sys.stdin)
expected = os.path.realpath(sys.argv[1])
chat = next(item for item in doc.get("chats", []) if item.get("name") == "recovery")
if os.path.realpath(chat.get("cwd", "")) != expected:
    raise SystemExit("corrupt session state did not fall back to the workspace root")
' "$workspace"
grep -F "[state] invalid JSON in $state/chats/recovery.session" "$log" >/dev/null
grep -F "using a safe empty value" "$log" >/dev/null
stop_runtime

echo "PASS: runtime restart, graceful shutdown, and corrupted-state recovery"
