#!/usr/bin/env bash
# Build ff7-recomp-nx for Switch 1 (libnx): tools/nx/build_nx.sh --console switch1 (its header has the details).
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
exec bash "$ROOT/tools/nx/build_nx.sh" --console switch1 "$@"
