#!/bin/bash
# Move upstream/ to a newer commit and see whether the Xbox 360 overlay still fits.
#   update-upstream.sh [ref]     ref defaults to origin/master
# It fetches, checks out the ref in the submodule, rebuilds, and compares the result with docs/BASELINE.txt.
# Nothing is committed: if the result is acceptable, copy build/summary.txt to docs/BASELINE.txt and commit that
# together with the submodule (git add upstream docs/BASELINE.txt). To go back: git submodule update upstream.
set -e
ROOT="$(cd "$(dirname "$0")" && pwd -W)"
ref="${1:-origin/master}"
old="$(git -C "$ROOT/upstream" rev-parse --short HEAD)"
git -C "$ROOT/upstream" fetch --quiet origin
git -C "$ROOT/upstream" checkout --quiet "$ref"
new="$(git -C "$ROOT/upstream" rev-parse --short HEAD)"
echo "upstream: $old -> $new ($(git -C "$ROOT/upstream" rev-list --count "$old...$new") commits)"
echo "== upstream changes to files this overlay depends on"
{ python -I -c "import json,sys; [print(e['unit']) for e in json.load(open(sys.argv[1], encoding='utf-8'))]" "$ROOT/unit-edits.json"
  grep -v '^#' "$ROOT/upstream-headers.txt"
  cut -d'|' -f1 "$ROOT/unit-flags.txt"
  grep -v '^#' "$ROOT/skip-units.txt"
  grep -v '^#' "$ROOT/upstream-sources.txt" | cut -d'|' -f1
  grep -v '^[#!]' "$ROOT/enabled-guards.txt" | cut -d'|' -f1
  echo port/sdk/audio/audio_host.h
  echo port/sdk/audio/port_audio.h
  echo port/sdk/xhv/xhv_host.h
  echo port/sdk/online/lan_host.h
  echo port/sdk/online/lan.h
  echo include/d3d9/device.h
  echo port/probe/fill
  echo metadata
} | sort -u | while read -r p; do
  [ -n "$p" ] || continue
  n="$(git -C "$ROOT/upstream" log --oneline "$old...$new" -- "$p" | wc -l)"
  [ "$n" = 0 ] || echo "  $n commits touch $p"
done
echo "== upstream units added or removed"
git -C "$ROOT/upstream" diff --name-status --diff-filter=ADR "$old" "$new" -- tu | head -40
echo "== rebuild"
if bash "$ROOT/build.sh"; then
  echo "== against docs/BASELINE.txt"
  # the first line (the upstream commit) always differs
  diff "$ROOT/docs/BASELINE.txt" "${X360_BUILD:-$ROOT/build}/summary.txt" || true
else
  echo "update-upstream: the build no longer completes at $new; see the messages above and docs/UPSTREAM.md"
  exit 1
fi
