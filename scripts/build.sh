#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_WIN="$(cd "${SCRIPT_DIR}/.." && pwd)"
WORK_DIR="${WORK_DIR:-$HOME/edkii_tb522_work}"
OUT_DIR="${REPO_WIN}/output"
LOCK_FILE="${PABL_BUILD_LOCK_FILE:-${WORK_DIR}/.pabl_build.lock}"
LOCK_BUSY_EXIT=75

CLEAN_BUILD="${CLEAN_BUILD:-1}"
DRY_RUN=0
QUIET=0
ERROR_POLICY="fail-fast"
LIST_TARGETS=0
LOCK_STATUS_ONLY=0
LOCK_NO_WAIT=0
LOCK_TIMEOUT="${PABL_BUILD_LOCK_TIMEOUT:-}"
LOCK_TIMEOUT_EXPLICIT=0
LOCK_ACQUIRED=0
RAW_TARGET_ARGS=()

usage() {
    cat <<EOF
Usage: $(basename "$0") --target <t1,t2,...> [options]
       $(basename "$0") --lock-status

Targets (comma-separated):
  <soc>/<device>         Build a specific device firmware (e.g. sm8750/lenovo-tb522)
  ota_module             Build the Android OTA Bridge module (always CLEAN)
  all_devices            Build firmware for all configured devices
  all                    Build all configured devices and ota_module

Rules:
  - Passing no target shows this help message without building anything.
  - 'all' cannot be combined with any other target.
  - 'all_devices' cannot be combined with specific <soc>/<device> targets.
  - Device firmware targets are always built before ota_module (serially).
  - Experimental device profiles (for example sm8735/xiaomi-yupei) are built only
    when named explicitly, require a clean build, and are not part of all_devices/all.
  - All builds acquire a global flock lock at ${LOCK_FILE} (override with PABL_BUILD_LOCK_FILE).
    By default, concurrent invocations wait in queue until the active build finishes.

Options:
  --target <list>        Comma-separated target list (required to build)
  --clean                Clean build for device targets (default, CLEAN_BUILD=1)
  --incremental          Incremental build for device targets (CLEAN_BUILD=0; ota_module is always CLEAN)
  --dry-run              Expand targets and print execution plan table without building or locking
  --quiet                Suppress internal build output on stdout/stderr (logs are always saved;
                         failed targets report their log file location)
  --fail-fast            Stop immediately when any target fails (default)
  --ignore-errors        Continue building remaining targets on failure, then exit 1 if any failed
  --list-targets         List all available targets and exit
  --lock-status          Query global build lock status and exit (0=unlocked, 75=locked)
  --no-wait              Fail immediately (exit 75) if another build holds the lock
  --lock-timeout <sec>   Wait at most <sec> seconds in queue for the build lock
                         (alias: --timeout <sec>; 0 equals --no-wait; default: wait indefinitely)
  -h, --help             Show this help message
EOF
}

trim_ws() {
    local s="$1"
    s="${s#"${s%%[![:space:]]*}"}"
    s="${s%"${s##*[![:space:]]}"}"
    printf '%s' "${s}"
}

require_flock() {
    if ! command -v flock >/dev/null 2>&1; then
        echo "ERROR: 'flock' (util-linux) is required for global build locking but was not found in PATH." >&2
        exit 1
    fi
}

print_lock_metadata() {
    local lock_path="$1"
    if [ ! -r "${lock_path}" ]; then
        echo "  (lock metadata unreadable)"
        return 0
    fi
    if [ ! -s "${lock_path}" ]; then
        # Brief retry in case the lock holder just acquired flock and is writing metadata.
        sleep 0.05
    fi
    if [ -s "${lock_path}" ]; then
        sed 's/^/  /' "${lock_path}"
    else
        echo "  (holder metadata not yet written)"
    fi
}

show_lock_status() {
    require_flock
    if [ ! -e "${LOCK_FILE}" ]; then
        echo "Build lock status: UNLOCKED"
        echo "lock_file: ${LOCK_FILE}"
        return 0
    fi
    if ( flock -n 9 ) 9<"${LOCK_FILE}" 2>/dev/null; then
        echo "Build lock status: UNLOCKED"
        echo "lock_file: ${LOCK_FILE}"
        return 0
    fi
    echo "Build lock status: LOCKED"
    echo "lock_file: ${LOCK_FILE}"
    print_lock_metadata "${LOCK_FILE}"
    return "${LOCK_BUSY_EXIT}"
}

write_lock_metadata() {
    local current_target="${1:-initializing}"
    local started_at="${2}"
    local targets_csv
    targets_csv="$(join_by_comma "${RESOLVED_TARGETS[@]}")"
    local caller_info="${PABL_BUILD_CALLER:-${USER:-unknown}}"
    local host_name
    host_name="$(hostname 2>/dev/null || echo unknown)"
    local content
    content="$(cat <<EOF
pid=$$
ppid=${PPID:-unknown}
user=${USER:-unknown}
caller=${caller_info}
host=${host_name}
started_at=${started_at}
targets=${targets_csv}
current_target=${current_target}
mode=${DEVICE_MODE_LABEL}
run_id=${RUN_ID}
log_dir=${LOG_DIR}
repo=${REPO_WIN}
EOF
)"
    # Truncate and overwrite in place to preserve the inode locked on fd 9.
    printf '%s\n' "${content}" > "${LOCK_FILE}"
}

cleanup_lock_on_exit() {
    if [ "${LOCK_ACQUIRED}" -eq 1 ]; then
        # Clear metadata while still holding fd 9; never unlink LOCK_FILE
        # (removing an flock'd file creates an inode-replacement race).
        : > "${LOCK_FILE}" 2>/dev/null || true
        exec 9>&- 2>/dev/null || true
        LOCK_ACQUIRED=0
    fi
}

handle_signal() {
    local sig="$1"
    local code="$2"
    echo "Build interrupted by SIG${sig}; releasing build lock..." >&2
    exit "${code}"
}

acquire_build_lock() {
    require_flock
    mkdir -p "$(dirname "${LOCK_FILE}")"
    # Open append-only on fd 9 so opening creates the file if missing without truncating an active holder's metadata.
    exec 9>>"${LOCK_FILE}"

    local wait_start_ts
    wait_start_ts="$(date +%s)"

    if ! flock -n 9; then
        echo "Build lock is currently held (${LOCK_FILE}):" >&2
        print_lock_metadata "${LOCK_FILE}" >&2

        if [ "${LOCK_NO_WAIT}" -eq 1 ] || [ "${LOCK_TIMEOUT}" = "0" ]; then
            echo "ERROR: Another build is in progress; refusing to wait (exit=${LOCK_BUSY_EXIT})." >&2
            exec 9>&- 2>/dev/null || true
            exit "${LOCK_BUSY_EXIT}"
        fi

        if [ -n "${LOCK_TIMEOUT}" ]; then
            echo "Waiting up to ${LOCK_TIMEOUT}s in queue for build lock..." >&2
            if ! flock -w "${LOCK_TIMEOUT}" 9; then
                echo "ERROR: Timed out after ${LOCK_TIMEOUT}s waiting for build lock (${LOCK_FILE}, exit=${LOCK_BUSY_EXIT})." >&2
                echo "Current lock holder:" >&2
                print_lock_metadata "${LOCK_FILE}" >&2
                exec 9>&- 2>/dev/null || true
                exit "${LOCK_BUSY_EXIT}"
            fi
        else
            echo "Queuing until current build finishes (Ctrl-C to cancel)..." >&2
            flock 9
        fi

        local waited=$(( $(date +%s) - wait_start_ts ))
        echo "Acquired build lock after ${waited}s." >&2
    fi

    LOCK_ACQUIRED=1
    trap cleanup_lock_on_exit EXIT
    trap 'handle_signal INT 130' INT
    trap 'handle_signal TERM 143' TERM
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --target)
            if [ "$#" -lt 2 ]; then
                echo "ERROR: --target requires a comma-separated target list." >&2
                exit 2
            fi
            if [[ "$2" == -* ]]; then
                echo "ERROR: --target requires a target value, got option '$2'." >&2
                exit 2
            fi
            RAW_TARGET_ARGS+=("$2")
            shift 2
            ;;
        --target=*)
            RAW_TARGET_ARGS+=("${1#--target=}")
            shift
            ;;
        --list-targets)
            LIST_TARGETS=1
            shift
            ;;
        --lock-status)
            LOCK_STATUS_ONLY=1
            shift
            ;;
        --no-wait)
            LOCK_NO_WAIT=1
            shift
            ;;
        --lock-timeout|--timeout)
            if [ "$#" -lt 2 ]; then
                echo "ERROR: $1 requires a non-negative integer timeout in seconds." >&2
                exit 2
            fi
            if [[ "$2" == -* ]]; then
                echo "ERROR: $1 requires a non-negative integer timeout in seconds, got '$2'." >&2
                exit 2
            fi
            LOCK_TIMEOUT="$2"
            LOCK_TIMEOUT_EXPLICIT=1
            shift 2
            ;;
        --lock-timeout=*)
            LOCK_TIMEOUT="${1#--lock-timeout=}"
            LOCK_TIMEOUT_EXPLICIT=1
            shift
            ;;
        --timeout=*)
            LOCK_TIMEOUT="${1#--timeout=}"
            LOCK_TIMEOUT_EXPLICIT=1
            shift
            ;;
        --clean)
            CLEAN_BUILD=1
            shift
            ;;
        --incremental)
            CLEAN_BUILD=0
            shift
            ;;
        --dry-run)
            DRY_RUN=1
            shift
            ;;
        --quiet)
            QUIET=1
            shift
            ;;
        --fail-fast)
            ERROR_POLICY="fail-fast"
            shift
            ;;
        --ignore-errors)
            ERROR_POLICY="ignore-errors"
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        --device|--device=*)
            echo "ERROR: Unknown argument: $1 (use --target <t1,t2,...> instead)." >&2
            usage >&2
            exit 2
            ;;
        --list-devices)
            echo "ERROR: Unknown argument: $1 (use --list-targets instead)." >&2
            usage >&2
            exit 2
            ;;
        *)
            echo "ERROR: Unknown argument: $1" >&2
            usage >&2
            exit 2
            ;;
    esac
done

if [ "${LOCK_NO_WAIT}" -eq 1 ] && [ "${LOCK_TIMEOUT_EXPLICIT}" -eq 1 ]; then
    echo "ERROR: --no-wait cannot be combined with --lock-timeout/--timeout." >&2
    exit 2
fi

if [ -n "${LOCK_TIMEOUT}" ] && ! [[ "${LOCK_TIMEOUT}" =~ ^[0-9]+$ ]]; then
    echo "ERROR: Invalid lock timeout '${LOCK_TIMEOUT}' (expected non-negative integer seconds)." >&2
    exit 2
fi

if [ "${LOCK_STATUS_ONLY}" -eq 1 ]; then
    if [ "${#RAW_TARGET_ARGS[@]}" -gt 0 ] || [ "${DRY_RUN}" -eq 1 ] || [ "${LIST_TARGETS}" -eq 1 ]; then
        echo "ERROR: --lock-status cannot be combined with --target, --dry-run, or --list-targets." >&2
        exit 2
    fi
    show_lock_status
    exit $?
fi

AVAILABLE_DEVICES=()
# The experimental Pad 8 profile is excluded from all/all_devices expansion.
while IFS= read -r dev; do
    dev="$(trim_ws "${dev}")"
    if [ -n "${dev}" ]; then
        AVAILABLE_DEVICES+=("${dev}")
    fi
done < <(python3 "${SCRIPT_DIR}/device_config.py" --list)

if [ "${LIST_TARGETS}" -eq 1 ]; then
    while IFS= read -r dev; do
        dev="$(trim_ws "${dev}")"
        if [ -n "${dev}" ]; then
            printf '%s\n' "${dev}"
        fi
    done < <(python3 "${SCRIPT_DIR}/device_config.py" --list --include-experimental)
    printf '%s\n' "ota_module" "all_devices" "all"
    exit 0
fi

# Parse comma-separated targets across all --target occurrences.
PARSED_TOKENS=()
NON_EMPTY_TARGET_ARG_SEEN=0
if [ "${#RAW_TARGET_ARGS[@]}" -gt 0 ]; then
    for raw_arg in "${RAW_TARGET_ARGS[@]}"; do
        trimmed_arg="$(trim_ws "${raw_arg}")"
        if [ -z "${trimmed_arg}" ]; then
            continue
        fi
        NON_EMPTY_TARGET_ARG_SEEN=1
        # Split strictly on commas without dropping trailing empty items.
        rest="${trimmed_arg}"
        while :; do
            if [[ "${rest}" == *,* ]]; then
                part="${rest%%,*}"
                rest="${rest#*,}"
                tok="$(trim_ws "${part}")"
                if [ -z "${tok}" ]; then
                    echo "ERROR: Empty target entry in --target list '${raw_arg}'." >&2
                    exit 1
                fi
                PARSED_TOKENS+=("${tok}")
            else
                tok="$(trim_ws "${rest}")"
                if [ -z "${tok}" ]; then
                    echo "ERROR: Empty target entry in --target list '${raw_arg}'." >&2
                    exit 1
                fi
                PARSED_TOKENS+=("${tok}")
                break
            fi
        done
    done
fi

if [ "${NON_EMPTY_TARGET_ARG_SEEN}" -eq 0 ] || [ "${#PARSED_TOKENS[@]}" -eq 0 ]; then
    usage
    exit 0
fi

declare -A DEVICE_MAP=()
YUPEI_TARGET="sm8735/xiaomi-yupei"
REQUESTED_YUPEI=0
for tok in "${PARSED_TOKENS[@]}"; do
    if [ "${tok}" = "${YUPEI_TARGET}" ]; then
        REQUESTED_YUPEI=1
    fi
done
if [ "${REQUESTED_YUPEI}" -eq 1 ]; then
    for tok in "${PARSED_TOKENS[@]}"; do
        if [ "${tok}" != "${YUPEI_TARGET}" ] && [ "${tok}" != "ota_module" ]; then
            echo "ERROR: ${YUPEI_TARGET} is an experimental target; it cannot be combined with '${tok}'." >&2
            exit 2
        fi
    done
    if [ "${CLEAN_BUILD}" != 1 ]; then
        echo "ERROR: yupei requires --clean." >&2
        exit 2
    fi
    echo "WARNING: Xiaomi Pad 8 NOSB PABL-FB build (nosb_debug)." >&2
    DEVICE_MAP["${YUPEI_TARGET}"]=1
    export PABL_EXPERIMENTAL_YUPEI=1 GENERATE_UPDATE_JSON=0
fi
if [ "${#AVAILABLE_DEVICES[@]}" -gt 0 ]; then
    for dev in "${AVAILABLE_DEVICES[@]}"; do
        DEVICE_MAP["${dev}"]=1
    done
fi

HAS_ALL=0
HAS_ALL_DEVICES=0
HAS_OTA=0
HAS_SPECIFIC_DEVICE=0
REQUESTED_DEVICES=()
declare -A REQUESTED_DEVICE_SEEN=()
OTHER_WITH_ALL=()
declare -A OTHER_WITH_ALL_SEEN=()

for tok in "${PARSED_TOKENS[@]}"; do
    case "${tok}" in
        all)
            HAS_ALL=1
            ;;
        all_devices)
            HAS_ALL_DEVICES=1
            if [ -z "${OTHER_WITH_ALL_SEEN[${tok}]+x}" ]; then
                OTHER_WITH_ALL+=("${tok}")
                OTHER_WITH_ALL_SEEN["${tok}"]=1
            fi
            ;;
        ota_module)
            HAS_OTA=1
            if [ -z "${OTHER_WITH_ALL_SEEN[${tok}]+x}" ]; then
                OTHER_WITH_ALL+=("${tok}")
                OTHER_WITH_ALL_SEEN["${tok}"]=1
            fi
            ;;
        *)
            if [ -n "${DEVICE_MAP[${tok}]+x}" ]; then
                HAS_SPECIFIC_DEVICE=1
                if [ -z "${REQUESTED_DEVICE_SEEN[${tok}]+x}" ]; then
                    REQUESTED_DEVICES+=("${tok}")
                    REQUESTED_DEVICE_SEEN["${tok}"]=1
                fi
                if [ -z "${OTHER_WITH_ALL_SEEN[${tok}]+x}" ]; then
                    OTHER_WITH_ALL+=("${tok}")
                    OTHER_WITH_ALL_SEEN["${tok}"]=1
                fi
            else
                echo "ERROR: Unknown build target '${tok}'. Run '$(basename "$0") --list-targets' to see available targets." >&2
                exit 1
            fi
            ;;
    esac
done

join_by_comma() {
    local IFS=","
    printf '%s' "$*"
}

if [ "${HAS_ALL}" -eq 1 ] && [ "${#OTHER_WITH_ALL[@]}" -gt 0 ]; then
    echo "ERROR: Conflicting targets: 'all' cannot be combined with any other target ($(join_by_comma "${OTHER_WITH_ALL[@]}")). Use '--target all' alone." >&2
    exit 1
fi

if [ "${HAS_ALL_DEVICES}" -eq 1 ] && [ "${HAS_SPECIFIC_DEVICE}" -eq 1 ]; then
    echo "ERROR: Conflicting targets: 'all_devices' cannot be combined with specific device target(s) ($(join_by_comma "${REQUESTED_DEVICES[@]}")). Use '--target all_devices' (optionally with ',ota_module') instead." >&2
    exit 1
fi

# Flatten targets in execution order: device firmware first, then ota_module.
RESOLVED_TARGETS=()
RESOLVED_KINDS=()

if [ "${HAS_ALL}" -eq 1 ] || [ "${HAS_ALL_DEVICES}" -eq 1 ]; then
    if [ "${#AVAILABLE_DEVICES[@]}" -eq 0 ]; then
        echo "ERROR: No configured devices found under config/devices/." >&2
        exit 1
    fi
    for dev in "${AVAILABLE_DEVICES[@]}"; do
        RESOLVED_TARGETS+=("${dev}")
        RESOLVED_KINDS+=("device")
    done
elif [ "${#REQUESTED_DEVICES[@]}" -gt 0 ]; then
    for dev in "${REQUESTED_DEVICES[@]}"; do
        RESOLVED_TARGETS+=("${dev}")
        RESOLVED_KINDS+=("device")
    done
fi

if [ "${HAS_ALL}" -eq 1 ] || [ "${HAS_OTA}" -eq 1 ]; then
    RESOLVED_TARGETS+=("ota_module")
    RESOLVED_KINDS+=("ota_module")
fi

DEVICE_MODE_LABEL="CLEAN"
DEVICE_MODE_FLAG="--clean"
if [ "${CLEAN_BUILD}" -eq 0 ]; then
    DEVICE_MODE_LABEL="INCREMENTAL"
    DEVICE_MODE_FLAG="--incremental"
fi

if [ "${DRY_RUN}" -eq 1 ]; then
    total="${#RESOLVED_TARGETS[@]}"
    order_w=5
    if [ "${#total}" -gt "${order_w}" ]; then
        order_w="${#total}"
    fi
    order_w=$((order_w + 2))

    target_w=6
    for t in "${RESOLVED_TARGETS[@]}"; do
        if [ "${#t}" -gt "${target_w}" ]; then
            target_w="${#t}"
        fi
    done
    target_w=$((target_w + 2))

    printf "%-${order_w}s%-${target_w}s%s\n" "ORDER" "TARGET" "MODE"
    for i in "${!RESOLVED_TARGETS[@]}"; do
        idx=$((i + 1))
        t="${RESOLVED_TARGETS[$i]}"
        kind="${RESOLVED_KINDS[$i]}"
        if [ "${kind}" = "ota_module" ]; then
            m="CLEAN"
        else
            m="${DEVICE_MODE_LABEL}"
        fi
        printf "%-${order_w}s%-${target_w}s%s\n" "${idx}" "${t}" "${m}"
    done
    exit 0
fi

acquire_build_lock

BUILD_STARTED_AT="$(date -Iseconds)"
RUN_ID="$(date '+%Y%m%d_%H%M%S')_$$"
LOG_DIR="${OUT_DIR}/logs/${RUN_ID}"
mkdir -p "${LOG_DIR}"
write_lock_metadata "initializing" "${BUILD_STARTED_AT}"

TOTAL="${#RESOLVED_TARGETS[@]}"
SUCCEEDED_TARGETS=()
FAILED_TARGETS=()
FAILED_CODES=()
FAILED_LOGS=()

for i in "${!RESOLVED_TARGETS[@]}"; do
    idx=$((i + 1))
    target="${RESOLVED_TARGETS[$i]}"
    kind="${RESOLVED_KINDS[$i]}"
    log_name="${target//\//_}.log"
    log_file="${LOG_DIR}/${log_name}"

    if [ "${kind}" = "ota_module" ]; then
        mode_label="CLEAN"
        cmd=(bash "${REPO_WIN}/android_ota/build_module.sh")
    else
        mode_label="${DEVICE_MODE_LABEL}"
        cmd=(bash "${SCRIPT_DIR}/build_device.sh" --device "${target}" "${DEVICE_MODE_FLAG}")
    fi

    write_lock_metadata "${target} (${idx}/${TOTAL})" "${BUILD_STARTED_AT}"
    echo "[${idx}/${TOTAL}] Building ${target} (${mode_label})..."
    start_ts="$(date +%s)"

    if [ "${QUIET}" -eq 1 ]; then
        set +e
        "${cmd[@]}" >"${log_file}" 2>&1 9>&-
        rc=$?
        set -e
    else
        set +e
        "${cmd[@]}" 2>&1 9>&- | tee "${log_file}" 9>&-
        rc="${PIPESTATUS[0]}"
        set -e
    fi

    elapsed=$(( $(date +%s) - start_ts ))

    if [ "${rc}" -eq 0 ]; then
        SUCCEEDED_TARGETS+=("${target}")
        echo "[OK] ${target} (${mode_label}, ${elapsed}s)"
    else
        FAILED_TARGETS+=("${target}")
        FAILED_CODES+=("${rc}")
        FAILED_LOGS+=("${log_file}")
        echo "[FAIL] ${target} (${mode_label}, exit=${rc}, ${elapsed}s)" >&2
        if [ "${QUIET}" -eq 1 ] && [ -s "${log_file}" ]; then
            echo "Build output for failed target '${target}':" >&2
            tail -n 40 "${log_file}" >&2
        fi
        echo "ERROR: Target '${target}' failed (exit=${rc}). Inspect full log at: ${log_file}" >&2

        if [ "${ERROR_POLICY}" = "fail-fast" ]; then
            echo "Stopping immediately due to --fail-fast policy." >&2
            exit 1
        fi
    fi
done

if [ "${#FAILED_TARGETS[@]}" -gt 0 ]; then
    echo "=== BUILD DISPATCH FAILED (${#SUCCEEDED_TARGETS[@]}/${TOTAL} succeeded, ${#FAILED_TARGETS[@]} failed) ===" >&2
    for i in "${!FAILED_TARGETS[@]}"; do
        echo "  FAILED: ${FAILED_TARGETS[$i]} (exit=${FAILED_CODES[$i]}) -> ${FAILED_LOGS[$i]}" >&2
    done
    exit 1
fi

echo "=== BUILD DISPATCH COMPLETE (${#SUCCEEDED_TARGETS[@]}/${TOTAL} succeeded) ==="
echo "Logs: ${LOG_DIR}"
