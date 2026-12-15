#!/bin/bash
# Star Career Match3D — full UE 5.9 source build on a 16-vCPU external runner
# (Blacksmith / Avrea). Manual dispatch only; see ue59-source-build.yml.
# Design goals: complete build in ONE job (source -> Setup -> project files
# -> Editor -> Android cook/package -> APK artifact), strict preflight so
# free minutes are never burned on a doomed run, hard stage timeouts, and
# error context always printed (annotations) on failure.
set -u
STAGE="preflight"
START_TS=$(date +%s)
REPO="${GITHUB_WORKSPACE:-$(cd "$(dirname "$0")/.." && pwd)}"
# Repo layout differs: in CI the match3d contents are repo root.
if [ -d "$REPO/StarCareerMatch3D" ]; then PROJ="$REPO/StarCareerMatch3D/StarCareerMatch3D.uproject";
else PROJ="$REPO/StarCareerMatch3D.uproject"; fi
UE="${UE_DIR:-$HOME/UE59}"
OUT="${OUT_DIR:-$HOME/out}"
LOG="${BUILD_LOG:-/tmp/ue59-build.log}"
# LOGGING-BEGIN
# Failure annotations must survive a FAST exit. The old
# `exec > >(tee -a "$LOG")` process substitution is asynchronous: on a
# quick failure the shell exited before tee drained the pipe, so the
# ::error::FAILED line was swallowed and only the runner's generic
# "exit code 1" annotation reached the API (Avrea run 49364263950, 18s).
# Fix: keep the runner's real stdout/stderr on fd 3/4, write the failure
# annotation DIRECTLY to fd 3 (bypassing tee, unconditional, before any
# other exit work), run tee from a FIFO with a known PID so it can be
# drained-and-waited (bounded) before exit, and trap EXIT so ANY nonzero
# exit annotates even without an explicit fail() call.
exec 3>&1 4>&2
ANNOTATED=0
STAGE_ANNOTATED=0
ERROR_ANNOTATED=0
STAGE_LOG_OFFSET=0
TEE_PID=""
FIFO=""
elapsed() { echo $(( ($(date +%s) - START_TS) / 60 )); }
stage() {
  STAGE="$1"
  STAGE_LOG_OFFSET=$(wc -l < "$LOG" 2>/dev/null || echo 0)
  echo "=== STAGE $STAGE at +$(elapsed)m $(date -u +%FT%TZ) ==="
  df -h / | tail -1
}
# Job logs need auth via the public API, so on ANY stage failure the tail
# of that stage's own output goes into a ::error:: annotation (visible via
# API), same pattern as APT-FAIL. Avrea run 49364894348 passed apt and
# died inside android-sdk with only "process exited rc=1" visible.
# A tail alone is NOT enough for compile stages: Avrea run 49366928588
# reached [7545/7547] in editor-build and failed OtherCompilationError,
# but the literal compiler/linker error sat far above the 40-line tail.
# So first grep the WHOLE stage slice for error-pattern lines (compiler,
# linker, UBT/UAT, OOM/killed) and emit them as ERROR-LINES annotations,
# chunked at 6000 chars so no single annotation is truncated away.
annotate_error_lines() { # idempotent; call AFTER flush_log
  [ "$ERROR_ANNOTATED" -eq 0 ] || return 0
  ERROR_ANNOTATED=1
  local matches chunk part=1
  matches=$(tail -n +"$(( STAGE_LOG_OFFSET + 1 ))" "$LOG" 2>/dev/null \
    | grep -a -n -i -E 'error:|fatal error|undefined reference|undefined symbol|collect2:|ld\.lld:|ld: error|cannot find -l|OtherCompilationError|Result: Failed|BUILD FAILED|FAILED:|ninja: build stopped|No such file or directory|Permission denied|out of memory|Killed|Segmentation fault|Unhandled exception|ERROR:' \
    | tail -n 100 | tail -c 18000 || true)
  [ -n "$matches" ] || matches="(no error-pattern lines in stage log)"
  while [ -n "$matches" ]; do
    chunk=${matches:0:6000}; matches=${matches:6000}
    chunk=${chunk//%/%25}; chunk=${chunk//$'\r'/%0D}
    chunk=${chunk//$'\n'/%0A}
    printf '::error::ERROR-LINES stage=%s part=%s:%%0A%s\n' \
      "$STAGE" "$part" "$chunk" >&3
    part=$((part + 1))
  done
}
annotate_stage_tail() { # idempotent; call AFTER flush_log so $LOG is complete
  [ "$STAGE_ANNOTATED" -eq 0 ] || return 0
  STAGE_ANNOTATED=1
  annotate_error_lines
  local tail_txt
  tail_txt=$(tail -n +"$(( STAGE_LOG_OFFSET + 1 ))" "$LOG" 2>/dev/null | tail -n 40 | tail -c 6000)
  [ -n "$tail_txt" ] || tail_txt=$(tail -n 40 "$LOG" 2>/dev/null | tail -c 6000)
  [ -n "$tail_txt" ] || tail_txt="(stage log empty)"
  tail_txt=${tail_txt//%/%25}; tail_txt=${tail_txt//$'\r'/%0D}
  tail_txt=${tail_txt//$'\n'/%0A}
  printf '::error::STAGE-FAIL stage=%s tail:%%0A%s\n' "$STAGE" "$tail_txt" >&3
}
flush_log() {
  # Restore real fds (closes the FIFO write end -> tee sees EOF after
  # draining), then wait bounded for tee so $LOG is complete on disk.
  exec 1>&3 2>&4
  if [ -n "$TEE_PID" ]; then
    local i=0
    while kill -0 "$TEE_PID" 2>/dev/null && [ "$i" -lt 50 ]; do
      sleep 0.1; i=$((i + 1))
    done
    kill "$TEE_PID" 2>/dev/null || true
    wait "$TEE_PID" 2>/dev/null || true
    TEE_PID=""
  fi
  [ -n "$FIFO" ] && rm -f "$FIFO"
  FIFO=""
}
annotate_fail() { # $1 = reason, $2 = exit code (default 1); idempotent
  [ "$ANNOTATED" -eq 0 ] || return 0
  ANNOTATED=1
  local reason="$1" line
  reason=${reason//%/%25}; reason=${reason//$'\r'/%0D}; reason=${reason//$'\n'/%0A}
  line="::error::FAILED stage=$STAGE elapsed=$(elapsed)m exit_code=${2:-1} reason=$reason"
  printf '%s\n' "$line" >&3
  # Best-effort copy into the tee'd log too; the fd-3 copy above is the
  # one that must reach the runner, so never let this copy kill us.
  ( trap '' PIPE; printf '%s\n' "$line" ) 2>/dev/null || true
}
on_exit() {
  local rc=$?
  trap - EXIT ERR INT TERM
  [ "$rc" -eq 0 ] || annotate_fail "process exited rc=$rc (no explicit fail call)" "$rc"
  flush_log
  [ "$rc" -eq 0 ] || annotate_stage_tail
  exit "$rc"
}
fail() {
  trap - ERR
  annotate_fail "$1" 1
  flush_log
  annotate_stage_tail
  { echo "ERROR-CONTEXT-BEGIN"; tail -n 60 "$LOG" 2>/dev/null; echo "ERROR-CONTEXT-END"; } >&3
  exit 1
}
mkdir -p "$OUT" "$(dirname "$LOG")"
FIFO="$(mktemp -u /tmp/ue59-log-fifo.XXXXXX)"
if mkfifo "$FIFO" 2>/dev/null; then
  tee -a "$LOG" < "$FIFO" >&3 &
  TEE_PID=$!
  exec > "$FIFO" 2>&1
else
  FIFO=""
  echo "warning: log FIFO unavailable, continuing without tee" >&4
fi
trap on_exit EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
trap 'fail "unexpected error line $LINENO"' ERR
# -E (errtrace): ERR trap inherited inside functions/subshells, so a
# failure inside apt_* helpers annotates instead of dying silently.
set -eE
# LOGGING-END

# ---------- Preflight: refuse small machines before spending minutes ------
stage preflight
CORES=$(nproc); RAM_GB=$(free -g | awk '/Mem:/{print $2}')
AVAIL_GB=$(df -BG / | tail -1 | awk '{gsub("G","",$4); print $4}')
echo "cores=$CORES ram=${RAM_GB}GB avail=${AVAIL_GB}GB repo=$REPO proj=$PROJ"
[ "$CORES" -ge 12 ] || fail "need >=12 cores (16 expected), got $CORES"
[ "$RAM_GB" -ge 50 ] || fail "need >=50GB RAM, got ${RAM_GB}GB"
[ "$AVAIL_GB" -ge 250 ] || fail "need >=250GB free disk, got ${AVAIL_GB}GB"
[ -f "$PROJ" ] || fail "uproject not found: $PROJ"
curl -sfI https://codeload.github.com/UnrealEngine/UnrealEngine/zip/refs/heads/5.9 >/dev/null \
  || fail "UE 5.9 source archive unreachable"
echo "preflight OK"
# Cache diagnostics: the workflow restores Intermediate BEFORE this
# script downloads the UE source, so restored editor objects already
# sit under $UE here. Print their size so a no-op cache is visible in
# the log instead of silently costing a full 42m recompile.
CACHE_RESTORED=0
if [ -d "$UE/Engine/Intermediate/Build/Linux" ]; then
  CACHE_RESTORED=1
  echo "cache: restored Linux editor intermediate present:"
  du -sh "$UE/Engine/Intermediate/Build/Linux" 2>/dev/null || true
else
  echo "cache: NO restored Linux editor intermediate (full editor compile expected)"
fi

# ---------- System packages ----------
stage apt
export DEBIAN_FRONTEND=noninteractive
. /etc/os-release 2>/dev/null || true
echo "os=${PRETTY_NAME:-unknown} version_id=${VERSION_ID:-unknown}"
# APT-HELPERS-BEGIN
# Job logs need auth via the public API, so on any apt failure the tail of
# apt's own output goes into a ::error:: annotation (visible via API).
APT_LOG=/tmp/apt-install.log; : > "$APT_LOG"
apt_annotate_tail() { # $1 = label, $2 = log line offset (optional)
  local tail_txt
  if [ -n "${2:-}" ]; then
    tail_txt=$(tail -n +"$(( $2 + 1 ))" "$APT_LOG" 2>/dev/null | tail -n 40 | tail -c 6000)
  else
    tail_txt=$(tail -n 40 "$APT_LOG" 2>/dev/null | tail -c 6000)
  fi
  [ -n "$tail_txt" ] || tail_txt="(apt log empty)"
  tail_txt=${tail_txt//%/%25}; tail_txt=${tail_txt//$'\r'/%0D}
  tail_txt=${tail_txt//$'\n'/%0A}
  echo "::error::APT-FAIL $1 tail:%0A$tail_txt"
}
apt_run() { # run apt command, log output, annotate tail on failure
  local label="$1"; shift
  echo "+ $*"
  local before; before=$(wc -l < "$APT_LOG")
  set +e; sudo "$@" >>"$APT_LOG" 2>&1; local rc=$?; set -e
  tail -n +"$(( before + 1 ))" "$APT_LOG" | tail -n 15
  if [ "$rc" -ne 0 ]; then apt_annotate_tail "$label rc=$rc" "$before"; return "$rc"; fi
}
apt_fix_deps() { # repair half-configured dpkg state / broken deps
  echo "apt: fixing dependencies (dpkg --configure -a; apt-get install -f)"
  set +e
  sudo dpkg --configure -a >>"$APT_LOG" 2>&1
  sudo apt-get install -f -y >>"$APT_LOG" 2>&1; local rc=$?
  set -e; tail -n 15 "$APT_LOG"; return "$rc"
}
apt_install_batches() { # install "$@" in batches of 6, isolate failures
  local pkgs=("$@") batch=() failed=() p i
  for ((i=0; i<${#pkgs[@]}; i+=6)); do
    batch=("${pkgs[@]:i:6}")
    echo "apt batch $((i/6+1)): ${batch[*]}"
    if apt_run "batch $((i/6+1))" apt-get install -y --no-install-recommends "${batch[@]}"; then
      continue
    fi
    echo "apt batch failed; fixing deps and retrying batch once"
    apt_fix_deps || true
    if apt_run "batch $((i/6+1)) retry" apt-get install -y --no-install-recommends "${batch[@]}"; then
      continue
    fi
    echo "apt batch still failing; installing one-by-one to isolate"
    for p in "${batch[@]}"; do
      if apt_run "pkg $p" apt-get install -y --no-install-recommends "$p"; then
        echo "apt ok: $p"
      else
        apt_fix_deps || true
        if apt_run "pkg $p retry" apt-get install -y --no-install-recommends "$p"; then
          echo "apt ok after dep-fix: $p"
        else
          echo "::error::APT-FAIL package $p could not be installed"
          failed+=("$p")
        fi
      fi
    done
  done
  [ "${#failed[@]}" -eq 0 ] || fail "apt packages failed to install: ${failed[*]} (see APT-FAIL annotations)"
}
# APT-HELPERS-END
apt_run update apt-get update || fail "apt-get update failed (see APT-FAIL annotation)"
# Ubuntu 24.04 renamed several libs with a t64 suffix (libasound2 ->
# libasound2t64, libgtk-3-0 -> libgtk-3-0t64, ...). The old names often
# survive as VIRTUAL packages: `apt-cache show libasound2` succeeds yet
# `apt-cache policy` reports Candidate: (none), so accepting the exact
# name on `show` alone made apt die with "no installation candidate".
# Resolve each package against the actual apt indexes BEFORE installing
# and accept a name ONLY when it has a real Candidate (not "(none)"):
# exact name first, then the t64 variant, then a package that Provides
# it (Reverse Provides) with a real Candidate. Anything still
# unresolved fails here with its name printed.
# APT-RESOLVE-BEGIN
apt_installable() { # $1 = package; true iff Candidate exists and != (none)
  local cand
  cand=$(apt-cache policy "$1" 2>/dev/null | awk '/Candidate:/{print $2; exit}')
  [ -n "$cand" ] && [ "$cand" != "(none)" ]
}
PKGS=(build-essential git curl unzip zip python3 zstd
  libasound2 libatk1.0-0 libatk-bridge2.0-0 libcairo2 libfontconfig1
  libfreetype6 libgbm1 libgl1 libglu1-mesa libgtk-3-0 libnss3 libpango-1.0-0
  libpulse0 libudev1 libvulkan1 libx11-6 libxcomposite1 libxcursor1
  libxdamage1 libxext6 libxfixes3 libxi6 libxinerama1 libxkbcommon0
  libxrandr2 libxrender1 libxss1 libxtst6 xdg-user-dirs)
RESOLVED=(); MISSING=()
for p in "${PKGS[@]}"; do
  if apt_installable "$p"; then RESOLVED+=("$p");
  elif apt_installable "${p}t64"; then
    echo "apt-resolve: $p -> ${p}t64 (exact name virtual, no candidate)"
    RESOLVED+=("${p}t64")
  else
    prov=""
    for cand_pkg in $(apt-cache showpkg "$p" 2>/dev/null \
        | awk '/^Reverse Provides:/{f=1; next} f && NF{print $1}'); do
      if apt_installable "$cand_pkg"; then prov="$cand_pkg"; break; fi
    done
    if [ -n "$prov" ]; then echo "apt-resolve: $p -> $prov (provides)"; RESOLVED+=("$prov");
    else MISSING+=("$p"); fi
  fi
done
# APT-RESOLVE-END
[ "${#MISSING[@]}" -eq 0 ] || fail "apt packages with no installable candidate on this Ubuntu: ${MISSING[*]}"
echo "apt installing ${#RESOLVED[@]} packages in batches of 6: ${RESOLVED[*]}"
apt_install_batches "${RESOLVED[@]}"
echo "apt stage OK"

# ---------- JDK 21 + Android SDK/NDK (both 35 and 36: project pins 35) --
stage android-sdk
export JAVA_HOME="$HOME/jdk21"
if [ ! -x "$JAVA_HOME/bin/java" ]; then
  curl -fsSL "https://api.adoptium.net/v3/binary/latest/21/ga/linux/x64/jdk/hotspot/normal/eclipse" -o /tmp/jdk.tar.gz
  mkdir -p "$JAVA_HOME" && tar xzf /tmp/jdk.tar.gz -C "$JAVA_HOME" --strip-components=1
fi
export PATH="$JAVA_HOME/bin:$PATH"; java -version
export ANDROID_HOME="$HOME/android-sdk" ANDROID_SDK_ROOT="$HOME/android-sdk"
export NDKROOT="$ANDROID_HOME/ndk/27.2.12479018"
export NDK_ROOT="$NDKROOT"
if [ ! -d "$NDKROOT" ]; then
  mkdir -p "$ANDROID_HOME/cmdline-tools"
  curl -fsSL "https://dl.google.com/android/repository/commandlinetools-linux-11076708_latest.zip" -o /tmp/cmdtools.zip
  unzip -q /tmp/cmdtools.zip -d "$ANDROID_HOME/cmdline-tools"
  mv "$ANDROID_HOME/cmdline-tools/cmdline-tools" "$ANDROID_HOME/cmdline-tools/latest"
  yes | "$ANDROID_HOME/cmdline-tools/latest/bin/sdkmanager" --sdk_root="$ANDROID_HOME" --licenses >/dev/null || true
  "$ANDROID_HOME/cmdline-tools/latest/bin/sdkmanager" --sdk_root="$ANDROID_HOME" \
    "platform-tools" "platforms;android-35" "platforms;android-36" \
    "build-tools;35.0.1" "build-tools;36.0.0" "cmake;3.22.1" "ndk;27.2.12479018"
fi
[ -d "$NDKROOT" ] || fail "NDK missing at $NDKROOT"

# ---------- UE 5.9 source ----------
stage ue-download
if [ ! -f "$UE/Engine/Build/Build.version" ]; then
  curl -L --retry 3 "https://codeload.github.com/UnrealEngine/UnrealEngine/zip/refs/heads/5.9" -o /tmp/ue59.zip
  ls -lh /tmp/ue59.zip
  unzip -q /tmp/ue59.zip -d "$HOME/ue-extract"
  # $UE may already exist holding ONLY the restored cache
  # (Engine/Intermediate/...). A plain `mv src "$UE"` would nest the
  # source as $UE/UnrealEngine-5.9 and orphan the cache, so merge
  # entry-by-entry: move what is absent, copy-merge what exists
  # (the source zip ships no Intermediate, so cached objects survive).
  mkdir -p "$UE"
  for entry in "$HOME/ue-extract/UnrealEngine-5.9"/* \
               "$HOME/ue-extract/UnrealEngine-5.9"/.[!.]*; do
    [ -e "$entry" ] || continue
    base=$(basename "$entry")
    if [ -e "$UE/$base" ]; then cp -a "$entry/." "$UE/$base/";
    else mv "$entry" "$UE/$base"; fi
  done
  rm -rf "$HOME/ue-extract" /tmp/ue59.zip
fi
cat "$UE/Engine/Build/Build.version"
# Project was authored against 5.6 image; retarget runner copy to 5.9.
sed -i 's/"EngineAssociation": "5.6"/"EngineAssociation": "5.9"/' "$PROJ" || true
grep EngineAssociation "$PROJ"

stage ue-setup
cd "$UE"
# UE 5.9 GitDependencies does NOT parse --include/--all (they remain in
# ArgsList -> "Invalid command line parameter" -> bHelp -> return 0):
# Setup exits 0 printing help, downloads NOTHING, writes no
# .uedependencies marker, and GenerateProjectFiles then refuses with
# "Please run Setup to download dependencies" (Avrea run 49365831458).
# Only --exclude=<folder> is parsed, so exclude the platforms we do
# not need and let Android+Linux download by default. Do NOT exclude
# Wasm: the Linux editor link still requires Wasm's Tint library
# (Platforms/Wasm/.../libue_tint.a) — excluding Wasm made editor-build
# die at [7545/7547] with "ld.lld: error: cannot open libue_tint.a"
# (Avrea runs 49366928588 and 49376457387). Do NOT exclude IOS/TVOS/
# VisionOS either: AutomationTool compiles ALL platform projects at
# first RunUAT, and IOS.Automation embeds dependency resources
# (AutomationTool/IOS/Resources/GreenCheck.png) that --exclude=IOS
# never downloads — android-package died with MSB3554 on exactly
# that file after editor-build had completed (Avrea run
# 49385462571). TVOS/VisionOS are the same Apple family and small
# (98/81 gitdeps files), so they download too rather than failing
# one platform per 43m run. Win64/Mac/LinuxArm64 stay excluded:
# their AutomationTool projects embed no dependency resources
# (checked Commit.gitdeps.xml + *.csproj locally). Verify the
# marker afterwards so a silent no-op Setup can never pass again.
run_setup() {
  timeout 90m ./Setup.sh --force --exclude=Win64 --exclude=Mac \
    --exclude=LinuxArm64
}
run_setup || run_setup || fail "Setup.sh failed"
if [ ! -f "$UE/.uedependencies" ] && [ ! -f "$UE/.ue4dependencies" ]; then
  echo "Setup exited 0 but wrote no .uedependencies marker; retrying once"
  run_setup || fail "Setup.sh retry failed"
fi
[ -f "$UE/.uedependencies" ] || [ -f "$UE/.ue4dependencies" ] \
  || fail "Setup dependencies not downloaded: .uedependencies marker missing after Setup"
ls -lh "$UE/.uedependencies" 2>/dev/null || ls -lh "$UE/.ue4dependencies"
echo "ue-setup OK: dependencies marker present"
rm -rf "$UE/Templates" "$UE/Samples" "$UE/FeaturePacks" 2>/dev/null || true

stage generate-project-files
cd "$UE"
timeout 30m ./GenerateProjectFiles.sh -project="$PROJ" -game -engine \
  || fail "GenerateProjectFiles failed"
# Setup just downloaded dependency files with fresh mtimes, newer than
# the restored objects, which can make UBT rebuild actions whose real
# inputs did not change. Source is the same 5.9 branch every run, so
# refresh restored intermediate mtimes to now: UBT then relinks only
# what is genuinely missing (e.g. the final editor link).
if [ "$CACHE_RESTORED" -eq 1 ]; then
  echo "cache: refreshing restored intermediate timestamps"
  find "$UE/Engine/Intermediate/Build/Linux" \
       "$UE/Engine/Plugins" -path '*Intermediate/Build/Linux*' \
       -exec touch {} + 2>/dev/null || true
fi

# ---------- Editor (required for cook) ----------
stage editor-build
cd "$UE"
# INCREMENTAL: the editor is a stable base — it only changes when the
# ENGINE version changes, not when game code changes. If the cache
# restored a built editor whose stamp matches this engine's
# Build.version, skip the ~4500-action editor compile entirely
# (~32m saved per code-only edit; Ibrahim's explicit demand after
# run 49431294712). The stamp is written after every successful
# editor build and cached with Engine/Binaries/Linux.
EDITOR_STAMP="$UE/.editor-built-stamp"
ENGINE_VER=$(cat "$UE/Engine/Build/Build.version" 2>/dev/null | tr -d ' \n')
SKIP_EDITOR=0
if [ -x "$UE/Engine/Binaries/Linux/UnrealEditor" ] && [ -f "$EDITOR_STAMP" ] \
   && [ "$(cat "$EDITOR_STAMP")" = "$ENGINE_VER" ]; then
  SKIP_EDITOR=1
  echo "editor-build SKIPPED: restored editor matches engine stamp"
else
  echo "editor-build required (no matching restored editor/stamp)"
  timeout 240m ./Engine/Build/BatchFiles/Linux/Build.sh UnrealEditor Linux Development \
    || fail "UnrealEditor build failed"
  printf '%s' "$ENGINE_VER" > "$EDITOR_STAMP"
fi
[ -x "$UE/Engine/Binaries/Linux/UnrealEditor" ] || fail "UnrealEditor binary missing"
# Project editor target receipt: cook resolves the editor exe via
# ProjectUtils.GetEditorForProject, which unconditionally reads
# <Project>/Binaries/Linux/StarCareerMatch3DEditor.target. Building
# the engine's UnrealEditor target does NOT generate that receipt,
# and -nocompileeditor (below) stops UAT from building the project
# editor target itself — so cook died with FileNotFoundException on
# the receipt after Android compile had succeeded (Avrea run
# 49436833836). Build the project editor target explicitly here:
# incremental via cached intermediates (only the game module
# recompiles when its code changed, keeping the cooked module
# current), and it regenerates the receipt every run. Project
# Binaries are also cached by the workflow as a second layer.
PROJ_DIR=$(dirname "$PROJ")
EDITOR_RECEIPT="$PROJ_DIR/Binaries/Linux/StarCareerMatch3DEditor.target"
echo "building project editor target (receipt: $EDITOR_RECEIPT)"
timeout 90m ./Engine/Build/BatchFiles/Linux/Build.sh \
  StarCareerMatch3DEditor Linux Development -project="$PROJ" \
  || fail "StarCareerMatch3DEditor build failed"
[ -f "$EDITOR_RECEIPT" ] \
  || fail "editor receipt missing after project editor build: $EDITOR_RECEIPT"
echo "editor receipt present: $EDITOR_RECEIPT"
# Cook helper binaries: ShaderCompileWorker is a SEPARATE target —
# neither the UnrealEditor target nor the project editor target
# builds it, and the stamp-skip assumes restored Binaries/Linux is
# complete, which it was not for this binary. Cook died at
# "Compiling global changed shaders" with "Couldn't launch
# .../Binaries/Linux/ShaderCompileWorker! Make sure you build
# ShaderCompileWorker" (Avrea run 49445325927). Build it (and
# UnrealPak, which -pak needs) explicitly before BuildCookRun —
# incremental via cached intermediates — then verify the whole
# Binaries/Linux set cook/package relies on, failing loudly here
# instead of 50m into the cook.
for HELPER in ShaderCompileWorker UnrealPak; do
  echo "building cook helper target: $HELPER"
  timeout 90m ./Engine/Build/BatchFiles/Linux/Build.sh \
    "$HELPER" Linux Development \
    || fail "$HELPER build failed"
done
echo "Binaries/Linux completeness check:"
ls -lh "$UE/Engine/Binaries/Linux" | head -40
for BIN in UnrealEditor ShaderCompileWorker UnrealPak; do
  [ -x "$UE/Engine/Binaries/Linux/$BIN" ] \
    || fail "required binary missing: Engine/Binaries/Linux/$BIN"
  echo "present: Engine/Binaries/Linux/$BIN"
done

# ---------- Android build + cook + package ----------
stage android-package
# -nocompileeditor: cook with the already-built editor instead of
# recompiling editor modules because game code changed. Only the
# game module (Android) compiles incrementally.
timeout 180m "$UE/Engine/Build/BatchFiles/RunUAT.sh" BuildCookRun \
  -project="$PROJ" -platform=Android -clientconfig=Development \
  -build -cook -stage -pak -package -archive -archivedirectory="$OUT" \
  -nocompileeditor \
  -noP4 -unattended -utf8output || fail "BuildCookRun Android failed"

stage verify-output
find "$OUT" -type f \( -name '*.apk' -o -name '*.aab' \) -exec ls -lh {} \;
APK=$(find "$OUT" -name '*.apk' | head -1)
[ -n "$APK" ] || fail "no APK produced under $OUT"
# Run 49411957468 produced a 121MB APK that installed but died on
# launch: "Failed to open descriptor file
# ../../../StarCareerMatch3D/StarCareerMatch3D.uproject" — the data
# container carrying the descriptor was not readable on device.
# Never upload such an APK again without evidence: list the APK
# assets, require a data container asset inside the APK
# (bPackageDataInsideApk=True), and print the staged command line
# if present, so the next failure is diagnosable from the log
# instead of from the phone.
# NOTE the container's in-APK name: with data packaged inside the
# APK, UBT copies the staged OBB to assets/main.obb.png — the
# ".png" suffix is deliberate, to turn off APK compression
# (UEDeployAndroid.cs: "Need a rename to turn off compression").
# Run 49422340647 packaged correctly (assets/main.obb.png,
# 50,402,996 bytes) but this check only accepted names ENDING in
# .pak/.obb/.utoc, so it false-failed verify-output after a good
# package. Accept the .obb.png form explicitly.
echo "APK assets:"
unzip -l "$APK" | grep -iE 'assets/|\.pak|\.obb|\.utoc|\.ucas|UECommandLine' || true
if ! unzip -l "$APK" | grep -qiE '\.(pak|obb|utoc)(\.png)?([[:space:]]|$)'; then
  fail "APK has no data container asset (.pak/.obb/.obb.png/.utoc): descriptor would not be found on device"
fi
echo "UECommandLine.txt in APK (if any):"
unzip -p "$APK" 'assets/UECommandLine.txt' 2>/dev/null || echo "(none in assets)"
echo "=== BUILD SUCCESS elapsed=$(elapsed)m apk=$APK ==="
