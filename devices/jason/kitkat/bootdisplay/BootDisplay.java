/* SPDX-License-Identifier: Apache-2.0 */
package retro.jason;

import android.os.Binder;
import android.os.IBinder;
import android.os.IPowerManager;
import android.os.PowerManager;
import android.os.Process;
import android.os.ServiceManager;
import android.os.SystemProperties;
import android.util.Log;

/** Development display hold; the Binder token is released on service death. */
public final class BootDisplay {
    public static void main(String[] args) throws Exception {
        if (Process.myUid() != Process.SYSTEM_UID) {
            throw new SecurityException("UID1000 required");
        }
        IPowerManager power = IPowerManager.Stub.asInterface(
                ServiceManager.checkService("power"));
        if (power == null) throw new IllegalStateException("power service missing");
        IBinder token = new Binder();
        boolean held = false;
        try {
            while (true) {
                boolean requested = SystemProperties.getBoolean("persist.jason.keepawake", false);
                if (requested && !held) {
                    power.acquireWakeLock(token, PowerManager.SCREEN_BRIGHT_WAKE_LOCK
                            | PowerManager.ACQUIRE_CAUSES_WAKEUP,
                            "jason-boot-display", "android", null);
                    held = true;
                    Log.i("JasonBootDisplay", "development screen hold acquired");
                } else if (!requested && held) {
                    power.releaseWakeLock(token, 0);
                    held = false;
                    Log.i("JasonBootDisplay", "development screen hold released");
                }
                Thread.sleep(1000);
            }
        } finally {
            if (held) power.releaseWakeLock(token, 0);
        }
    }
}
