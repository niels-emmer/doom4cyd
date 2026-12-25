#!/bin/sh
# Run GbaWadUtil from the Docker image (macOS dev). Arguments are host paths; every directory
# holding an input or output file is mounted into the container at /work-<n> and the paths in
# the arguments are rewritten.
#
#   tools/gbawadutil/run-docker.sh -in path/to/DOOM1.WAD -out path/to/out.wad
set -eu
IMG=${GBAWADUTIL_IMAGE:-doom4cyd-gbawadutil}

out_args=""
i=0
add_mount() {
    d=$1
    case " $mounted " in *" $d "*) return 0 ;; esac
    mounted="$mounted $d "
    i=$((i + 1))
    name=$(printf '%s' "$d" | tr '/' '_')
    mounts="$mounts -v $d:/work$name"
    lastname=$name
}
mounted=""
mounts=""
add_arg() {
    # Translate an argument of the form -in PATH / -out PATH.
    opt=$1
    p=$2
    dir=$(cd "$(dirname "$p")" && pwd)
    base=$(basename "$p")
    add_mount "$dir"
    out_args="$out_args $opt /work$lastname/$base"
}
while [ $# -gt 0 ]; do
    case "$1" in
        -in|-out) add_arg "$1" "$2"; shift 2 ;;
        *) out_args="$out_args $1"; shift ;;
    esac
done

# shellcheck disable=SC2086
exec docker run --rm $mounts "$IMG" $out_args
