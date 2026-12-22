#!/usr/bin/env bash
#
# CI-only integration test for mod-llm-bridge (stage 2 of the Wow_LLM_AC_BOT
# plan). Reuses the binaries/database already built and initialized by
# Kron4ek/AzerothCore-portable-builds' build-server.sh (which already ran one
# full build + boot + shutdown cycle) instead of recompiling anything.
#
# What it proves, end to end, with no real WoW client / player / LLM needed:
#   AC boots with LlmBridge.Enabled=1 -> connects out to gateway_stub.py ->
#   lua_scripts/llm_bridge_echo_test.lua exercises all four Lua primitives ->
#   gateway_stub.py's fixed, canned replies come back and get logged by Lua.
#
# Usage: run_ci_integration_test.sh <bin_dir> <mysql_dir>
#   <bin_dir>   directory produced by build-server.sh (after its own
#               `mv azerothcore-wotlk-bin ...` rename, if any -- this script
#               doesn't care what it's called)
#   <mysql_dir> the standalone MySQL distribution build-server.sh downloaded
#               (used only for starting mysqld; a second copy also already
#               exists at <bin_dir>/mysql, but we talk to it from here so
#               this script doesn't assume which one the caller renamed)

set -euo pipefail

bin_dir="$(readlink -f "$1")"
mysql_dir="$(readlink -f "$2")"
module_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

echo "=== mod-llm-bridge CI integration test ==="
echo "bin_dir=${bin_dir}"
echo "mysql_dir=${mysql_dir}"

gateway_pid=""
mysqld_pid=""
worldserver_pid=""

cleanup() {
    echo "--- cleanup ---"
    [[ -n "${worldserver_pid}" ]] && kill "${worldserver_pid}" 2>/dev/null || true
    [[ -n "${mysqld_pid}" ]] && kill "${mysqld_pid}" 2>/dev/null || true
    [[ -n "${gateway_pid}" ]] && kill "${gateway_pid}" 2>/dev/null || true
    sleep 2
}
trap cleanup EXIT

cd "${bin_dir}"

# worldserver.conf's DataDir/MySQLExecutable were written by build-server.sh
# pointing at /tmp/acore, a symlink to the build directory under its ORIGINAL
# name (azerothcore-wotlk-bin). The "Build AzerothCore" step that runs before
# this one renames that directory (to azerothcore-wotlk-linux-x64) without
# updating the symlink, leaving it dangling -- so worldserver can't find its
# data files unless we repoint it.
ln -sfn "${bin_dir}" /tmp/acore

# --- wire up the test: copy in the Lua script, enable the module ---
mkdir -p lua_scripts
cp "${module_dir}/lua_scripts/llm_bridge_echo_test.lua" lua_scripts/

sed -i 's/LlmBridge.Enabled = 0/LlmBridge.Enabled = 1/' etc/modules/mod_llm_bridge.conf

# --- start the fake gateway first, so AC's first connection attempt succeeds ---
rm -f gateway_stub.log
python3 "${module_dir}/test/gateway_stub.py" > gateway_stub.log 2>&1 &
gateway_pid=$!
sleep 1

# --- start mysqld against the already-initialized, already-populated datadir ---
unset mysqld_root_arg
if [[ "${EUID}" -eq 0 ]]; then
    mysqld_root_arg="--user=root"
fi

rm -f /tmp/mysql_acore.sock
export LD_LIBRARY_PATH="${bin_dir}/mysql/lib:${bin_dir}/libs_temp"
"${mysql_dir}/bin/mysqld" --no-defaults ${mysqld_root_arg:-} --skip-log-bin --port 3308 --socket /tmp/mysql_acore.sock --mysqlx=OFF --datadir="${bin_dir}/database" &>mysqld_retest.log &
mysqld_pid=$!

counter=1
while true; do
    sleep 1
    if grep -q "ready for connections" mysqld_retest.log 2>/dev/null; then
        break
    fi
    if [[ "${counter}" -ge 120 ]]; then
        echo "FAIL: mysqld did not come up"
        cat mysqld_retest.log || true
        exit 1
    fi
    counter=$((counter + 1))
done
echo "mysqld ready"

# --- boot worldserver with the module enabled ---
# NB: Lua's print() writes to the worldserver process's raw stdout (mod-ale
# doesn't redirect it through AC's own logger), which libc fully-buffers once
# it's not a TTY -- so without `stdbuf -oL` our handful of print() lines could
# sit in a stdio buffer and never reach worldserver_stdout.log before we give
# up waiting for them.
rm -f Server.log worldserver_stdout.log
stdbuf -oL -eL ./bin/worldserver > worldserver_stdout.log 2>&1 &
worldserver_pid=$!

counter=1
while true; do
    sleep 1

    if grep -q "World Initialized In" Server.log 2>/dev/null; then
        break
    fi

    if ! kill -0 "${worldserver_pid}" 2>/dev/null; then
        echo "FAIL: worldserver process exited early (before finishing init)"
        echo "--- worldserver_stdout.log ---"
        cat worldserver_stdout.log || true
        echo "--- Server.log ---"
        tail -n 200 Server.log 2>/dev/null || echo "(Server.log was never created)"
        exit 1
    fi

    if [[ "${counter}" -ge 300 ]]; then
        echo "FAIL: worldserver did not finish initializing within 300s"
        echo "--- worldserver_stdout.log ---"
        cat worldserver_stdout.log || true
        echo "--- Server.log ---"
        tail -n 200 Server.log 2>/dev/null || echo "(Server.log was never created)"
        exit 1
    fi
    counter=$((counter + 1))
done
echo "worldserver initialized"

# --- give the round trip (connect -> RpcEmit/RpcCall -> gateway stub ->
#     RpcRegisterNotification/RpcRegisterHandler reply) time to complete.
#     These are Lua print() lines, so they're in worldserver_stdout.log, not
#     the structured Server.log checked above. ---
markers=(
    "\[LlmBridgeTest\] NOTIFICATION bot.say received: text=收到：hello from server"
    "\[LlmBridgeTest\] RpcCall echo.call ok: echoedValue=42"
    "\[LlmBridgeTest\] REQUEST game.ping received: nonce=123"
)

counter=1
while true; do
    sleep 1

    all_found=true
    for marker in "${markers[@]}"; do
        if ! grep -qP "${marker}" worldserver_stdout.log 2>/dev/null; then
            all_found=false
            break
        fi
    done

    if [[ "${all_found}" == true ]]; then
        echo "PASS: all round-trip markers found in worldserver_stdout.log"
        break
    fi

    if [[ "${counter}" -ge 30 ]]; then
        echo "FAIL: not all round-trip markers appeared within 30s"
        echo "--- Server.log (LlmBridge C++-side lines, for context) ---"
        grep "LlmBridge" Server.log || true
        echo "--- worldserver_stdout.log (LlmBridge* / LlmBridgeTest* lines) ---"
        grep -E "LlmBridge|LlmBridgeTest" worldserver_stdout.log || true
        echo "--- gateway_stub.log ---"
        cat gateway_stub.log || true
        exit 1
    fi

    counter=$((counter + 1))
done

echo "--- Server.log (LlmBridge C++-side lines, for context) ---"
grep "LlmBridge" Server.log || true
echo "--- worldserver_stdout.log (LlmBridge* / LlmBridgeTest* lines) ---"
grep -E "LlmBridge|LlmBridgeTest" worldserver_stdout.log || true
echo "--- gateway_stub.log ---"
cat gateway_stub.log || true

echo "=== mod-llm-bridge CI integration test: PASS ==="
