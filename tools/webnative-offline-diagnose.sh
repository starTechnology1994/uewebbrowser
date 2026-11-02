#!/usr/bin/env bash
# Offline diagnostics for an already-running Linux UE application.
# Usage: bash webnative-offline-diagnose.sh [UE_PID]
set -u
export LC_ALL=C
umask 077

die() { printf 'Error: %s\n' "$*" >&2; exit 1; }
command -v ps >/dev/null 2>&1 || die 'ps is required.'
command -v tar >/dev/null 2>&1 || die 'tar is required.'

UE_PID=${1:-}
if [[ -z "$UE_PID" ]]; then
    candidates=()
    for proc_dir in /proc/[0-9]*; do
        exe=$(readlink "$proc_dir/exe" 2>/dev/null) || continue
        name=${exe##*/}
        case "$name" in
            UE57_WebNative|UE57_WebNative-Linux-*|empty_template_C|empty_template_C-Linux-*)
                candidates+=("${proc_dir##*/}") ;;
        esac
    done
    if (( ${#candidates[@]} != 1 )); then
        printf 'Expected one UE57_WebNative or empty_template_C process; found %s.\n' "${#candidates[@]}"
        ps -eo pid,user,comm,args | grep -E '[U]E57_WebNative|[e]mpty_template_C' || true
        echo 'Run again with the UE main PID: bash webnative-offline-diagnose.sh PID'
        exit 1
    fi
    UE_PID=${candidates[0]}
fi
[[ "$UE_PID" =~ ^[0-9]+$ ]] || die 'PID must be numeric.'
[[ -d "/proc/$UE_PID" ]] || die "Process $UE_PID does not exist."
EXE=$(readlink "/proc/$UE_PID/exe" 2>/dev/null || true)
[[ -n "$EXE" ]] || die "Cannot inspect process $UE_PID; run as the process owner or root."

OUT=$(mktemp -d "${HOME:-/tmp}/webnative-offline-$(date +%Y%m%d-%H%M%S)-XXXXXX") || die 'Cannot create output directory.'
echo "UE PID: $UE_PID"
echo "Executable: $EXE"
echo "Output directory: $OUT"
echo 'Keep the browser visible and the lag reproducing during collection.'

# Prefer the current user; try passwordless sudo only if direct ptrace is blocked.
SUDO=()
if [[ $(id -u) -ne 0 ]] && command -v sudo >/dev/null 2>&1 && sudo -n true 2>/dev/null; then
    SUDO=(sudo -n)
fi

echo '[1/5] System, process and GPU information'
{
    date -Is 2>/dev/null || date
    uname -a
    echo "pid=$UE_PID"
    echo "exe=$EXE"
    echo '--- process command line ---'
    tr '\0' ' ' < "/proc/$UE_PID/cmdline" 2>/dev/null || true
    echo
    echo '--- process status ---'
    cat "/proc/$UE_PID/status" 2>/dev/null || true
    echo '--- relevant environment (DISPLAY/XAUTHORITY/Vulkan selection) ---'
    tr '\0' '\n' < "/proc/$UE_PID/environ" 2>/dev/null | grep -E '^(DISPLAY|XAUTHORITY|WAYLAND_DISPLAY|VK_ICD_FILENAMES|VK_DRIVER_FILES|CUDA_VISIBLE_DEVICES)=' || true
} > "$OUT/process.txt" 2>&1
cat "/proc/$UE_PID/numa_maps" > "$OUT/numa-maps.txt" 2>&1 || true
command -v lscpu >/dev/null 2>&1 && lscpu > "$OUT/lscpu.txt" 2>&1
if command -v nvidia-smi >/dev/null 2>&1; then
    nvidia-smi > "$OUT/nvidia-smi.txt" 2>&1 || true
    nvidia-smi topo -m > "$OUT/gpu-topology.txt" 2>&1 || true
fi

echo '[2/5] Thread snapshots (5 seconds apart)'
for n in 1 2 3; do
    date > "$OUT/threads-$n.txt"
    ps -L -p "$UE_PID" -o pid,tid,psr,pcpu,stat,wchan:32,comm >> "$OUT/threads-$n.txt" 2>&1 || true
    if (( n < 3 )); then sleep 5; fi
done

echo '[3/5] Existing perf, if usable (15 seconds)'
if command -v perf >/dev/null 2>&1 && perf version > "$OUT/perf-version.txt" 2>&1; then
    "${SUDO[@]}" perf record -e cpu-clock -F 99 --call-graph dwarf,16384 -p "$UE_PID" \
        -o "$OUT/perf.data" -- sleep 15 > "$OUT/perf-record.txt" 2>&1
    perf_rc=$?
    if (( perf_rc == 0 )); then
        "${SUDO[@]}" perf report -i "$OUT/perf.data" --stdio --no-children --percent-limit 1 \
            > "$OUT/perf-report.txt" 2>&1 || true
        if (( ${#SUDO[@]} > 0 )); then
            sudo -n chown "$(id -u):$(id -g)" "$OUT/perf.data" 2>/dev/null || true
        fi
    else
        echo "perf exited with status $perf_rc; see perf-record.txt." | tee -a "$OUT/notes.txt"
    fi
else
    echo 'perf unavailable. No software was installed.' | tee -a "$OUT/notes.txt"
fi

echo '[4/5] Existing gdb, if available (briefly pauses UE during each capture)'
if command -v gdb >/dev/null 2>&1; then
    for n in 1 2 3; do
        kill -0 "$UE_PID" 2>/dev/null || { echo 'UE process exited.' >> "$OUT/notes.txt"; break; }
        "${SUDO[@]}" gdb -q -nx -batch -iex 'set auto-load off' \
            -ex 'set pagination off' -ex 'set debuginfod enabled off' \
            -ex "attach $UE_PID" -ex 'info threads' -ex 'thread apply all bt 30' \
            -ex detach -ex quit > "$OUT/stacks-$n.txt" 2>&1 || true
        if (( n < 3 )); then sleep 2; fi
    done
else
    echo 'gdb unavailable. Thread snapshots were collected instead.' | tee -a "$OUT/notes.txt"
fi

echo '[5/5] Packaging'
ARCHIVE="$OUT.tar.gz"
tar -czf "$ARCHIVE" -C "$(dirname "$OUT")" "$(basename "$OUT")" || die "Packaging failed; keep $OUT."
printf '\nDone. Send this file:\n%s\n' "$ARCHIVE"
