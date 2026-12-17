# PitchFrame — Zero-Copy Vulkan 60→120Hz Overlay (eFootball Mobile)

Zero-copy Android 11–15 Vulkan C++20 overlay for eFootball Mobile (tested on POCO F5 / Snapdragon 7+ Gen 2 / Adreno 725 / 120Hz OLED / Android 15 HyperOS).

## Architecture
- **Capture (`ProjectionService.kt`):** `MediaProjection` (with mandatory Android 14/15 `MediaProjection.Callback`) → `VirtualDisplay` (dynamic `resize()` on portrait→landscape rotation) → `ImageReader` (`HardwareBuffer.USAGE_GPU_SAMPLED_IMAGE`, 2-slot `Image` ring + `SyncFence` await on API 33+). Zero CPU readback.
- **Native Vulkan Engine (`app/src/main/cpp/vulkan_engine.cpp`):**
  - Zero-allocation `AHardwareBuffer` cache (`kMaxCachedAhbs = 8`) imported via `VK_ANDROID_external_memory_android_hardware_buffer`.
  - Proper one-time `VK_IMAGE_LAYOUT_GENERAL` (`VK_QUEUE_FAMILY_FOREIGN_EXT`) → `SHADER_READ_ONLY_OPTIMAL` acquire barrier (preserves Adreno UBWC).
  - `VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR` swapchain + `VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR`.
- **Shaders (`app/src/main/shaders/`):**
  - `motion_160p.comp`: 160×90 GPU compute global pitch motion estimator (Lucas-Kanade with Tikhonov damping, static deadzone, temporal smoothing, HUD exclusion, and scene-cut detection).
  - `homography_warp.frag`: Alternating-VSYNC forward extrapolation (`N + 0.5`) with static HUD mask (`HudMaskPreset.kt`) and transparent pass-through (`vec4(0,0,0,0)`) on even VSyncs (`[120 ZERO-LAG]` mode) or full opaque (`[120 OPAQUE]` mode).
- **Presentation (`OverlayController.kt` + `OverlayAccessibilityService.kt`):**
  - `SurfaceView.setSecure(true)` + `FLAG_SECURE` on overlay & pill (prevents `MediaProjection` mirror feedback).
  - Presentation-only `TYPE_ACCESSIBILITY_OVERLAY` (`canRetrieveWindowContent=false`) to bypass Android 12–15 untrusted-touch blocking.
  - `preferredDisplayModeId` + `Surface.setFrameRate(120f)` + HyperOS PowerKeeper 120Hz re-pinning watchdog.
- **Step 5 Hook (`rife_backend.h`):** Abstract `IRifeBackend` interface ready for optional tiled `ncnn`/RIFE-lite refinement.
- **ADB Telemetry Tools (`tools/`):** `probe_device.ps1` and `adb_bench.ps1` (backend-swappable Adreno KGSL / Devfreq 3-phase profiler).

## Build
Requires Android Studio / Gradle 8.13, JDK 17, Android SDK 34, NDK 28 (`glslc` compiles GLSL → SPIR-V automatically via CMake).
```bash
./gradlew assembleDebug
# or with installed gradle:
gradle assembleDebug
```
Output APK: `app/build/outputs/apk/debug/app-debug.apk`
