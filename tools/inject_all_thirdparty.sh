#!/bin/bash
# Root-cause injection: restore EVERY Engine/Source/ThirdParty directory
# missing from the dev-slim image, not just Android-conditioned ones.
# Run history proved stripped modules surface one per build round
# (GoogleGameSDK -> libGPUCounters -> UElibJPG, a generic module), so
# the inventory is now mechanical: enumerate all directories in the
# public source tree, diff against the image, restore only the topmost
# missing subtrees (plus root-level files) at build time via a blobless
# sparse checkout. Nothing is committed to this repo (Epic EULA).
# Android-only dirs outside ThirdParty keep their sentinel checks.
# NOTE version skew: image is dev-slim-5.6.1, public source ref is 5.9;
# dirs that only exist in 5.9 get restored too (harmless: unreferenced
# module definitions are not compiled), and the image version is
# printed so any incompatibility is visible in the log.
set -u
UE="${UE:-/home/ue4/UnrealEngine}"
TP="$UE/Engine/Source/ThirdParty"
REF="${UE_REF:-5.9}"
REPO_URL="${UE_REPO_URL:-https://github.com/UnrealEngine/UnrealEngine.git}"
echo "PHASE: inject-all-thirdparty"
echo "engine version in image:"
cat "$UE/Engine/Build/Build.version" 2>/dev/null || echo "  (no Build.version)"
echo "restore ref: $REF"

EXTRA_PATHS="
Source/Runtime/Android:Source/Runtime/Android/AudioMixerAndroid/AudioMixerAndroid.Build.cs
Source/Runtime/Advertising/Android:Source/Runtime/Advertising/Android/AndroidAdvertising/AndroidAdvertising.Build.cs
Source/Runtime/AudioCaptureImplementations/Android:Source/Runtime/AudioCaptureImplementations/Android/AudioCaptureAndroid/AudioCaptureAndroid.Build.cs
Source/Developer/Android:Source/Developer/Android/AndroidTargetPlatform/AndroidTargetPlatform.Build.cs
Source/Programs/AutomationTool/Android:Source/Programs/AutomationTool/Android/AndroidPlatform.Automation.cs
Build/Android:Build/Android/Java/custom_rules.xml
"

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
git clone --quiet --depth 1 --branch "$REF" --filter=blob:none --sparse \
  "$REPO_URL" "$TMP/ue" || { echo "ERROR: sparse clone failed"; exit 22; }

# Pre-check: diff source ThirdParty tree against the image.
# Topmost missing dirs only (a missing parent covers its children).
git -C "$TMP/ue" ls-tree -r -d --name-only HEAD -- Engine/Source/ThirdParty \
  > "$TMP/src-dirs.txt" || { echo "ERROR: ls-tree failed"; exit 23; }
# Arrays, not space-joined strings: real paths contain spaces
# (DotNetZip/BZip2 CF, Intel ISPCTexComp/ISPC Texture Compressor),
# and word-splitting them silently broke restore in run 49345903931.
missing=()
present=0; total=0
while IFS= read -r d; do
  total=$((total+1))
  if [ -d "$UE/$d" ]; then present=$((present+1)); continue; fi
  # skip if any queued ancestor covers this dir
  covered=0
  for q in ${missing[@]+"${missing[@]}"}; do case "$d" in "$q"/*) covered=1;; esac; done
  [ "$covered" = 1 ] && continue
  missing+=("$d")
done < "$TMP/src-dirs.txt"
# Root-level files under ThirdParty (-z + tab split: names may
# contain spaces, so field-splitting ls-tree output is unsafe)
root_files=()
while IFS= read -r -d '' entry; do
  meta="${entry%%$'\t'*}"; f="${entry#*$'\t'}"
  case "$meta" in *" blob "*) ;; *) continue;; esac
  [ -f "$UE/$f" ] || root_files+=("$f")
done < <(git -C "$TMP/ue" ls-tree -z HEAD -- Engine/Source/ThirdParty/)

# File-level inventory: run 49349406151 proved a stripped
# *.Build.cs inside a PRESENT dir (GoogleGameSDK) is invisible to
# dir-only diff. Enumerate every module definition file too.
git -C "$TMP/ue" ls-tree -r -z --name-only HEAD -- Engine/Source/ThirdParty \
  > "$TMP/src-files.txt" || { echo "ERROR: ls-tree files failed"; exit 23; }
missing_files=(); files_total=0; files_present=0
while IFS= read -r -d '' f; do
  case "$f" in *.Build.cs) ;; *) continue;; esac
  files_total=$((files_total+1))
  if [ -f "$UE/$f" ]; then files_present=$((files_present+1)); continue; fi
  covered=0
  for q in ${missing[@]+"${missing[@]}"}; do case "$f" in "$q"/*) covered=1;; esac; done
  [ "$covered" = 1 ] && continue
  missing_files+=("$f")
done < "$TMP/src-files.txt"

for entry in $EXTRA_PATHS; do
  dir="${entry%%:*}"; sentinel="${entry#*:}"
  if [ -f "$UE/Engine/$sentinel" ]; then echo "path $dir: PRESENT"
  else echo "path $dir: MISSING"; missing+=("Engine/$dir"); fi
done

echo "thirdparty dirs in source: $total, present in image: $present"
echo "thirdparty Build.cs in source: $files_total, present in image: $files_present"
printf 'missing subtree: %s\n' ${missing[@]+"${missing[@]}"}
printf 'missing root file: %s\n' ${root_files[@]+"${root_files[@]}"}
printf 'missing Build.cs: %s\n' ${missing_files[@]+"${missing_files[@]}"}
if [ "${#missing[@]}" = 0 ] && [ "${#root_files[@]}" = 0 ] && [ "${#missing_files[@]}" = 0 ]; then
  echo "nothing missing, no injection needed"
  echo "PHASE: inject-all-thirdparty-done"; exit 0
fi

# Non-cone patterns so only missing subtrees' blobs download, not the
# whole 1.5GB ThirdParty tree.
patterns=()
for p in ${missing[@]+"${missing[@]}"}; do patterns+=("/$p/"); done
for f in ${root_files[@]+"${root_files[@]}"}; do patterns+=("/$f"); done
for f in ${missing_files[@]+"${missing_files[@]}"}; do patterns+=("/$f"); done
git -C "$TMP/ue" sparse-checkout set --no-cone "${patterns[@]}" \
  || { echo "ERROR: sparse-checkout failed"; exit 24; }
for p in ${missing[@]+"${missing[@]}"}; do
  if [ ! -d "$TMP/ue/$p" ]; then
    echo "WARN: $p absent from source ref too, skipping"; continue
  fi
  mkdir -p "$UE/$p"
  cp -a "$TMP/ue/$p/." "$UE/$p/" || { echo "ERROR: copy $p failed"; exit 25; }
  echo "restored $p ($(du -sh "$UE/$p" | cut -f1))"
done
for f in ${root_files[@]+"${root_files[@]}"}; do
  cp -a "$TMP/ue/$f" "$UE/$f" || { echo "ERROR: copy $f failed"; exit 25; }
  echo "restored $f"
done
for f in ${missing_files[@]+"${missing_files[@]}"}; do
  mkdir -p "$UE/$(dirname "$f")"
  cp -a "$TMP/ue/$f" "$UE/$f" || { echo "ERROR: copy $f failed"; exit 25; }
  echo "restored $f"
done
echo "thirdparty size in image now: $(du -sh "$TP" | cut -f1)"

# Post-check: every source dir must now exist in the image.
fail=0
while IFS= read -r d; do
  [ -d "$UE/$d" ] || { echo "post STILL MISSING: $d"; fail=1; }
done < "$TMP/src-dirs.txt"
while IFS= read -r -d '' f; do
  case "$f" in *.Build.cs) ;; *) continue;; esac
  [ -f "$UE/$f" ] || { echo "post STILL MISSING FILE: $f"; fail=1; }
done < "$TMP/src-files.txt"
for entry in $EXTRA_PATHS; do
  dir="${entry%%:*}"; sentinel="${entry#*:}"
  if [ -f "$UE/Engine/$sentinel" ]; then echo "post $dir: PRESENT"
  elif git -C "$TMP/ue" cat-file -e "HEAD:Engine/$sentinel" 2>/dev/null; then
    echo "post STILL MISSING: $dir"; fail=1
  else echo "post $dir: absent from source ref too (warn)"; fi
done
[ "$fail" = 0 ] || { echo "ERROR: injection incomplete"; exit 26; }
echo "post-check: all source ThirdParty dirs and Build.cs files present"
echo "PHASE: inject-all-thirdparty-done"
