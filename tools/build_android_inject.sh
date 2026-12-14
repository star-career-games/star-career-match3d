#!/bin/bash
# Runs inside dev-slim-5.6.1 as root. Phase markers + explicit errors so
# failures are diagnosable from annotations/status without log downloads.
UE=/home/ue4/UnrealEngine
phase() { echo "PHASE: $1"; }
fail() { echo "ERROR: $1"; exit "${2:-1}"; }

phase "preflight-discovery"
df -h /; free -h; nproc
[ -d "$UE/Engine/Source/Runtime" ] || fail "Runtime source missing" 13
[ -d "$UE/Engine/Build/Android/Java" ] || echo "WARN: Engine/Build/Android/Java missing pre-injection (expanded injection restores it)"
SO=$(find "$UE/Engine/Binaries" -name '*AndroidTargetPlatform*.so' 2>/dev/null | head -1)
[ -n "$SO" ] || fail "AndroidTargetPlatform .so not found under Engine/Binaries" 11
echo "AndroidTargetPlatform so: $SO"
REL_SO=${SO#$UE/}
ls "$UE/Engine/Binaries/DotNET/AutomationScripts/" 2>/dev/null | grep -i android \
  || echo "WARN: no Android automation dll listed"
ls "$UE/Engine/Platforms" 2>/dev/null || echo "WARN: no Engine/Platforms dir"
ls "$UE/Engine/Platforms/Android" 2>/dev/null | head || echo "WARN: no Engine/Platforms/Android"
ls "$UE/Engine/Binaries/ThirdParty" | head -20

phase "patch-installed-platforms"
INI=$UE/Engine/Config/BaseEngine.ini
grep -q 'PlatformName="Android"' "$INI" || python3 /workspace/tools/patch_ini.py "$INI" "$REL_SO" \
  || fail "patch_ini.py failed" 15
grep -A6 '\[InstalledPlatforms\]' "$INI" || fail "InstalledPlatforms section not found after patch" 16

phase "install-jdk21-sdk-ndk"
set -e
apt-get update -qq
apt-get install -y -qq wget unzip curl git > /dev/null
wget -q https://api.adoptium.net/v3/binary/latest/21/ga/linux/x64/jdk/hotspot/normal/eclipse -O /tmp/jdk.tar.gz
mkdir -p /opt/jdk21 && tar xzf /tmp/jdk.tar.gz -C /opt/jdk21 --strip-components=1
export JAVA_HOME=/opt/jdk21 PATH=/opt/jdk21/bin:$PATH
java -version
mkdir -p /opt/android-sdk/cmdline-tools
wget -q https://dl.google.com/android/repository/commandlinetools-linux-11076708_latest.zip -O /tmp/cmdtools.zip
unzip -q /tmp/cmdtools.zip -d /opt/android-sdk/cmdline-tools
mv /opt/android-sdk/cmdline-tools/cmdline-tools /opt/android-sdk/cmdline-tools/latest
yes | /opt/android-sdk/cmdline-tools/latest/bin/sdkmanager --sdk_root=/opt/android-sdk --licenses > /dev/null || true
/opt/android-sdk/cmdline-tools/latest/bin/sdkmanager --sdk_root=/opt/android-sdk \
  "platform-tools" "platforms;android-35" "build-tools;35.0.1" "cmake;3.22.1" "ndk;27.2.12479018"
set +e
[ -d /opt/android-sdk/ndk/27.2.12479018 ] || fail "NDK 27.2.12479018 missing after sdkmanager" 14
df -h /

phase "inject-all-thirdparty"
UE="$UE" bash /workspace/tools/inject_all_thirdparty.sh \
  || fail "inject_all_thirdparty.sh failed" 18
[ -d "$UE/Engine/Build/Android/Java" ] || fail "Engine/Build/Android/Java still missing after injection" 12

phase "force-source-build"
# Run 14: RulesError passed, then "Missing precompiled manifest for
# BuildSettings" — dev-slim is an installed/precompiled distribution
# (Engine/Build/InstalledBuild.txt present => Unreal.IsEngineInstalled()
# true in EpicGames.Build/Unreal.cs), so UBT marks engine modules
# bUsePrecompiled and demands precompiled manifests that were trimmed
# for Android. There is no -UsePrecompiled=false flag (BuildConfiguration
# only defines -UsePrecompiled to enable it); the supported switch is
# the marker file itself. Removing it makes UBT treat the image as a
# source build and compile engine modules from the injected source.
# Preflight: print marker state before/after and the effective flags.
MARKER="$UE/Engine/Build/InstalledBuild.txt"
echo "InstalledBuild.txt present before: $([ -f "$MARKER" ] && echo yes || echo no)"
rm -f "$MARKER" || fail "could not remove InstalledBuild.txt" 19
[ ! -f "$MARKER" ] || fail "InstalledBuild.txt still present after rm" 19
echo "InstalledBuild.txt present after: no (source build forced)"
echo "UBT flags: -nocompileeditor (prebuilt editor kept for cook) -build -cook -stage -pak -archive; no -UsePrecompiled"

phase "buildcookrun-android"
chown -R ue4 /workspace /opt/android-sdk /opt/jdk21 || true
set -o pipefail
runuser -u ue4 -- env JAVA_HOME=/opt/jdk21 ANDROID_HOME=/opt/android-sdk \
  ANDROID_SDK_ROOT=/opt/android-sdk NDKROOT=/opt/android-sdk/ndk/27.2.12479018 \
  NDK_ROOT=/opt/android-sdk/ndk/27.2.12479018 \
  PATH=/opt/jdk21/bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin \
  "$UE/Engine/Build/BatchFiles/RunUAT.sh" BuildCookRun \
  -project=/workspace/StarCareerMatch3D/StarCareerMatch3D.uproject \
  -platform=Android -cookflavor=ASTC -clientconfig=Development \
  -nocompileeditor -build -cook -stage -pak -archive -archivedirectory=/workspace/out \
  -nodebuginfo -noP4 -unattended -utf8output 2>&1 | tee /tmp/uat.log
code=$?
set +o pipefail
echo "PHASE: buildcookrun-exit-$code"
if [ "$code" -ne 0 ]; then
  echo "ERROR-CONTEXT-BEGIN"
  # Run 15: LocalBuildLogs was absent/empty so context was blank.
  # Primary source is now the captured UAT output itself.
  grep -iE 'error|ruleserror|exception|not found|invalid|missing|failed|fatal' /tmp/uat.log | tail -n 30
  grep -iE 'error|ruleserror|exception|not found|invalid|missing' /home/ue4/Library/Logs/Unreal\ Engine/LocalBuildLogs/*.txt 2>/dev/null | head -20
  tail -n 40 /tmp/uat.log
  echo "ERROR-CONTEXT-END"
fi
df -h /
du -sh /workspace/.ue-cache 2>/dev/null || true
exit $code
