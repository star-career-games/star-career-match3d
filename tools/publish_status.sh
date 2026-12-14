#!/bin/bash
# Usage: publish_status.sh <status-file> <run-id>
# Publishes STATUS.md to build-status branch via git plumbing.
# Run 15 failure mode: publish step exit 255 with no visible reason.
# Every step here captures output; any failure emits a literal
# ::error:: annotation with the failing step and its output tail,
# and push is retried. Never fails silently.
STATUS_FILE="${1:-build-result.txt}"
RUN_ID="${2:-unknown}"
TMP_STATUS=$(mktemp)
if [ -s "$STATUS_FILE" ]; then
  cp "$STATUS_FILE" "$TMP_STATUS"
else
  echo "no result file run $RUN_ID" > "$TMP_STATUS"
fi
git config user.name "build-bot" 2>/dev/null || true
git config user.email "build@localhost" 2>/dev/null || true
sudo chown -R "$(id -un)" "$PWD/.git" 2>/dev/null || true

step() {
  local name="$1"; shift
  local out
  out=$("$@" 2>&1)
  local code=$?
  if [ "$code" -ne 0 ]; then
    echo "::error::status publish failed at $name (exit $code): $(printf '%s' "$out" | tail -n 5 | tr '\n' ' ' | head -c 800)"
    return "$code"
  fi
  printf '%s' "$out"
}

BLOB=$(step hash-object git hash-object -w "$TMP_STATUS") || exit 1
TREE=$(printf '100644 blob %s\tSTATUS.md\n' "$BLOB" | step mktree git mktree) || exit 1
COMMIT=$(step commit-tree git commit-tree "$TREE" -m "android inject status run $RUN_ID") || exit 1

attempt=1
while [ "$attempt" -le 3 ]; do
  PUSH_OUT=$(git push -f origin "$COMMIT:refs/heads/build-status" 2>&1)
  code=$?
  if [ "$code" -eq 0 ]; then
    echo "status published run $RUN_ID (attempt $attempt)"
    exit 0
  fi
  echo "push attempt $attempt failed exit $code: $(printf '%s' "$PUSH_OUT" | tail -n 3 | tr '\n' ' ')"
  attempt=$((attempt + 1))
  sleep 5
done
echo "::error::status publish failed at push after 3 attempts (exit $code): $(printf '%s' "$PUSH_OUT" | tail -n 5 | tr '\n' ' ' | head -c 800)"
exit 1
