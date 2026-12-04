#!/bin/bash
# Runs one NBody --check simulation for as long as the machine allows, in resumable segments.
#
#   tools/longrun.sh RUN_DIR SEGMENT_SECONDS SEGMENTS [COMMIT] -- <NBody --check options>
#
# Each segment runs NBody under `timeout`; NBody checkpoints atomically at every measurement and
# resumes from RUN_DIR/state.ck, so a segment that is killed (or a crash, or a new machine) loses at
# most one measurement interval. With COMMIT=commit, RUN_DIR (CSV, log, checkpoint, thinned
# snapshots) is committed and pushed after every segment, so the run survives the machine itself.
set -u
RUN_DIR=$(realpath -m "$1"); SEGMENT=$2; SEGMENTS=$3; COMMIT=${4:-}
shift 3; [ "${1:-}" = commit ] && shift; [ "${1:-}" = -- ] && shift
REPO=$(cd "$(dirname "$0")/.." && pwd)
BIN=${NBODY_BIN:-$REPO/build/NBody}
SNAP_WORK=$RUN_DIR/.snapshots   # every snapshot; not committed
mkdir -p "$RUN_DIR/snapshots" "$SNAP_WORK"
printf '.snapshots/\nstate.ck.*\n' > "$RUN_DIR/.gitignore"   # all snapshots; QSaveFile's temporary file

for ((s = 1; s <= SEGMENTS; ++s)); do
    echo "=== segment $s/$SEGMENTS $(date -u +%FT%TZ)" >> "$RUN_DIR/log.txt"
    xvfb-run -a timeout --signal=TERM "$SEGMENT" "$BIN" --check "$@" \
        --checkpoint "$RUN_DIR/state.ck" --csv "$RUN_DIR/run.csv" --snapshots "$SNAP_WORK" >> "$RUN_DIR/log.txt" 2>&1
    status=$?
    echo "=== segment $s ended with status $status" >> "$RUN_DIR/log.txt"
    # Keep the newest snapshot of the segment (gzip, a few hundred KB).
    latest=$(ls "$SNAP_WORK" 2>/dev/null | sort | tail -1)
    [ -n "$latest" ] && gzip -c "$SNAP_WORK/$latest" > "$RUN_DIR/snapshots/$latest.gz"
    if [ "$COMMIT" = commit ]; then
        step=$(tail -1 "$RUN_DIR/run.csv" | cut -d, -f2)
        (cd "$REPO" && git add -- "$RUN_DIR" && \
            git commit -q -m "Long run $(basename "$RUN_DIR"): step $step" -m "Checkpoint, measurements and snapshots, saved by tools/longrun.sh." \
                -m "${LONGRUN_TRAILERS:-}" -- "$RUN_DIR" && \
            for i in 1 2 3 4; do git push -q -u origin HEAD && break; sleep $((2 ** i)); done) >> "$RUN_DIR/log.txt" 2>&1
    fi
    [ $status -eq 0 ] && break     # reached --steps
    [ $status -ne 124 ] && sleep 5 # crashed: retry from the checkpoint
done
