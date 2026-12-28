#!/bin/sh
# SPDX-License-Identifier: MIT
#
# Both test programs with the address and undefined-behaviour sanitizers, and the two-thread test with the thread
# sanitizer (without address randomisation, which it cannot always handle). For Linux with GCC or Clang (on macOS 26 the address and thread sanitizers do not start).
# OUT is where it builds (default build-sanitize).
set -eu
cd "$(dirname "$0")/.."
. ./tools/wait-batch.sh
ulimit -c 0
out=${OUT:-build-sanitize}
mkdir -p "$out"
version=$(awk '$1 == "project(Spirals" && $2 == "VERSION" {print $3}' CMakeLists.txt)
: "${version:?Missing Spirals version in CMakeLists.txt}"
flags="-std=c++17 -O1 -g -fPIC -ffp-contract=off -fvisibility=hidden -Isrc -isystem external/clap/include -Iexternal/sp16plugins -DSPIRALS_VERSION=\"$version\""
build() {
    kind=$1
    shift
    n=0
    objects=
    for f in src/dsp/*.cpp src/*.cpp; do
        object=$out/$kind-$(basename "$f" .cpp).o
        objects="$objects $object"
        ${CXX:-c++} $flags "$@" -c "$f" -o "$object" &
        pids="$pids $!"
        n=$((n + 1))
        [ $((n % 4)) -ne 0 ] || wait_batch
    done
    ${CXX:-c++} $flags "$@" -c tests/dsp_test.cpp -o "$out/$kind-dsp_test.o" &
    pids="$pids $!"
    ${CXX:-c++} $flags "$@" -c tests/plugin_test.cpp -o "$out/$kind-plugin_test.o" &
    pids="$pids $!"
    wait_batch
    dsp=
    for f in src/dsp/*.cpp src/canvas.cpp; do dsp="$dsp $out/$kind-$(basename "$f" .cpp).o"; done
    ${CXX:-c++} "$@" -shared $objects -o "$out/$kind.clap"
    ${CXX:-c++} "$@" "$out/$kind-dsp_test.o" $dsp -o "$out/$kind-dsp"
    ${CXX:-c++} "$@" "$out/$kind-plugin_test.o" -ldl -lpthread -o "$out/$kind-plugin"
}
build address -fsanitize=address,undefined -fno-sanitize-recover=undefined
build thread -fsanitize=thread
export UBSAN_OPTIONS=print_stacktrace=1 ASAN_OPTIONS=detect_leaks=1
rm -rf "$out/parts"
mkdir -p "$out/parts"
export out
{
    echo "thread 1 1"
    for i in 1 2 3 4 5 6 7 8; do echo "plugin $i 8"; done
    for i in 1 2 3; do echo "dsp $i 3"; done
    for i in 1 2 3 4; do echo "lock $i 4"; echo "legacy $i 4"; done
} > "$out/parts/list"
xargs -P "${JOBS:-4}" -L 1 sh -c '
    status=0
    case $1 in
    dsp) "$out/address-dsp" --part "$2" "$3" ;;
    plugin) "$out/address-plugin" "$out/address.clap" --part "$2" "$3" ;;
    lock) "$out/address-plugin" "$out/address.clap" --lock tests/lock-v2.txt --part "$2" "$3" ;;
    legacy) "$out/address-plugin" "$out/address.clap" --legacy-lock tests/lock-v2.txt --part "$2" "$3" ;;
    thread) setarch "$(uname -m)" -R "$out/thread-plugin" "$out/thread.clap" --threads 2500 ;;
    esac > "$out/parts/$1-$2.txt" 2>&1 || status=$?
    echo "$status" > "$out/parts/$1-$2.status"' part < "$out/parts/list"
bad=0
for kind in dsp plugin lock legacy thread; do
    cat "$out"/parts/$kind-*.txt | grep -E "FAIL|Assert|runtime error|WARNING|ERROR|SUMMARY" | sort | uniq -c | head -20 || true
    cat "$out"/parts/$kind-*.txt | awk -v kind=$kind '/ checks, .* failed$/ { c += $1; f += $3; n++ } END { printf "%s: %d checks, %d failed, in %d parts\n", kind, c, f, n }'
done
# Every part must have come to its end, and well.
while read -r kind piece pieces; do
    status=$(cat "$out/parts/$kind-$piece.status" 2>/dev/null || echo missing)
    [ "$status" = 0 ] || { echo "$kind part $piece of $pieces ended with $status"; bad=1; }
done < "$out/parts/list"
exit "$bad"
