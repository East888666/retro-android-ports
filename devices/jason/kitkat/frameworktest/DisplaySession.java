/* SPDX-License-Identifier: Apache-2.0 */
package retro.jason;

import android.os.Binder;
import android.os.IBinder;
import android.os.IPowerManager;
import android.os.PowerManager;
import android.os.Process;
import android.os.ServiceManager;
import android.os.SystemClock;
import java.io.File;
import java.io.FileOutputStream;

/** Explicit screen wake lock, bounded or supervised; no settings/sysfs changes. */
public final class DisplaySession {
    public static void main(String[] args) throws Exception {
        if (args.length != 2 || Process.myUid() != 1000)
            throw new IllegalArgumentException("result path/seconds; UID1000 required");
        int seconds = Integer.parseInt(args[1]);
        if (seconds < 0 || seconds > 3600)
            throw new IllegalArgumentException("seconds must be 0 (supervised) or 1..3600");
        IPowerManager power = IPowerManager.Stub.asInterface(
                ServiceManager.checkService("power"));
        if (power == null) throw new IllegalStateException("power service missing");
        IBinder token = new Binder();
        power.acquireWakeLock(token, PowerManager.SCREEN_BRIGHT_WAKE_LOCK
                | PowerManager.ACQUIRE_CAUSES_WAKEUP, "jason-display-session", "android", null);
        try {
            if (!power.isScreenOn()) throw new IllegalStateException("screen remains off");
            String result = "PASS display wake lock: UID1000 SCREEN_BRIGHT_WAKE_LOCK; screenOn=true\n";
            File temporary = new File(args[0] + ".tmp");
            FileOutputStream out = new FileOutputStream(temporary);
            out.write(result.getBytes("UTF-8"));
            out.close();
            if (!temporary.renameTo(new File(args[0])))
                throw new IllegalStateException("wake-lock result publication failed");
            System.out.print(result);
            long deadline = SystemClock.elapsedRealtime() + seconds * 1000L;
            while (seconds == 0 || SystemClock.elapsedRealtime() < deadline) {
                if (seconds != 0 && !power.isScreenOn())
                    throw new IllegalStateException("screen turned off");
                Thread.sleep(500);
            }
        } finally {
            power.releaseWakeLock(token, 0);
        }
        System.exit(0);
    }
}
