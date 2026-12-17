# patches/kitkat

Changes this port makes to a pristine AOSP KitKat (`android-4.4.4_r2`)
checkout. Step-by-step build:
[`docs/advanced/build/kitkat.md`](../../docs/advanced/build/kitkat.md);
field lessons:
[`docs/advanced/porting-notes/kitkat.md`](../../docs/advanced/porting-notes/kitkat.md).
Same layout as [`patches/donut/`](../donut/README.md): each
`.patch` is a `git diff` against the named repo project, applied from that
project's root:

```sh
cd aosp-kitkat/system/core && git apply ../../patches/kitkat/<name>.patch
```

The graphics stack itself needs **no AOSP patches**: the Adreno 540 driver
runs in-process via [libhyb](../../docs/advanced/software/libhyb.md),
whose loader/EGL/gralloc/fbpresentd sources live in the device tree
(`devices/maple/kitkat/`) with the staged closure under
`vendor/sony/maple-hyb` and the NDK-built `fbpresentd` under
`vendor/sony/maple-bin`.

| Patch | Project | What |
| --- | --- | --- |
| `build-jdk-openjdk6.patch` | `build` | `core/main.mk`: accept OpenJDK 6 (Oracle JDK 6 uninstallable in 2026); version check below still enforces 1.6.x |
| `bionic-binder-uapi-64bit.patch` | `bionic` | `libc/kernel/common/linux/binder.h` as the 64-bit binder abi (protocol 8), the only one the 4.4 kernel speaks |
| `frameworks-native-binder-64bit.patch` | `frameworks/native` | libbinder and servicemanager on that abi, every pointer and offset the kernel sees is 64 bits. replaces `binder-uapi-64bit.patch`, reset both projects before applying |
| `frameworks-native-binder-call-wire.patch` | `frameworks/native` | Apply after the 64-bit Binder patch: pack C `BC_TRANSACTION` as 4+64 bytes and initialize all payload fields. Jason's peripheral checker exposed alignment padding as invalid handle/absurd data length; actual-transport host byte regression and later user-built target PM check pass (2026-12-05) |
| `frameworks-base-wifi-monitor-retry.patch` | `frameworks/base` | Retain the registered interface monitor after the initial control connection fails, so WifiStateMachine can retry instead of wedging at unknown iface/SupplicantStartingState. Real-method JDK6 failure/retry/success regression passes; original source fails the same test. Rebuilt framework target test pending |
| `frameworks-opt-telephony-jason-ims-models.patch` | `frameworks/opt/telephony` | Add the audited MIUI V5 `CallDetails`, `CallModify` and `ServiceStatus` data types to `telephony-common`; the runtime ABI follow-up keeps them in all patched product builds because `Connection` fields use these descriptors. Requires byte-identical device-tree files staged under `vendor/xiaomi/jason`. JDK6 semantics and 79 donor ABI members pass; this does not bind `ImsService` or close the remaining telephony/bearer ABI |
| `frameworks-base-jason-ims-api.patch` | `frameworks/base` | Jason + `JASON_IMS_DONOR=true` only: add the single-SIM `MSimTelephonyManager` shim and `PhoneStateListener(int)` constructor used by the donor IMS APK; host behavior/source checks pass, no framework build or handset validation |
| `frameworks-opt-telephony-jason-ims-api.patch` | `frameworks/opt/telephony` | Jason + `JASON_IMS_DONOR=true` only: add donor `Call` conference URI accessors, `Connection` time/index ABI members and disconnect causes; donor time setters remain logging no-ops and base `getIndex()` throws until a concrete IMS connection supplies an index. The 2026-12-08 19:20 log exposed a cross-package call from donor `ImsPhoneNotifier` to KitKat's package-private `DefaultPhoneNotifier()`; this patch now makes the no-argument constructor public without changing its behavior. Patch preparation/source checks pass; rebuild `telephony-common` and handset retest pending |
| `frameworks-opt-telephony-jason-ims-runtime-abi.patch` | `frameworks/opt/telephony` | Match inherited donor fields on `Call`, `Connection` and `PhoneBase`; initialize IMS call-modification registrant lists. Added after the 2026-12-08 19:40 DexOpt warnings; source checks pass, framework build and handset retest pending |
| `frameworks-opt-telephony-jason-ims-error-info.patch` | `frameworks/opt/telephony` | Add inherited public `Connection.errorInfo` exposed by donor `ImsConnection`; follows the 2026-12-08 20:14 DexOpt audit. Corrected hunk now passes the full Jason patch preflight; framework rebuild and warning-removal check pending. |
| `frameworks-opt-telephony-jason-ims-apn.patch` | `frameworks/opt/telephony` | Adds Jason IMS APN context initialization and APN-provider notification logging. The follow-up bearer gate controls whether that context is enabled; this first patch alone retains its original donor-property gate. |
| `frameworks-opt-telephony-jason-ims-preferred-apn.patch` | `frameworks/opt/telephony` | Jason donor only: if the persisted preferred APN cannot handle `default`, replace it with the first enabled APN that can; clear the stale preference if none exists. Added after the 2026-12-08 23:18 boot still loaded IMS APN ID1 as preferred. Patch preflight only; framework build and handset verification pending |
| `frameworks-opt-telephony-jason-ims-framework-bearer-gate.patch` | `frameworks/opt/telephony` | Enable the IMS `ApnContext` only when `ro.jason.ims.framework_bearer=true`. Added after the 2026-12-13 runtime-05 capture showed the IMS IPv6 bearer taking the single RIL slot and `cmnet` failing with status52. Apply after the preferred-APN patch so previously prepared trees can be updated in place. The Jason product defaults to true with QMID enabled. Set `JASON_IMS_FRAMEWORK_BEARER=false` for ordinary data tests with DATAD and RTPD off. Framework build and handset verification are pending. |
| `frameworks-opt-telephony-jason-network-mode.patch` | `frameworks/opt/telephony` | Jason QMI only: migrate the old mode 0 once before constructing the RIL and replay the saved preference on RIL reconnect. Apply through `prepare-jason-kitkat.py`; handset retest pending. |
| `packages-services-telephony-jason-network-mode.patch` | `packages/services/Telephony` | Jason QMI only: use the 4G label and update the preference only after the modem confirms the new mode. Apply after the IMS bind patch via `prepare-jason-kitkat.py`; handset retest pending. |
| `frameworks-base-jason-ims-runtime-abi.patch` | `frameworks/base` | Expose `PhoneStateListener.mSubscription` with donor public visibility after DexOpt reported cross-package access denied; source-only, rebuild and handset retest pending |
| `packages-services-telephony-jason-ims-bind.patch` | `packages/services/Telephony` | When `ro.jason.ims.donor=true`, `PhoneGlobals` binds the exported donor service and registers its audited Binder listener. A `NOT_REGISTERED` callback or an initial state from donor Binder transaction 4 is held pending until LTE is in service; request26 state1 is then submitted once. The one-shot query covers the 2026-12-17 boot where the donor consumed its first registration event before the listener attached. The updated `PhoneGlobals` compiles under JDK6; the 2026-12-17 00:27 handset log confirms the initial query and request26 after LTE service. Handset log 2026-12-10 00:43:39–00:46:06 confirms the gate fired after LTE attach and the donor read IMSS IMS/VoLTE enabled, and IMSA stayed unregistered. The 2026-12-10 18:01–18:07 receive-instrumented log confirms no PDP frame reached the DCM listener. Patch preflight passed. The LTE gate is device-verified and IMS registration remains unresolved |
| `system-core-liblog-kmsg-fallback.patch` | `system/core` | `liblog/logd_write.c`: the 4.4 kernel has no logger driver (`/dev/log`), so every `ALOG*` is written to `/dev/kmsg` as a `<level>Tag[pid]: msg` line (`dmesg`). This is also where the newer 32-bit libraries loaded by libhyb log from. Taimen port. **The node has to be writable by the caller**: the kernel brings `/dev/kmsg` up `0600 root`, and liblog silently drops every line when its `open()` fails EACCES — the device tree's `init.rc` chmods it to `0622` (see the porting notes) |
| `system-core-liblog-kmsg-terminator.patch` | `system/core` | always terminate a kmsg record with `\n` — without it the kernel joins the next message onto the previous line. Apply **after** the fallback patch. Taimen port |
| `system-core-logcat-jason-kmsg-reader.patch` | `system/core` | Jason-only logcat text reader for the existing kmsg fallback; reuses filters/formats/file rotation, reports merged/lost metadata, rejects unsupported clear/binary/events/size operations. Device headers must be synced first; host fixtures pass, target build/read pending |
| `system-core-init-peripheral-property.patch` | `system/core` | Allow UID1000 to set exactly `vendor.peripheral.modem.state`, retaining MAC checks; stock PM logs permission denied under old init. No blanket vendor namespace or group-only grant; actual-body host allow/deny checks pass, later user-built init hash and modem ONLINE verified (2026-12-05) |
| `hardware-libhardware-legacy-wifi-loader-status.patch` | `hardware/libhardware_legacy` | Compare `driver_status` to `failed`, clear stale status before retry, and report insmod errors; used with Jason STA readiness service. Actual loader-body host fixtures pass, target WLAN pending |
| `system-core-elapsedrealtime-boottime.patch` | `system/core` | `libutils` `elapsedRealtime()` from `CLOCK_BOOTTIME` (KitKat's `/dev/alarm` does not exist on this kernel) + `init/util.c` reads the full 4 KiB kernel cmdline (maple's was truncated: `slot_suffix`, `serialno` were lost). Taimen port |
| `system-core-fsmgr-ext4-project-quota.patch` | `system/core` | `fs_mgr` clears `RO_COMPAT_PROJECT` from the `/data` superblock before mounting — a newer ROM (Lineage on slot B) may have set the project-quota feature, which the 4.4 kernel refuses; skipped with `metadata_csum` (would need a checksum rewrite). Taimen port |
| `dalvik-zygote-capset-v3.patch` | `dalvik` | Zygote's `setCapabilities` uses `capset` ABI v3 (64-bit masks) so `system_server` keeps `CAP_WAKE_ALARM`/`CAP_BLOCK_SUSPEND` (bits 35/36) — the v1 ABI truncates them. Pairs with the time patch below. Taimen port |
| `system-security-keystore-verify-response.patch` | `system/security` | Preserve the integer `ResponseCode` for Binder VERIFY; converting errors 3/4/7 to bool returns success 1. Found by negative RSA tests on jason; rebuild `libkeystore_binder`/keystore and both default/software HAL dependencies. Device verification recorded in jason quirks |
| `frameworks-base-time-without-dev-alarm.patch` | `frameworks/base` | `AlarmManagerService` runs on `*_ALARM` timerfds and sets the clock with `settimeofday` instead of KitKat's `/dev/alarm`; also `SystemClock`, `ZygoteInit` cap list and the `rtc-restore` service hook. Taimen port |
| `frameworks-base-jason-systemserver-wakelock-gid.patch` | `frameworks/base` | Add supplementary GID3010 to `system_server` so it can use Jason init's root:3010 0660 `/sys/power/wake_lock` and `wake_unlock` nodes; pairs with the boot-time permissions in `devices/jason/kitkat/init.rc`. Applied by `scripts/prepare-jason-kitkat.py`; target suspend verification pending |
| `frameworks-base-jason-configfs-usb-state.patch` | `frameworks/base` | Jason only: poll configfs UDC state and send normal USB state broadcasts so MediaProvider can start MTP; default to `mtp,adb` and normalize stale `adb`/`adb,adb` before setting `sys.usb.config`. Applied by `scripts/prepare-jason-kitkat.py`; compile and handset MTP verification pending |
| `frameworks-base-jason-clock-timerfd.patch` | `frameworks/base` | Jason alternative to the maple time patch: timerfd/epoll alarms, missing-driver-only settimeofday, atomic signed RTC-offset save and bits35/36 with KitKat max35 validator support. Uses epoll_create, not the unavailable epoll_create1. Actual native/JDK6 host fixtures pass; target rebuild/time/alarm/reboot checks pending |
| `system-core-jason-elapsedrealtime.patch` | `system/core` | Jason's narrow CLOCK_BOOTTIME elapsedRealtime change, paired with timerfd alarms and dalvik-zygote-capset-v3; does not include maple's init command-line edit. Alternative to the elapsedRealtime hunk of system-core-elapsedrealtime-boottime, not a patch to stack on it |
| `frameworks-base-disable-atlas.patch` | `frameworks/base` | backport Lollipop's `config.disable_atlas`: the asset atlas assumes GPU rendering and kills `system_server` when it can't build one (the fallback rendering path). Taimen port |
| `frameworks-base-hwui-gles2-cap.patch` | `frameworks/base` | `libs/hwui/Extensions.cpp`: cap the reported GL version at ES 2.0 — KitKat's hwui is only tested against ES2 behaviour; the newer driver advertises 3.2. Taimen port |
| `frameworks-base-input-dispatch-freeze-thaw.patch` | `frameworks/base` | `services/input/InputDispatcher.cpp/.h`: lift a dispatch freeze that outlives 10 s (WMS freezes around window transitions; a transition that never finishes left the dispatcher asleep with the UI accepting no touch) |
| `frameworks-base-keyguard-scrim-no-input.patch` | `frameworks/base` | `policy/.../KeyguardServiceDelegate.java`: never show the crash scrim, and make it `FLAG_NOT_TOUCHABLE`/`FLAG_NOT_FOCUSABLE` — a dead keyguard must not eat every input while the last frame stays on screen (kept after the glrenderd era: still a cheap safety net) |
| `frameworks-base-systemui-wallpaper-canvas-fallback.patch` | `frameworks/base` | `packages/SystemUI/.../ImageWallpaper.java`: fall back to the canvas wallpaper instead of throwing when EGL has no ES2 config (software-only GLES; the crash looped systemui and stranded a zombie KeyguardScrim eating all touch) |
| `hardware-libhardware-gralloc-fb-stride.patch` | `hardware/libhardware` | `modules/gralloc/gralloc.cpp`: report the kernel's `line_length` stride for `HW_FB` buffers (mdss pads 1080 RGBA lines to 1088; generic align-4 reported 1080 and every row sheared into a parallelogram). Still used by the `gralloc.default` fallback; `gralloc.maple` reports the QTI stride itself |
| `packages-apps-settings-kernel-version.patch` | `packages/apps/Settings` | `DeviceInfoSettings`: accept any compiler in the `/proc/version` regex — maple's kernel is clang-built, so About phone showed "Unknown" with the GCC-only pattern. Taimen port |
| `packages-apps-settings-baseband-overlay.patch` | `packages/apps/Settings` | Default-false resource allows Jason's overlay to retain the real modem-version field without advertising working telephony. Keeps gsm.version.baseband as the summary source; source/resource checks pass, rebuilt Settings UI pending |
| `packages-apps-settings-jason-ims-apn.patch` | `packages/apps/Settings` | Jason donor only: hides the radio button for IMS-only APN rows while leaving their text area available to open `ApnEditor`; ignores an unchanged preferred-APN write as a defensive guard. Added after the 2026-12-08 23:19 log showed APN ID4 being unchecked and IMS-only `CMCC IMS` ID1 selected, immediately followed by `DcTracker` tearing down the single IMS bearer. Source/patch preflight only; Settings build and handset verification pending |
| `packages-apps-settings-apn-noop-save.patch` | `packages/apps/Settings` | Skip `ApnEditor`'s provider update when every saved field still matches the carrier row. KitKat calls `validateAndSave()` on back and instance-state save; unconditional updates can emit APN notifications and trigger DCT cleanup even without edits. The 2026-12-08 23:45 capture opens row1 before two provider notifications, but does not log the save or field changes; exact causal attribution remains unverified. Patch preflight passes; no Settings build or handset verification |
| _(more expected)_ | — | init/vold/adbd/HAL hardening once measured on maple (cf. `patches/donut/` precedent). Note: the predicted mkbootimg `Image.gz-dtb`/base-0 backport was NOT needed (verified geometry) |

Notes:

- **Jason has an explicit measured subset.**
  `scripts/prepare-jason-kitkat.py --aosp /path/to/aosp-kitkat` checks
  `build-jdk-openjdk6`, the paired `bionic`/`frameworks-native` Binder
  patches and the C transaction packing follow-up, both kmsg writer
  patches followed by the jason-only logcat reader, the exact PM property
  permission, WLAN loader status handling, and the keystore integer VERIFY
  patch, Wi-Fi monitor retry and the default-false Settings baseband
  resource, the Jason clock/timerfd/BOOTTIME pair and Dalvik capset-v3, the
  property-gated donor IMS bind in `packages/services/Telephony`, and the
  Jason donor APN selector/editor safeguards in Settings.
  Sync the device headers and stage the audited WLAN inputs first;
  the helper checks both WLAN hashes. `--apply` preflights every group
  before applying missing patches;
  it accepts exact pristine/intermediate/final file contents against the
  project HEAD and refuses unknown edits without resetting them. The five
  groups from the earlier baseline matched on 2026-12-04; the expanded
  eleven-project series, including the donor IMS bind and APN selector fix,
  matches on 2026-12-08.
  Device-tree
  sync alone never applies platform patches. Maple's other patches remain
  separate; do not infer they were verified on jason. See the
  [full-product recipe](../../docs/advanced/build/kitkat.md#jason-full-aosp-product).
- The glrenderd-era patches (`device-generic-goldfish-glrenderd`,
  `frameworks-native-egl-glrenderd`,
  `frameworks-native-glconsumer-glgeterror-bound`, `sdk-glrenderd`,
  `system-core-glrenderd-fs-config`) and the `files/` overlay they needed
  (`RenderdStream.{cpp,h}`) were **deleted 2026-10-18** when the graphics
  stack moved to libhyb: stock KitKat's loader (`checkGlesEmulationStatus`)
  is already what the EGL patch restored, and the emulation GL libraries
  are no longer built at all. The removed patches live in git history and
  are still relevant to the poplar port, which keeps the old design.
- Patches track the exact tree that produces the boot-verified maple zip;
  they are plain diffs (no commit metadata) so they survive re-syncs.
- Do NOT commit blobs or full AOSP trees; `aosp-kitkat/` is gitignored.
