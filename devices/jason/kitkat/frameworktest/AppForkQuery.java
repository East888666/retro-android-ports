/* SPDX-License-Identifier: Apache-2.0 */
package retro.jason;

import android.os.Process;
import java.io.File;
import java.io.FileOutputStream;

/** Exercise stock Process.start and its reserved /dev/socket/zygote client. */
public final class AppForkQuery {
    public static void main(String[] args) {
        try {
            if (args.length != 2) throw new AssertionError("result and child-result paths");
            Process.ProcessStartResult child = Process.start("retro.jason.FrameworkProbe",
                    "jason-fw-app", 1000, 1000, new int[] {1003,1004},
                    0, 0, 19, null, new String[] {"zygote", args[1]});
            if (child.pid <= 0 || child.usingWrapper) throw new AssertionError("unwrapped child PID");
            String result = "PASS app fork: stock Process.start through reserved zygote socket\n"
                    + "CHILD pid=" + child.pid + " uid=1000 gid=1000 wrapper=false\n";
            File temporary = new File(args[0] + ".tmp");
            FileOutputStream out = new FileOutputStream(temporary);
            out.write(result.getBytes("UTF-8")); out.close();
            if (!temporary.renameTo(new File(args[0]))) throw new AssertionError("publish result");
            System.out.print(result);
            System.exit(0);
        } catch (Throwable failure) {
            failure.printStackTrace(System.err);
            System.exit(1);
        }
    }
}
