#!/usr/bin/env bash
set -uo pipefail

usage() {
    cat >&2 <<'EOF'
Usage:
  run_mpi_resilient.sh --checkpoint FILE --hostfile FILE --ranks N
      [--ssh-key FILE] [--checkpoint-interval N] [--max-restarts N]
      [--resume-existing] -- MPIRUN [MPI_OPTIONS...] -- EXECUTABLE [APP_OPTIONS...]

The script probes hostfile entries over SSH, excludes unreachable hosts, and
restarts a failed MPI job from the latest application checkpoint. It adds
--checkpoint, --checkpoint-interval, and (on restart) --resume to the app.
EOF
}

checkpoint=""
hostfile=""
requested_ranks=""
ssh_key=""
checkpoint_interval=5
max_restarts=3
resume_existing=0

while (($#)); do
    case "$1" in
        --checkpoint)
            (($# >= 2)) || { usage; exit 2; }
            checkpoint=$2
            shift 2
            ;;
        --hostfile)
            (($# >= 2)) || { usage; exit 2; }
            hostfile=$2
            shift 2
            ;;
        --ranks)
            (($# >= 2)) || { usage; exit 2; }
            requested_ranks=$2
            shift 2
            ;;
        --ssh-key)
            (($# >= 2)) || { usage; exit 2; }
            ssh_key=$2
            shift 2
            ;;
        --checkpoint-interval)
            (($# >= 2)) || { usage; exit 2; }
            checkpoint_interval=$2
            shift 2
            ;;
        --max-restarts)
            (($# >= 2)) || { usage; exit 2; }
            max_restarts=$2
            shift 2
            ;;
        --resume-existing)
            resume_existing=1
            shift
            ;;
        --)
            shift
            break
            ;;
        *)
            usage
            exit 2
            ;;
    esac
done

if [[ -z "$checkpoint" || -z "$hostfile" || -z "$requested_ranks" ||
      ! "$requested_ranks" =~ ^[1-9][0-9]*$ ||
      ! "$checkpoint_interval" =~ ^[1-9][0-9]*$ ||
      ! "$max_restarts" =~ ^(0|[1-9][0-9]*)$ ||
      ! -r "$hostfile" || $# -lt 3 ]]; then
    usage
    exit 2
fi

if ((checkpoint_interval > 100)); then
    echo "Checkpoint interval must be between one and one hundred." >&2
    exit 2
fi

if (($# < 2)); then
    usage
    exit 2
fi

launcher=()
while (($#)) && [[ "$1" != "--" ]]; do
    launcher+=("$1")
    shift
done
if (($# == 0)); then
    usage
    exit 2
fi
shift
application=("$@")
if ((${#launcher[@]} == 0 || ${#application[@]} == 0)); then
    usage
    exit 2
fi

if [[ "${launcher[0]##*/}" != "mpirun" && "${launcher[0]##*/}" != "mpiexec" ]]; then
    echo "Expected mpirun or mpiexec as the launcher." >&2
    exit 2
fi

for argument in "${launcher[@]}"; do
    if [[ "$argument" == "-np" || "$argument" == "-n" ||
          "$argument" == "--np" || "$argument" == "--hostfile" ||
          "$argument" == "--machinefile" ]]; then
        echo "Pass rank count and hostfile using the supervisor options, not MPI_OPTIONS." >&2
        exit 2
    fi
done

if [[ -e "$checkpoint" && $resume_existing -eq 0 ]]; then
    echo "Checkpoint already exists. Use a new path or specify --resume-existing." >&2
    exit 2
fi
if [[ $resume_existing -eq 1 && ! -f "$checkpoint" ]]; then
    echo "Cannot resume: checkpoint does not exist: $checkpoint" >&2
    exit 2
fi

ssh_options=(-o BatchMode=yes -o ConnectTimeout=5 -o StrictHostKeyChecking=accept-new)
if [[ -n "$ssh_key" ]]; then
    ssh_options+=(-i "$ssh_key")
fi

restart_count=0
while true; do
    active_hostfile=$(mktemp)
    active_slots=0
    while IFS= read -r line || [[ -n "$line" ]]; do
        line=${line%%#*}
        read -r host remainder <<< "$line"
        [[ -n "${host:-}" ]] || continue

        slots=1
        for token in ${remainder:-}; do
            if [[ "$token" =~ ^slots=([1-9][0-9]*)$ ]]; then
                slots=${BASH_REMATCH[1]}
            fi
        done

        if ssh "${ssh_options[@]}" "$host" true </dev/null >/dev/null 2>&1; then
            printf '%s slots=%s\n' "$host" "$slots" >> "$active_hostfile"
            active_slots=$((active_slots + slots))
        else
            echo "Supervisor: excluding unreachable host $host." >&2
        fi
    done < "$hostfile"

    if ((active_slots == 0)); then
        rm -f "$active_hostfile"
        echo "Supervisor: no reachable hosts remain." >&2
        exit 2
    fi

    active_ranks=$requested_ranks
    if ((active_ranks > active_slots)); then
        active_ranks=$active_slots
        echo "Supervisor: scaling MPI ranks down to $active_ranks reachable slots." >&2
    fi

    application_args=(--checkpoint "$checkpoint" --checkpoint-interval "$checkpoint_interval")
    if [[ -f "$checkpoint" ]]; then
        application_args+=(--resume)
    fi

    echo "Supervisor: starting attempt $((restart_count + 1)) with $active_ranks ranks." >&2
    "${launcher[@]}" --hostfile "$active_hostfile" -np "$active_ranks" \
        "${application[@]}" "${application_args[@]}"
    status=$?
    rm -f "$active_hostfile"

    if ((status == 0)); then
        echo "Supervisor: MPI job completed successfully." >&2
        exit 0
    fi
    if ((restart_count >= max_restarts)); then
        echo "Supervisor: restart limit ($max_restarts) reached; last exit status was $status." >&2
        exit "$status"
    fi

    restart_count=$((restart_count + 1))
    echo "Supervisor: MPI job exited with status $status; retrying from the latest checkpoint." >&2
    sleep "$restart_count"
done
