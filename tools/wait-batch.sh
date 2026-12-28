# SPDX-License-Identifier: MIT
# A bare wait succeeds even if a compiler or benchmark failed. Reap the whole batch before returning.
pids=
wait_batch() {
    failed=0
    for pid in $pids; do
        wait "$pid" || failed=1
    done
    pids=
    return "$failed"
}
