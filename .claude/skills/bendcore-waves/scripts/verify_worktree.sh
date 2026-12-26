#!/usr/bin/env bash
# Reviewer check of one agent worktree, run in the background; prints only the summary lines.
# Usage: verify_worktree.sh <worktree dir>
set -u
cd "$1" || exit 1
pwd; git log --oneline -1; git status --short | head -3
for p in $(pgrep -x ninja); do d=$(readlink /proc/$p/cwd); case "$d" in "$PWD"*) echo "ninja still running in $d — wait"; exit 2;; esac; done
cmake --build build-occt -j2 2>&1 | grep -E "FAILED|error:|No space" | head
ctest --test-dir build-occt -j2 -E 'wasm|performance|stress|fuzz' 2>&1 | grep -E "tests passed|\(Failed\)|Not Run" | head
bash scripts/check_no_stubs.sh | tail -1
df -h / | tail -1
