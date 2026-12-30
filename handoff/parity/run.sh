#!/bin/bash
# Compare une version du pilotage du gainable à celle qui tourne. 2 cœurs au plus.
#   run.sh <version> <dépôt home_io_control> [options gtest]     PARITY_RECORD=1 réécrit la référence
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
version=$1 tree=$(cd "$2" && pwd)
shift 2
build=${PARITY_BUILD:-${TMPDIR:-/tmp}/zone-parity}
mkdir -p "$build"
docker run --rm --cpus 2 -v "$tree:/tree:ro" -v "$here:/parity" -v "$build:/build" ${PARITY_RECORD:+-e PARITY_RECORD=1} \
  ${PARITY_DEFECT:+-e PARITY_DEFECT=$PARITY_DEFECT} \
  hioc-test bash -c 'make -s -j2 -f /parity/Makefile TREE=/tree VERSION='"$version"' && /build/'"$version"'/parity "$@"' _ "$@"
