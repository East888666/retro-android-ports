/* SPDX-License-Identifier: Apache-2.0 */
package retro.jason;

import android.app.ActivityManagerNative;
import android.app.ActivityManager.RunningAppProcessInfo;
import android.app.ActivityManager.RunningTaskInfo;
import android.app.IActivityManager;
import android.content.pm.ApplicationInfo;
import android.content.pm.IPackageManager;
import android.content.res.Configuration;
import android.hardware.display.IDisplayManager;
import android.hardware.input.IInputManager;
import android.os.ServiceManager;
import android.os.SystemClock;
import android.view.DisplayInfo;
import android.view.InputDevice;
import android.view.KeyCharacterMap;
import android.view.KeyEvent;
import java.io.File;
import java.io.FileOutputStream;
import java.util.List;

/** Read-only remote framework queries. No activities, input injection or ctl.*. */
public final class FrameworkQuery {
    private static void require(boolean value, String what) {
        if (!value) throw new AssertionError(what);
    }

    public static void main(String[] args) throws Exception {
        require(args.length == 1 || (args.length == 2
                && ("application".equals(args[1]) || "session".equals(args[1]))), "result path/mode");
        IActivityManager activity = ActivityManagerNative.getDefault();
        require(activity != null, "activity interface");
        Configuration config = activity.getConfiguration();
        require(config != null && config.screenWidthDp > 0 && config.screenHeightDp > 0,
                "ActivityManager remote configuration");
        IPackageManager packages = IPackageManager.Stub.asInterface(
                ServiceManager.checkService("package"));
        require(packages != null, "package interface");
        ApplicationInfo platform = packages.getApplicationInfo("android", 0, 0);
        require(platform != null && "android".equals(platform.packageName)
                && platform.uid == 1000, "PackageManager platform application");
        IDisplayManager displays = IDisplayManager.Stub.asInterface(
                ServiceManager.checkService("display"));
        require(displays != null, "display interface");
        DisplayInfo display = displays.getDisplayInfo(0);
        require(display != null && display.logicalWidth == 1080 && display.logicalHeight == 1920,
                "DisplayManager remote default display");
        IInputManager inputs = IInputManager.Stub.asInterface(ServiceManager.checkService("input"));
        require(inputs != null, "input interface");
        InputDevice virtual = null, power = null, touch = null;
        long deadline = SystemClock.uptimeMillis() + 2500;
        while (SystemClock.uptimeMillis() < deadline) {
            for (int id : inputs.getInputDeviceIds()) {
                InputDevice device = inputs.getInputDevice(id);
                if (device == null) continue;
                if (id == KeyCharacterMap.VIRTUAL_KEYBOARD) virtual = device;
                if ("qpnp_pon".equals(device.getName())) power = device;
                if ("synaptics_dsx".equals(device.getName())) touch = device;
            }
            if (virtual != null && power != null && touch != null) break;
            Thread.sleep(100);
        }
        require(virtual != null && power != null && touch != null, "remote input inventory");
        KeyCharacterMap map = virtual.getKeyCharacterMap();
        require(map != null && map.get(KeyEvent.KEYCODE_A, 0) == 'a'
                && map.get(KeyEvent.KEYCODE_A, KeyEvent.META_SHIFT_ON) == 'A',
                "virtual character map a/A");
        boolean[] supported = new boolean[1];
        require(inputs.hasKeys(power.getId(), InputDevice.SOURCE_ANY,
                new int[] {KeyEvent.KEYCODE_POWER}, supported) && supported[0],
                "qpnp_pon POWER mapping");
        require((touch.getSources() & InputDevice.SOURCE_TOUCHSCREEN) == InputDevice.SOURCE_TOUCHSCREEN,
                "touchscreen source");
        String result = "PASS queries: remote Activity/Package/Display/Input\n"
                + "ACTIVITY screenDp=" + config.screenWidthDp + "x" + config.screenHeightDp + "\n"
                + "PACKAGE android uid=" + platform.uid + " source=" + platform.sourceDir + "\n"
                + "DISPLAY id=0 " + display.logicalWidth + "x" + display.logicalHeight
                + " density=" + display.logicalDensityDpi + "\n"
                + "INPUT virtual=" + virtual.getId() + " a/A=OK power=" + power.getId()
                + " POWER=OK touch=" + touch.getId() + " sources=0x"
                + Integer.toHexString(touch.getSources()) + "\n";
        if (args.length == 2 && "application".equals(args[1])) {
            RunningAppProcessInfo home = null;
            for (RunningAppProcessInfo process : activity.getRunningAppProcesses()) {
                if ("com.example.android.home".equals(process.processName)) home = process;
            }
            require(home != null && home.pid > 0 && home.uid >= 10000
                    && home.importance == RunningAppProcessInfo.IMPORTANCE_FOREGROUND,
                    "actual foreground Home process");
            List<RunningTaskInfo> tasks = activity.getTasks(1, 0, null);
            require(tasks != null && tasks.size() == 1 && tasks.get(0).topActivity != null
                    && "com.example.android.home".equals(tasks.get(0).topActivity.getPackageName())
                    && tasks.get(0).numRunning > 0, "actual Home top task");
            result += "PASS application: real AMS Home process + foreground task\n"
                    + "HOME pid=" + home.pid + " uid=" + home.uid + " importance=" + home.importance
                    + " top=" + tasks.get(0).topActivity.flattenToShortString() + "\n";
        }
        if (args.length == 2 && "session".equals(args[1])) {
            List<RunningTaskInfo> tasks = activity.getTasks(1, 0, null);
            require(tasks != null && tasks.size() == 1 && tasks.get(0).topActivity != null
                    && tasks.get(0).numRunning > 0, "live foreground task");
            result += "PASS session: real AMS foreground task + display/input queries\n"
                    + "TOP component=" + tasks.get(0).topActivity.flattenToShortString() + "\n";
        }
        File temporary = new File(args[0] + ".tmp");
        FileOutputStream out = new FileOutputStream(temporary);
        out.write(result.getBytes("UTF-8"));
        out.close();
        require(temporary.renameTo(new File(args[0])), "atomic result publication");
        System.out.print(result);
        System.exit(0);
    }
}
