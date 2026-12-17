# Jason KitKat graphics support

Experimental native support for the supplied cancro MIUI V5 / 4.4.4
userspace and jason MIUI 20.2.25 / Android 9 ARM32 GPU closure. See the
[device quirks](../../../docs/devices/jason/quirks.md),
[build recipe](../../../docs/advanced/build/kitkat.md#jason-graphics-modules)
and [donor assembly review](../../../docs/advanced/jason-miui-v5-binary-port.md).
The six ARM32 modules link; after a module-selection property fix, the
user-supplied v3 trace verifies vendor gralloc loading and A512 firmware
reset release. Fresh user-supplied hybtest stdout on 2026-12-03 reports
EGL 1.5, Adreno 512 / GLES 3.2 and successful offscreen green pixel
readback with GL error zero. Later `jason-fbtest` logs and the user's
physical colour confirmation verify native AOSP KitKat gralloc/CPU
readback and framebuffer PUT scanout. The later `jason-egltest` run
passes platform EGL/GLES dispatch, twelve window swaps, fourteen GPU
pixel checks and clean teardown; the user confirms colours and the
yellow shader triangle (2026-12-03). This is the synchronous GPU-render/
CPU-copy PUT diagnostic. A later
[isolated Binder gate](../../../docs/advanced/software/jason-bindertest.md)
also passes over local ADB. MIUI allocator ABI/UI, runtime HWUI, HWC and asynchronous fence/cancel
paths remain unverified. A 2026-12-13 live PAN run measured the framebuffer path;
the user reports smoother Settings scrolling, while the desktop still lags.
The subsequent [BufferQueue gate](../../../docs/advanced/software/jason-bqtest.md)
passes cross-process import/reuse, real Surface/EGL swaps and full remote
pixel readback after correcting EGL-window GPU-writer usage. The candidate
shim was tested in a private mount namespace; the installed shim is unchanged.
The later [SurfaceFlinger gate](../../../docs/advanced/software/jason-sftest.md)
passes eight real two-layer composition/capture/fb0 pixel cases and physical
movement/alpha/crop/hide/z-order confirmation using the same private EGL
approach (2026-12-03). No compositor source patch or new HWC was needed.

## Source & toolchain

- **Pinned source, isolated adaptation.** `hyb/`, `egl/`, `gralloc/` and
  `fbpresentd/` derive from `juezhi6668/retro-android-ports` commit
  `0372ad51218b3950fa3060d6bc6aeb74fba2dcfa`, `devices/sagit/kitkat/`.
  The reference sources were inspected; no remote build script was run.
  Sibling device sources are unchanged. Audio/acdbtest was not adopted.
- **Six graphics modules plus two diagnostics are registered for jason only.** `Android.mk`
  includes `libhyb`, `hybtest`, `libEGL_adreno`, `libGLESv1_CM_adreno`,
  `libGLESv2_adreno` and `gralloc.qcom`. KitKat platform headers and
  dependencies are still needed; an NDK-only build is not the platform
  module recipe. `graphics_config.h` points libhyb at
  `/system/vendor/lib/jason` and `/system/lib/jason`. The wrapper is
  `/system/lib/hw/gralloc.qcom.so` and the donor allocator is
  `/system/vendor/lib/jason/hw/gralloc.sdm660.so`.
  `fbtest/` additionally registers `jason-fbtest` for native allocator/CPU
  readback and on-panel posting; see the
  [diagnostic guide](../../../docs/advanced/software/jason-fbtest.md).
  `egltest/` registers the independent platform EGL/GLES2 window test,
  with shader/pixel checks and the verified synchronous PUT backend;
  [target execution](../../../docs/advanced/software/jason-egltest.md)
  and physical colours/triangle pass on the AOSP support image.
- **Generated GLES exports match the supplied target.** `egl/gen_stubs.py`
  was rerun using AOSP `android-4.4.4_r2` `opengl/libs/entries.in` and the
  staged Note 3 libraries: 215 GLES1 and 295 GLES2 functions. The real
  libraries' hashes are in the preparation manifest and target audit.
  Regenerate the two `.S` / `_names.c` pairs when changing driver inputs.
  A failed driver load leaves aborting diagnostic slots instead of NULL
  jumps; it is not a software-rendering success.

- **KitKat HWUI is selected in the Jason board config.**
  `USE_OPENGL_RENDERER := true` enables platform OpenGLRenderer for app UI
  drawing through the Adreno EGL/GLES path. The existing EGL window,
  BufferQueue and SurfaceFlinger gates validate the lower graphics stack, but
  this framework selection has not been built or flashed. Apps can still
  disable acceleration for their own windows; the setting adds neither HWC nor
  hardware video decode.
## Platform specifics

- **Pie gralloc needs an explicit module suffix.** The supplied trace
  on 2026-12-03 loads `eglSubDriverAndroid.so` but searches only for
  `gralloc.qcom.so`, `gralloc.jason.so` and `gralloc.default.so` in
  `/system/compat`; it then reports `Failed to get Gralloc module`. With
  candidate staging enabled, `full_jason.mk` now supplies
  `ro.hardware.gralloc=sdm660` for Pie libhardware. KitKat libhardware
  does not use that key, so the native `gralloc.qcom.so` wrapper and
  `ro.hardware=qcom` stay unchanged. The v3 target trace verifies
  access/loading of `gralloc.sdm660.so` and A512 firmware reset release.
  The later user-supplied stdout passes EGL initialization and green
  pixel readback through the offscreen vendor path. See the
  [runtime report](../../../docs/devices/jason/quirks.md#stage-1-runtime-report-2026-12-03).
- **Pie handles require pack(4).** Supplied `gralloc.sdm660.so` validation
  at `0x75e8` checks native-handle version 12, two fds, 24 ints and magic
  `0x676d736d` at `0x14`. Import at `0x76ac` clears `base`/`base_metadata`
  at `0x40`/`0x48` and reads id at `0x58`. The wrapper therefore declares
  a 116-byte `qti_handle` with compile-time checks and exact validation;
  the sibling's naturally aligned declaration would have a 120-byte tail.
  The Pie QCOM `gralloc/gr_priv_handle.h` in Lineage's
  `lineage-16.0-caf-8998` branch corroborates pack(4); the supplied ELF
  is the target evidence. This does not prove every vendor operation.
- **Pie native buffers share the inspected ABI.** AOSP Android 9
  `libs/nativebase/include/nativebase/nativebase.h` describes the
  intermediate layout. Supplied `eglSubDriverAndroid.so` at `0x6db8`
  reads format at `0x2c` and handle at `0x3c`. The EGL wrapper checks
  handle `0x3c`, usage `0x40` and KitKat native-buffer size 96 during
  ARM32 compilation. Newer window query/perform translations are inherited
  candidates, not proven MIUI behavior. Varargs tracing no longer reads
  nonexistent arguments from zero-argument operations.
- **MIUI's allocator slots are preserved.** The wrapper selects the
  MIUI layout when `ro.miui.ui.version.name` is set: alloc at
  `0x40`/`0x44`, free at `0x48`, dump at `0x4c`. This matches the supplied
  [donor disassembly](../../../docs/devices/jason/miui-v5-donor.md).
  The unmodified AOSP support product uses the normal KitKat layout.
- **Six measured libc++ imports have hooks.** `hyb/hooks.c` provides
  `isdigit_l`, `islower_l`, `isupper_l`, `isxdigit_l`, `tolower_l` and
  `toupper_l` using KitKat's C locale, as with the inherited locale
  emulation. Static symbol-name coverage is not symbol-version or
  semantic compatibility. The loader can defer unresolved strong symbols
  to aborting thunks: a successful dlopen alone proves little; inspect
  logs and run `hybtest` pixel readback. Failed readback now returns failure.
- **Framebuffer copying is the first candidate.** Default
  `persist.gralloc.fb_commit=0` avoids the optional atomic presenter.
  Copy accepts full-screen linear RGBA8888 into measured 32-bit
  RGBA/BGRA fb0 only, checks mapped capacity and propagates ioctl failures.
  It uses existing virtual geometry without forcing extra framebuffer
  memory. `debug.jason.fb_pan=1` selects `FBIOPAN_DISPLAY` and is now the
  full-product default; `0` selects `FBIOPUT_VSCREENINFO`. In the 2026-12-13
  live run, gralloc logged 5.07–6.14 ms/frame for CPU copies and 1.16–5.80
  ms/frame for PAN, with no ioctl errors. The user reports smoother Settings
  scrolling, but no improvement on the desktop. SurfaceFlinger reports 60 Hz,
  software VSync and no HWC, so launcher frame pacing remains unresolved.
  Physical color tests and timings establish the scanout path, not overall UI
  smoothness.
- **Atomic presentation remains an explicit experiment.** `fbpresentd/`
  and `gralloc/mdss/` retain sibling MDSS headers and pipe index 64;
  their UAPI/pipe suitability for the supplied jason kernel is TODO.
  The copied headers hash to `74e402ebd6b32ca0b02b1a4e8a168c10054745184ce11c14cc57b5527883cbad`
  (`msm_mdp.h`) and `6bd3209c251cb3b17f5b1ce281bba3eb1a4bafcf9473734b52c6aada8c0b1808`
  (`msm_mdp_ext.h`). `build-jason-native.sh` builds static ARM64 only,
  checks ELF architecture/static linkage, and stages to `jason-bin`.
  The optional rc service is disabled; no property starts it automatically.
  Its socket is `jason-fbpresent`, with a checked 32-byte cross-ABI request.
  On atomic failure the wrapper refuses further posts until reopened,
  rather than silently mixing atomic and framebuffer operations. Stop
  the rendering client, let the daemon release its layer, then select
  another backend. The sibling compat-ioctl crash is not a jason result.

## Installation & verification

- **Module compilation and product installation are separate.** With
  `full_jason-eng` selected, named `make` module targets are available
  without either graphics switch. `JASON_ENABLE_GRAPHICS=true` installs
  the six graphics modules plus `jason-fbtest`/`jason-egltest` and requires
  `JASON_STAGE_GRAPHICS_CANDIDATES=true`.
  That copies the libraries to the Jason library directories and firmware to the
  supplied kernel's firmware path. `JASON_INCLUDE_FBPRESENTD=true`
  additionally requires graphics plus a separately built presenter.
  Default product startup remains init/ADB with no SurfaceFlinger/zygote.
- **Donor integration needs a separate file manifest.** Built wrappers
  go in `/system/lib/egl`, `libhyb.so` in `/system/lib`, gralloc in
  `/system/lib/hw` and `hybtest` in `/system/bin`. Preserve the MIUI
  framework, bionic and Dalvik as the starting set. Audit stale cancro
  EGL/gralloc/HWC files and `/system/vendor/lib` search precedence before
  enabling services; this source change does not purge or pack a donor.
  `ro.hardware=qcom` must agree with gralloc/init lookup. ARM32 execution,
  Binder, policy, mounts and GPU node access remain live prerequisites.
- **Offline verification (2026-12-03).** The six ARM32 modules
  (`libhyb`, `hybtest`, three EGL/GLES shims and `gralloc.qcom`) linked
  successfully with the KitKat platform build under the Trusty/JDK 6
  container. All outputs are ELF32/ARM; see
  `work/jason-platform-build-20261203/artifact-audit.json`. A dynamic
  symbol-name scan against 772 donor shared objects and these candidates
  found no unresolved names; provider selection, versions, private ABI
  and runtime behavior are not proven. The first invocation built host
  LLVM/Clang and transitive libraries, but requested no system or boot
  image. Clang 21 separately compiled the ARM32 C
  sources to ELF objects against downloaded AOSP `android-4.4.4_r2`
  bionic/platform headers; this exposed and fixed a missing
  `<sys/sendfile.h>` declaration in inherited `hooks.c`. The host check
  must define `HAVE_SYS_UIO_H`, as Android's build does, or the platform's
  Win32 fallback declares `struct iovec` twice. ARM assembly/export
  tables, real-input symbol coverage and make/sync/gating are checked
  separately. NDK r29 built the static ARM64 presenter using the bundled
  headers. Evidence stays in ignored
  `work/jason-graphics-20261203/` and
  `work/jason-platform-build-20261203/`. The modules were installed only
  under the AOSP output tree during those original checks. The later
  user-supplied traces record vendor EGL execution, initial gralloc
  discovery failure, then successful allocator loading and A512 reset
  release after the selection fix. Fresh user-supplied hybtest stdout
  now passes offscreen EGL/GLES initialization and green pixel readback.
  This 256x256 pbuffer test calls vendor EGL/GLES directly through libhyb;
  it bypasses the native EGL shim and KitKat gralloc wrapper and has no
  framebuffer post. Its 18.9-ms clear-loop timing is not screen FPS.
  The subsequent `jason-fbtest` client passes native AOSP allocation,
  CPU readback and twelve PUT posts, with physical colour changes
  confirmed by the user. The independent `jason-egltest` then passes
  platform EGL/GLES dispatch, GPU buffer allocation/wrapping, fourteen
  pixel checks, twelve swaps/PUT posts and clean teardown, with visible
  colours and the yellow triangle confirmed by the user. Buffers are
  reused across three slots, usage `0x10001203`, stride 1088. The test
  calls `glFinish` and copies synchronously; nontrivial asynchronous
  fence waits and cancellation are untested (`cancels=0`). Donor
  integration and HWC remain unverified; the later separate Binder,
  bounded cross-process BufferQueue and isolated SF composition gates
  pass. See the runtime report.

## HWC and Qualcomm decoder audit (2026-12-14)

- **The extracted SDM660 composer is HWC2, not the KitKat HWC1 ABI.**
  `work/jason-system-20261202/system-root/vendor/lib/hw/hwcomposer.sdm660.so`
  is ELF32/ARM and exports `HMI`, but has `DT_GNU_HASH` without `DT_HASH`.
  Its implementation symbols take `hwc2_device` and its dependency list
  includes the Android 9 HIDL display stack (`vendor.display.config@1.0`, `libhidlbase`, `libhidltransport`).
  KitKat `SurfaceFlinger/DisplayHardware/HWComposer.cpp` calls the
  `hwc_composer_device_1_t` HWC1 `prepare`/`set` layout. Copying this module
  under an HWC1 name would make SurfaceFlinger call a different function-table
  layout; it is not enabled.
- **The extracted OMX plugin is recognized by name but rejected by the
  KitKat linker.** `libstagefrighthw.so` exports the mangled factory
  `_ZN7android15createOMXPluginEv`, which KitKat's `OMXMaster.cpp` explicitly
  checks. However, `libstagefrighthw.so`, `libOmxCore.so` and `libOmxVdec.so`
  have `DT_GNU_HASH` and no `DT_HASH`. AOSP 4.4's
  `bionic/linker/linker.cpp` only records `DT_HASH` and fails loading with
  `empty/missing DT_HASH ... (built with --hash-style=gnu?)`. The video
  decoder also needs `libhypv_intercept.so`, `libqdutils.so` and
  `libqdMetaData.so`; their KitKat symbol/API and kernel interfaces have not
  been verified. The active `media_codecs.xml` therefore remains the
  software-only goldfish list.
- **The VIDC kernel nodes exist, but that is only the kernel half of decode.**
  A read-only handset query found `/dev/video32` and `/dev/video33`; both
  report `DRIVER=msm_vidc_v4l2` and `OF_COMPATIBLE_0=qcom,msm-vidc`, while
  their supported formats and decode-session behavior still need inspection.
  This does not show that mediaserver can load or use the donor OMX plugin.
- **Do not enable either candidate by product copy alone.** The current
  source has no verified HWC1 implementation for jason and no OMX closure
  demonstrated against the KitKat loader, framework and VIDC kernel UAPI.
  Revisit HWC with an HWC1-compatible implementation or a tested HWC2-to-HWC1
  adapter. Revisit hardware decode after a compatible OMX closure can load;
  then verify the selected component in `dumpsys media.codec` and test local
  AVC playback on the handset.

This was a static source/ELF audit plus read-only inspection of the live
video nodes: `readelf -h/-d/-Ws` on extracted ARM32 candidates and inspection
of the KitKat HWC loader, `OMXMaster.cpp` and Bionic linker. No build, image
generation, flash or live-device change was performed. The detailed device
record is in [Jason quirks](../../../docs/devices/jason/quirks.md#hwc-and-qualcomm-decoder-binary-audit-2026-12-14).