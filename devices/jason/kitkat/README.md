# Jason KitKat development product

Full AOSP Android 4.4.4 product sources for Xiaomi Mi Note 3, also used
to investigate the MIUI V5 port. See the [device page](../../../docs/devices/jason/README.md),
[quirks](../../../docs/devices/jason/quirks.md), and the
[build instructions](../../../docs/advanced/build/kitkat.md#jason-full-aosp-product).

## Integrated product (updated 2026-12-14)

- **ADB-only USB retry (2026-12-14).** The latest Windows report still has an
  empty `adb devices` list and no Jason VID/PID, but the flashed image is not
  confirmed. The boot cmdline now explicitly selects the stock `a800000.dwc3`
  configfs controller, and `usbudc.sh` logs UDC discovery state. Source and
  staging are synced; rebuild `bootimage` and flash the product output before
  checking enumeration again. Runtime confirmation is pending.

- **SoftAP and MTP follow-up (2026-12-14; source only).** The staged AOSP
  `BoardConfig.mk` lacked the `sta`/`ap`/`p2p` firmware-path values, so the
  handset's hotspot attempt returned netd 501. The staged USB files were an
  older ADB-only variant; MTP reported `/dev/mtp_usb` missing and configfs
  state waits timed out. The current device tree is synced, the USB gadget
  source includes `mtp.gs0`, and `usbudc.sh` now has LF line endings and logs
  its failures in logcat. The changes have not been rebuilt or retested;
  hotspot clients and USB-host MTP transfer remain unverified. KitKat has no
  MTP status-bar tile; use Settings > Storage > USB computer connection. See
  the [KitKat build guide](../../../docs/advanced/build/kitkat.md#jason-full-aosp-product)
  and [device quirks](../../../docs/devices/jason/quirks.md).

- **Wire the WCN3990 KitKat Bluetooth HAL.** `bluetooth/libbt-vendor/`
  supplies Bluedroid's legacy vendor interface over `/dev/ttyHS0` and
  `/dev/btpower`; the init fragment mounts the phone's Bluetooth partition
  read-only and `ueventd.qcom.rc` grants access to those two nodes. Classic
  and LE features are included. Read-only ADB verified the target WCN3990,
  UART, power node, rfkill and matching firmware pair on 2026-12-06. This
  source has not been built, flashed or radio-tested. Camera remains stubbed
  pending a KitKat-compatible legacy bridge. See the
  [Bluetooth guide](../../../docs/advanced/software/jason-bluetooth.md).

- **Package the bounded IMS DCM diagnostic with the radio tools.**
  `radio/Android.mk` and `radio/product.mk` add `jason-ims-dcm` to ordinary
  full `make` when radio is enabled, without an init service. A manual
  ARM32 test receives three real modem initialization requests on`0x302`;
  CM/UCE are0 and no PDP activation arrives. The combined data test now
  verifies real WDS IPv6 assignment, legacy rmnet/QMAP/IPA v2.6L and2/2
  echo replies from each of two P-CSCF addresses, including a second
  hardware-reuse run. Software/route cleanup passes; hardware RX/mux
  setup remains for this boot. Request-driven PDP handling, IMS
  registration and calls remain open. DCM response parsing now echoes
  request sequence/instance context on explicit errors. Thirteen host
  groups pass. Source/staging
  and host checks pass; no complete image was built or flashed. See the
  [DCM guide](../../../docs/advanced/software/jason-ims-dcm.md).

- **Compile the first donor telephony model slice only in the jason product.**
  `CallDetails`, `CallModify` and `ServiceStatus` are staged under
  `radio/donor/telephony/`; `frameworks/opt/telephony/Android.mk` selects
  them when `TARGET_DEVICE=jason` and `JASON_IMS_DONOR=true`. The preparation
  script verifies the synced files and applies the platform patch. Donor DEX
  ABI and behavior tests pass under JDK6, including 79 member descriptors;
  no Android module build or device test was run. This does not bind
  `ImsService` or implement the remaining call/multi-SIM interfaces, IMS
  bearer or DCM lifecycle. See the
  [IMS staging guide](../../../docs/advanced/software/jason-miui-ims-staging.md).

- **Keep normal build choices in the device tree (2026-12-06).**
  `full_jason.mk` defaults to the full framework/GPU path, persistent
  userdata and no diagnostic framebuffer presenter; `audio/product.mk`
  and `home/product.mk` already enable the speaker and Home. At the
  user's request `radio/product.mk` now defaults `JASON_RADIO_QMI=true`.
  With no explicit output override, `full_jason` selects the existing
  `out-jason-full-integrated` before KitKat resolves output paths.
  Ordinary `source build/envsetup.sh`, `lunch full_jason-eng` and
  `make -j4` need no feature exports or special container launcher.
  Explicit diagnostic flags, `OUT_DIR` and `OUT_DIR_COMMON_BASE` remain
  supported. This selects source integration; IMS/VoLTE and a new
  matching-image cold boot remain unverified.

- **Use physical navigation by default.** The user-requested framework
  overlay sets `config_showNavigationBar=false` after verified Goodix Home
  tests. Normal full `make` rebuilds the framework resource; full clean is
  unnecessary. Current-phone override and rollback are documented in the
  [Home guide](../../../docs/advanced/software/jason-home-radio.md).
  Live framework restart removes the NavigationBar window and releases144
  pixels without a device reboot; Home/ADSP/RIL services and LTE recover.
  The live property resets at reboot. New-image boot verification is pending.

- **The latest user image reaches real framework LTE and starts Home.**
  The new image has `ro.radio.noril=false`; libril/Java RILReceiver and
  SystemUI report actual CMCC/46000 LTE service and a real signal drawable.
  Three consecutive framework samples remain in service after a temporary
  RIL v0.2 update. Nine read-only ARM32 callbacks pass; earlier seven also
  pass on ARM64. `radio/ril.c` queries actual empty calls through VOICE
  service9/instance2 and network selection through NAS, and returns null
  absent PLMN, eliminating retries/required-query errors/MCC exceptions.
  Radio was opt-in here; the 2026-12-06 default change above supersedes it.
  SIM_IO/IMSI, subscriber records, call control, SMS, PDP and dual SIM are
  unsupported. Goodix init-owned startup is observed; `home/init.rc` now
  creates the missing system-owned0700 OTP cache directory in post-fs-data.
  Physical Home has user-confirmed real KEY_HOME navigation and resident
  screen-off/on tests; latest cache/init cold boot is still pending. See the
  [Home/radio guide](../../../docs/advanced/software/jason-home-radio.md).

- **Fix both the early DSP source and the canonical mount check.**
  `audio/init.speaker.rc` mounts `/dev/block/platform/soc/by-name/dsp`
  at `/system/vendor/dsp`; `bootdevice` is created too late for post-fs.
  Keep `ro nosuid nodev wait noload`, with the ext4 data option last for
  KitKat init. `audio/adsp-listener.sh` accepts canonical/alias targets
  while enforcing DSP source, safe flags, unique mount and pinned inputs.
  The fixed wrapper temporarily bound on-device lets init start the
  media-owned ADSP listener. PCM advances and the user confirms clear
  six-second speaker sound on replay. Playback is stopped and PCM closed;
  Home/ADSP/RIL services remain running this boot. Source/staging25-input
  and HAL/drain/RIL tests pass and files match `/home/aosp-kitkat`.
  The temporary wrapper/RIL binds expire at reboot; latest matching
  boot/system and cold-boot playback remain pending. Capture/headsets/call
  audio and camera remain open. No full Android build, flash or reboot
  was performed. Explicit speaker=false still omits the DSP/listener path.
  See the [measured evidence](../../../docs/devices/jason/quirks.md#runtime-hardware-follow-up-2026-12-05).
- **Pace failed speaker buffers so KitKat can retire tracks.** The
  latest installed HAL contains the earlier app/backend fixes but still
  hits DSP rejection at topology0x1000D000. Returning negative errors
  indefinitely pins all32 mixer names and precedes a system_server
  AudioTrack assertion in the supplied log/tombstone. `audio/audio_hw.c`
  now rolls back and consumes failed buffers with an unlocked real-time
  wait, retaining error/drop counters and never counting physical frames
  for drops. Actual-HAL and actual framework-drain host tests pass;
  rebuilt target stability and physical sound remain unverified. The
  supplied Doujia APK installs with an ASCII remote path; Home setup
  gates pass, but Goodix physical Home and cellular RIL remain unavailable.
  No Android build, flash, reboot or media restart was run. See the
  [new evidence](../../../docs/devices/jason/quirks.md#runtime-hardware-follow-up-2026-12-05).
- **Earlier speaker/time integration needs matching images.** The
  new user image passes the old PCM-open crash point but fails ADM prepare
  with ADSP_EUNSUPPORTED. `audio/audio_hw.c` now registers the global
  app69936/48kHz/16-bit table before PCM; host rollback/retry/order tests
  pass. Missing `/dev/alarm` also prevents clock writes. The platform prep
  helper now applies Jason's timerfd/settimeofday/BOOTTIME patches and
  Dalvik capset-v3; `time/` supplies signed RTC-offset restore before
  framework startup. Both default storage/speaker choices remain. No
  Android build or device writes are run here; audible output, Settings
  time, alarms and reboot retention are unverified. Physical Home/Goodix
  and cellular RIL are still missing implementations. See the
  [time guide](../../../docs/advanced/software/jason-time.md) and
  [runtime evidence](../../../docs/devices/jason/quirks.md#runtime-hardware-follow-up-2026-12-05).
- **Persistent storage and the speaker are now the normal build choices.**
  Real ext4 `JASON_DATA_MODE=userdata` was already the full-mode default;
  `JASON_AUDIO_SPEAKER` now defaults to `true` at the user's request.
  Normal lunch/make includes real-data init, native sdcard/emulated storage,
  `audio.primary.qcom`, its calibration closure and speaker policy without
  repeated exports. Explicit `tmpfs`/`false` retain diagnostics; unset old
  exports before lunch to restore defaults. Current read-only ADB confirms
  /data and primary emulated storage both report 50.3 GiB. No formatting,
  wiping, new Android build or reboot is performed by this change; file
  retention after a new reboot and repaired audible playback are unverified.
- **The user speaker image exposes a writable-config bug, now fixed in source.**
  The candidate and stock ACDB load on-device; the first mediaserver dies
  in KitKat tinyalsa's PCM geometry writeback to cast-away-const defaults.
  The HAL now passes a fresh writable copy per open. The host fixture
  performs the real API writebacks: old code faults under ASan, fixed code
  passes including reopen and busy-route ownership checks. Rebuild in the
  same OUT_DIR without a full clean, then boot the rebuilt system before
  checking sound; the old crash leaves a route On and the successor fails
  EBUSY. No Android compilation or flash is run by this repair. Physical
  Home/Goodix, camera HAL and RIL remain unavailable; a real baseband string
  does not provide a signal icon. See the
  [measured follow-up](../../../docs/devices/jason/quirks.md#runtime-hardware-follow-up-2026-12-05).
- **Vibration and real modem revision now pass live checks.** `init.rc`
  restores only the timed-output enable node's owner to system:system
  before framework startup. The same live change restores hasVibrator
  and a user-confirmed physical pulse. The installed DMS probe returns
  a real revision and publishes it without enabling RIL. A separate
  `radio-version.sh` service is triggered only after the already-requested
  peripheral chain reaches voted, retains IRSC/ONLINE/provider gates and
  bounds retries without blocking WLAN. The Settings resource patch plus
  device overlay keeps the actual version field in this no-telephony
  product; UI/cold-boot integration still needs user-built boot/system.
  `hyb/compat_io.h` and hook additions also repair five missing stock
  ACDB/Goodix import names with real I/O and host overflow/errno/ABI-word
  tests. Later user-built libhyb/ACDB now load in the speaker candidate;
  physical sound, Goodix Home and the camera HAL remain unavailable, and
  `ro.radio.noril=true` remains. No Android target compilation was run.
- **Sound decoding is repaired; physical speaker output is a candidate.**
  The full product now installs the missing KitKat software codec XML.
  The exact file is also verified on-device with real Vorbis decoding to
  an AudioTrack. `audio/product.mk` selects an optional pinned stock-ACDB
  PCM HAL/policy with `JASON_AUDIO_SPEAKER=true` (now the default; explicit
  false is the diagnostic fallback). The manual
  `jason-radio-probe` queries real DMS revision only after existing IPC/
  storage/ONLINE gates, without starting RIL or voting for modem. Its
  explicit publication option is not cellular support. Real-code host
  tests pass for both candidates and both product choices; no Android
  target compilation was run by this repair. Camera ownership now passes
  device readback; physical Home and camera HALs remain open. See the
  [speaker/radio guide](../../../docs/advanced/software/jason-audio-radio.md).
- **WLAN passes a live authenticated connection and warm-toggle test.**
  The later user-built Binder/property fixes pass target provider/PM
  checks and modem reaches ONLINE. Missing stock IPC security setup had
  left CNSS blocked in `wait_for_irsc_completion`; the private stage now
  pins original `irsc_util` and `sec_config` (52 files total), and the
  supervisor loads the policy once before QMI clients. Wi-Fi loading
  requests that same provider-gated startup. The init fragment separates
  the global framework WPA socket, direct interface sockets and UID1000
  client sockets. A temporary live test passes framework scans,
  WPA2-PSK/CCMP, DHCP/DNS/default route and one off/on reconnect; the user
  confirms seeing hotspots and connecting on 2026-12-05. The underlying
  system WPA binary retains its original SHA-256. The connected phone
  intentionally retains a temporary executable bind; the integrated
  cold-boot path still needs matching user-built boot/system images.
  `frameworks-base-wifi-monitor-retry.patch` also prevents a failed first
  control connection from removing the monitor needed for retry; its
  actual-method JDK6 regression passes, target framework rebuild pending.
  No Android module/image build or flash was run. Physical audio, hardware
  Home and RIL/baseband remain open. See
  [latest runtime findings](../../../docs/devices/jason/quirks.md#runtime-hardware-follow-up-2026-12-05).

- **Earlier PM capability verification exposed the Binder gate.**
  The later flashed image starts PM as UID1000 with exactly capability
  0x400, and has a standard navigation bar. The real provider gate passes,
  then `--manager` sends a malformed transaction because C `binder_call`
  inserts four bytes of alignment padding. The platform preparation helper
  now applies the follow-up wire-layout patch plus an exact PM property
  permission patch. Opt-in init grants GID3010 access to the two wake-lock
  nodes; ueventd adds stock audio-calibration/RTAC/QSEE/Goodix owners.
  Host regression checks pass. The updated platform/init rules still need
  the user's matching boot/system rebuild; Wi-Fi/audio/physical Home/RIL
  are not declared working. See
  [runtime follow-up](../../../docs/devices/jason/quirks.md#runtime-hardware-follow-up-2026-12-05).

- **Runtime follow-up exposes the next actual peripheral gates.** A target
  test now starts RMT/TFTP/PD with matching private-runtime hashes. Source
  fixes cover canonical `/system/vendor` mount targets, init's umask 077,
  RFS traversal/UID2903 directories and the measured PD instance 0x101.
  PM's original ext4 file capability was lost during extraction: the new
  `jason-pm-launch` retains only NET_BIND_SERVICE under UID1000, pending
  target rebuild/exec and registration tests. WLAN still has no working
  interface. Installed HOME layouts still receive no physical HOME events
  in the bounded sample; the stock internal-input `.idc` and a standard
  navigation-bar overlay are now included as an interim path, pending a
  system build. Physical audio and RIL remain unimplemented. See
  [runtime findings](../../../docs/devices/jason/quirks.md#runtime-hardware-follow-up-2026-12-05).

- **Latest target follow-up supersedes the earlier hardware baseline.**
  User-flashed data is now ext4 userdata (50.3 GiB), emulated storage is
  configured, ADSP/CDSP are ONLINE and the ALSA sound card is registered.
  WLAN still has no `wlan0`; audio uses the discard HAL and RIL is disabled.
  ICNSS debug statistics confirm zero SERVER_ARRIVE/FW_READY events, and
  the actual firmware JSON places wlan/fw in modem/wlan_pd. Peripheral
  manager/PD-mapper/CNSS startup is now wired through the private ARM64
  runtime, independent vendor Binder and provider-gated supervisor;
  target linking and daemon/WLAN testing remain pending. Only the logdw
  bridge joins default boot; modem-start services require explicit opt-in.
  See [peripheral integration](../../../docs/advanced/software/stage-jason-peripherals.md).
  Device-named Synaptics/
  Goodix layouts now correct 102 from MOVE_HOME to HOME in source and
  pass KitKat's actual validatekeymaps parser plus product imports.
  This key fix needs a new system build and physical
  press/release verification; no build, flash or restart was run here.
  See [current findings](../../../docs/devices/jason/quirks.md#full-image-hardware-follow-up-2026-12-05).

- **Bare `make` now has a full AOSP product definition.** `full_jason.mk`
  defaults to `full_base.mk`, including Settings/SystemUI/Launcher2/LatinIME
  and the standard non-telephony AOSP application set. This does not install
  every alternative/sample/test APK from the 84-module audit. It is AOSP,
  not a MIUI V5 build. No compilation was requested or run for this change.
- **WebView overlay is inherited once.** Full mode receives Chromium's
  overlay through `full_base.mk`/`generic_no_telephony.mk`; only the minimal
  mode adds it explicitly. The first full build exposed duplicate
  `webviewchromium_select_dialog_*` attributes from the former unconditional
  entry. Config-only evaluation now confirms one overlay in each mode
  (2026-12-04); the user must resume compilation to verify packaging.
- **Verified components are installed by default.** The corrected libhyb,
  EGL GPU-writer usage shim, gralloc.qcom PUT path and isolated Pie closure
  are selected without extra graphics switches. Required proprietary inputs
  still live beside the device tree; a missing allocator fails product
  parsing. Explicit JNI/dlopen libraries and default audio/local-time and
  software-keystore HALs complete the previously tested runtime closure.
- **Init now defines normal framework startup.** `init.rc` mounts ephemeral
  data/cache, prepares cpu/cpuacct and application directories, starts real
  native services and stock zygote/system_server, and uses the common
  generated `init.environ.rc` BOOTCLASSPATH. No diagnostic supervisor,
  private property server or test JAR is placed on the boot class path.
  The former ADB-only file is preserved as `init.stage1.rc`; export
  `JASON_BOOT_FRAMEWORK=false` before lunch to select it with `core.mk`.
- **The display hold is a development workaround.** `jason-bootdisplay`
  starts after `sys.boot_completed=1` as UID1000 with its own class-path
  JAR. It uses the same bright wake-lock API as the verified display
  session. `adb shell setprop persist.jason.keepawake 0` releases it;
  setting `1` enables it again. This new service/init combination has not
  been built or run. It is not a lights/power HAL or suspend/resume fix.
- **Backlight control is now wired in source (2026-12-05).** Read-only
  inspection of the user's full AOSP boot found no installed `lights.*.so`
  and `lcd-backlight/brightness` owned by root with mode 0644; UID1000
  could not control it. The new `lights.qcom` implements KitKat's backlight
  interface, scales 0..255 to the node's readable `max_brightness`
  (4095 on this target), and reports real I/O failures. `init.rc` grants
  system:system 0664 before zygote starts; `full_jason.mk` selects the
  module only in full-framework mode. Only C syntax and source wiring
  have been checked, not an ARM32 link or device execution. Keep the
  display hold until brightness, blank/unblank and wake are verified.
  Button/notification lights, auto-brightness and suspend remain open.
- **WLAN STA and logcat are wired in source (2026-12-05).** Full mode
  installs the hash-checked stock `qca_cld3_wlan.ko` (embedded name `wlan`),
  KitKat nl80211/qcwcn WPA/DHCP components, and a readiness service that
  requires a real `wlan0`. Firmware is mounted read-only at `/firmware`
  without covering the working GPU files; persist and factory MAC data
  are untouched. The jason-only logcat patch reads existing kmsg text
  with explicit metadata limits. Loader/parser/actual-logcat host fixtures
  and full/minimal product checks pass, not target WLAN or logcat execution.
  See [WLAN staging](../../../docs/advanced/software/stage-jason-wifi.md)
  and [logging/collector](../../../docs/advanced/software/jason-logcat.md).
- **Platform changes cannot live entirely in a device tree.** Run
  `python3 scripts/prepare-jason-kitkat.py --aosp /home/aosp-kitkat` from
  the project root, after WLAN staging/device-tree sync, to verify the
  paired Binder patches, JDK check, kmsg writer/reader, WLAN loader,
  Wi-Fi monitor retry and integer keystore VERIFY fix. Use `--apply`
  on a pristine/recognized partial source tree. All seven project groups
  pass exact source checks
  on the current checkout (2026-12-05). Other platform
  patches from maple are not silently applied to jason.
- **The flashed baseline runs the framework and root kmsg logcat.** User
  logs and read-only ADB on 2026-12-05 confirm boot completion and running
  system_server, SystemUI, Launcher and LatinIME. The WLAN module loads,
  but no `wlan0` appears and ADSP/CDSP remain OFFLINING. Audio still uses
  the discard HAL; RIL is deliberately disabled. New ADSP/CDSP early-boot
  writes restore missing stock init steps, but are untested on the phone.
- **Full mode now selects real data and internal emulated storage.**
  `JASON_DATA_MODE=userdata` is the default for the next build. The measured
  existing ext4 userdata filesystem is essentially empty and reports
  50.3 GiB usable under temporary read-only/noload inspection; it was
  unmounted afterward. No format, resize or decrypt is added. The new
  storage fragment, native `sdcard` service, overlay and matching paths
  replace RAM-only data and the invalid `/storage/sdcard` definition.
  A mount-readiness gate preserves ADB and holds the framework on failure.
  Export `JASON_DATA_MODE=tmpfs` before lunch for disposable data instead.
  Both modes and minimal stage 1 pass host product parsing; persistent
  boot/media access are unverified. Recovery remains disabled and no
  userdata/cache image size is guessed. Rebuild boot and system together;
  see the [hardware follow-up](../../../docs/devices/jason/quirks.md#full-image-hardware-follow-up-2026-12-05).

## Historical stage-1 and isolated-test evidence

The following records describe the previous ADB-only image and temporary
test bundles. References to init starting only ADB mean `init.stage1.rc`;
they are not integrated-image verification of the new default above.

- **Status: root ADB, CPU PUT and GPU window tests pass (2026-12-03).**
  `full_jason-eng` is an AOSP support product, not a replacement for the
  cancro MIUI V5 framework/apps. Six ARM32 modules link, and supplied
  target logs show root ADB. After the module-selection property fix,
  the v3 trace verifies SDM660 gralloc loading and A512 firmware reset
  release. Fresh user-supplied hybtest stdout reports EGL 1.5, Adreno 512
  / GLES 3.2 and green readback `0,255,0,255` with GL error zero.
  Native AOSP KitKat gralloc/CPU readback and visible framebuffer PUT
  scanout also pass from user logs and colour confirmation. The platform
  EGL/GLES window probe subsequently passes twelve swaps, fourteen pixel
  checks and clean teardown; the user confirms colours and the yellow
  shader triangle. The later isolated SurfaceFlinger composition gate
  also passes (below), followed by bounded Dalvik/JNI/zygote preparation.
  MIUI allocator/UI, system_server/SystemUI, HWC and
  asynchronous fence/cancel paths remain unverified. The user now confirms
  live PAN makes Settings scrolling feel smoother, while desktop responsiveness
  remains unresolved; the full graphics product defaults to PAN.
- **Stage 1 stops at init/adb.** `androidboot.hardware=qcom` selects
  `init.qcom.rc`, `init.qcom.usb.rc` and `ueventd.qcom.rc`. System mounts
  read-only; `/data` is tmpfs. No real userdata/cache/persist or firmware
  partition is mounted and no Android framework service starts.
- **Only target kernel bytes are staged.** Use
  `tools/libhyb/stage-jason.py` with the audited jason `boot.img` and
  extracted `/system` contents. It keeps all 115 appended DTBs unchanged,
  selects `gralloc.sdm660.so` and includes the five A512 zap files.
  Proprietary inputs/outputs stay outside this source directory.
- **Graphics modules are registered; CPU PUT scanout is verified.** See the
  [graphics integration](graphics-README.md) for the six ARM32 modules,
  Pie handle layout, six locale hooks and MIUI allocator slots.
  `JASON_STAGE_GRAPHICS_CANDIDATES=true` stages blobs and selects
  `ro.hardware.gralloc=sdm660` for Pie libhardware;
  `JASON_ENABLE_GRAPHICS=true` installs the modules explicitly. Neither
  starts framework services. The optional ARM64 presenter remains
  disabled and its MDSS interface needs target verification.
- **A separate framebuffer probe is available.** `make jason-fbtest`
  builds the native allocator/readback and CPU-pattern panel diagnostic.
  It is included with graphics enabled but never runs automatically;
  see the [tool guide](../../../docs/advanced/software/jason-fbtest.md).
  Target allocation/readback and twelve PUT posts pass; the user confirms
  the changing colours. Closing fb0 may blank the panel after the test.
- **The independent probe passes GPU window swaps.** `make jason-egltest`
  builds a separate platform EGL/GLES2 client with native-window callbacks,
  shader/pixel checks and the verified PUT backend. See the
  [EGL test guide](../../../docs/advanced/software/jason-egltest.md).
  The user-supplied PID 3471 run and physical observation verify this
  diagnostic's synchronous GPU-render/CPU-copy PUT path (2026-12-03).
- **Deployment still needs measurements.** System by-name paths, UDC,
  SELinux policy loading and live partition capacities are unverified.
  A 2 GiB diagnostic system-image build budget is not partition evidence.
  Do not use a sibling-device flash recipe for this skeleton.
- **The separate isolated Binder gate passes.** The optional named modules
  `jason-binderprobe` and `jason-bindertest` do not install or start by
  default. The existing paired Binder patches are now applied in the
  local AOSP checkout, and the ARM32 test plus candidate
  `servicemanager`/`libbinder.so` build and pass offline symbol checks
  (2026-12-03). The independent probe must report protocol 8 before the
  supervisor launches that pair from `/data/local/tmp`. Local ADB now
  confirms protocol 8, registration/lookup, sixteen RPCs/callbacks, 32 FD
  deliveries and death cleanup on the support image, with four binary/
  library readback hashes matching (2026-12-03). MIUI runtime and
  framework remain unverified; the later isolated SurfaceFlinger gate
  passes. See the [tool guide](../../../docs/advanced/software/jason-bindertest.md).
- **The bounded cross-process BufferQueue gate passes.** `make jason-bqtest`
  builds a real BufferQueue/Surface producer-consumer test. Four CPU frames,
  eight EGL swaps, full remote readback, cancel/re-dequeue, reuse and resize
  pass on AOSP 4.4.4 with the EGL render-usage correction. The tested
  candidate shim is bound read-only only inside the supervisor's private
  mount namespace; the system file is unchanged. See the
  [BufferQueue guide](../../../docs/advanced/software/jason-bqtest.md) for
  the seven-file bundle, before/after failure evidence and exact limits.
- **Real SurfaceFlinger composition passes in isolation.** `make
  jason-sftest surfaceflinger libsurfaceflinger` adds the compositor/client
  after the matched Binder/gui/ui build. The nine-file standalone bundle
  uses private EGL and KitKat's existing framebuffer HAL fallback, no
  fake HWC. Eight scenarios pass full capture/fb0 readback and the user
  confirms movement/alpha/crop/hide/z-order (2026-12-03). See the
  [SF guide](../../../docs/advanced/software/jason-sftest.md) for exact
  build/deploy/cleanup evidence. Default init still starts only ADB;
  framework and MIUI integration are later gates.
- **Bounded Dalvik/JNI/zygote preparation passes twice (2026-12-04).**
  The optional `jason-frameworktest` and `jason-frameworkprobe` modules
  use a coherent native closure and Java-loaded JNI libraries. Real
  zygote preloads 2777 classes/274+31 resources and forks UID1000 probes
  with passing JNI/Parcel, input-open and tmpfs-data checks. Per-run
  cpu/cpuacct subtrees are reclaimed after descendants stop; global
  EGL/mounts/sockets and baseline group counts stay unchanged. See the
  [tool guide](../../../docs/advanced/software/jason-frameworktest.md).
  Init sources only prepare directories/environment/input permissions;
  they do not start Java services. Later bounded system_server gates
  pass as below; SystemUI, persistent storage, enforcing policy and
  donor MIUI runtime remain unverified.
- **Real netd passes a separate network-isolated gate (2026-12-04).**
  The optional `jason-netdtest` module and `netdtest/` collector/runner
  verify network/mount namespace separation before real netd startup.
  Three ndc query rounds pass with 23 candidate/five installed hashes,
  owned cleanup and unchanged global firewall/routes/policy rules/
  properties/helpers. Default init still starts no native network daemon.
  See the [netd guide](../../../docs/advanced/software/jason-netdtest.md);
  the later joint gate now passes NMS/netd and MountService/vold queries.
- **Real joint network/storage services pass to the audio boundary.**
  The optional `voldtest/` gate first passes three empty volume/ASEC
  query rounds with read-only/nodev storage and reduced capabilities.
  Framework `--storage-server` then passes real NMS/MountService plus
  display/input queries, ASEC scan return and NotificationManager
  registration (129 candidates/31 installed hashes, ten-PID cleanup).
  No physical volume is managed or mounted. That storage-only mode
  waits for absent native media/audio services; the newer media mode
  below passes this boundary. SystemUI/launcher and MIUI remain separate
  gates. See the
  [framework guide](../../../docs/advanced/software/jason-frameworktest.md)
  and [vold guide](../../../docs/advanced/software/jason-voldtest.md).
- **Real audio services pass with the default discard HAL.** Build
  `mediaserver audio.primary.default audio_policy.default local_time.default
  jason-frameworktest jason-frameworkprobe`; collector `--media-server`
  and runner `-MediaServer` add a privilege-restricted real mediaserver
  in its own HAL/config/device view. Three Java AudioService/AudioTrack
  rounds pass at 44100 Hz (140 candidate/31 installed hashes), and the
  main system_server thread reaches Looper (2026-12-04 UTC+8). A core
  diagnosed the initially omitted local-time HAL. No physical speaker,
  microphone, camera or vendor audio claim follows from discard output.
  The later real software-keystore gate passes encrypted CRUD/RSA and
  lock/unlock/reset after preserving integer Binder VERIFY responses.
  Application mode then uses a private standard zygote socket and shared
  BOOTCLASSPATH for installd/dexopt/VMs. Stock Process.start and three
  same-PID foreground AOSP Home rounds pass (144 candidate/58 installed
  hashes, all 27 APKs; 2026-12-04 UTC+8). The later passive Home observer
  exposes ordinary-app ION import denial and verifies private ION0664/
  KGSL0666 system:system nodes matching supplied target vendor rules.
  Three full screenshot/fb0 RGB pairs then pass; preview shows sample Home
  wallpaper/app-drawer icon. Product ueventd sources adopt those rules,
  while current global nodes remain unchanged and fb0 stays restricted.
  Physical Home viewing/interaction, SystemUI/IME and sustained
  framework/MIUI remain separate work; see the framework guide.
