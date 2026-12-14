#!/bin/bash
# Usage: extract_error_context.sh <docker-build.log>
# Prints a non-empty error context for ::error:: annotation.
# Run 15 failure mode: ERROR-CONTEXT block existed but was empty
# (LocalBuildLogs absent), so annotations carried no cause.
# Fallback chain guarantees literal cause text:
#   1. non-empty ERROR-CONTEXT block
#   2. error-looking lines from the docker log itself
#   3. last 40 lines of the docker log
#   4. explicit "log missing/empty" marker with file state
LOG="${1:-docker-build.log}"
if [ ! -s "$LOG" ]; then
  echo "error context unavailable: $LOG missing or empty ($(ls -l "$LOG" 2>&1))"
  exit 0
fi
CTX=$(sed -n '/ERROR-CONTEXT-BEGIN/,/ERROR-CONTEXT-END/p' "$LOG" \
  | grep -v '^ERROR-CONTEXT-' | grep -v '^[[:space:]]*$' | head -n 40)
if [ -z "$CTX" ]; then
  CTX=$(grep -iE 'error|ruleserror|exception|not found|invalid|missing|failed|fatal' "$LOG" | grep -v '^ERROR-CONTEXT-' | tail -n 30)
fi
if [ -z "$CTX" ]; then
  CTX=$(tail -n 40 "$LOG")
fi
printf '%s\n' "$CTX" | head -c 3500
echo
