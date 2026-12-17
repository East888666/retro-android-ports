/* SPDX-License-Identifier: Apache-2.0 */
package retro.jason;

import android.os.Binder;
import android.os.Parcel;
import android.os.Process;
import java.io.*;
import java.nio.ByteBuffer;
import java.security.MessageDigest;
import javax.xml.parsers.DocumentBuilderFactory;

/** Bounded libcore/JNI probe, also invoked by the real zygote wire protocol. */
public final class FrameworkProbe {
    private static void require(boolean value, String what) {
        if (!value) throw new AssertionError(what);
    }

    public static void main(String[] args) throws Exception {
        require(args.length == 2, "mode and result path");
        final String mode = args[0];
        require(mode.equals("dalvik") || mode.equals("runtime") || mode.equals("zygote"), "mode");
        StringBuilder status = new StringBuilder();
        BufferedReader reader = new BufferedReader(new FileReader("/proc/self/status"));
        String line;
        while ((line = reader.readLine()) != null) {
            if (line.startsWith("Pid:") || line.startsWith("PPid:") || line.startsWith("Uid:") ||
                    line.startsWith("Gid:") || line.startsWith("Groups:")) status.append(line).append('\n');
        }
        reader.close();
        ByteBuffer buffer = ByteBuffer.allocateDirect(4096);
        buffer.putLong(0x123456789abcdef0L).flip();
        require(buffer.getLong() == 0x123456789abcdef0L, "direct native buffer");
        byte[] digest = MessageDigest.getInstance("SHA-256").digest("abc".getBytes("UTF-8"));
        require((digest[0] & 255) == 0xba && (digest[31] & 255) == 0xad, "SHA-256");
        require(DocumentBuilderFactory.newInstance().newDocumentBuilder().parse(
                new ByteArrayInputStream("<probe value='ok'/>".getBytes("UTF-8")))
                .getDocumentElement().getAttribute("value").equals("ok"), "XML/libcore");
        final int[] answer = new int[1];
        Thread worker = new Thread(new Runnable() {
            public void run() { for (int i = 1; i <= 1000; i++) answer[0] += i; }
        });
        worker.start(); worker.join();
        require(answer[0] == 500500, "Java threads");
        if (!mode.equals("dalvik")) {
            int expectedUid = mode.equals("zygote") ? 1000 : 0;
            require(Process.myUid() == expectedUid, "JNI UID");
            Parcel p = Parcel.obtain();
            Binder local = new Binder();
            p.writeInt(0x12345678); p.writeString("jason-Parcel"); p.writeStrongBinder(local);
            p.setDataPosition(0);
            require(p.readInt() == 0x12345678 && "jason-Parcel".equals(p.readString()) &&
                    p.readStrongBinder() == local && p.dataAvail() == 0, "JNI Parcel Binder round-trip");
            p.recycle();
            if (mode.equals("zygote")) {
                FileInputStream input = new FileInputStream("/dev/input/event0");
                input.close(); // Access check only: do not consume input events.
                File scratch = new File("/data/system/jason-frameworkprobe-" + Process.myPid());
                FileOutputStream output = new FileOutputStream(scratch);
                output.write(7); output.close();
                require(scratch.delete(), "system-owned data directory");
            }
            status.append("JNI pid=").append(Process.myPid()).append(" uid=").append(Process.myUid()).append('\n');
        }
        status.append("PASS ").append(mode).append(": libcore/direct-buffer/crypto/XML/threads");
        if (!mode.equals("dalvik")) status.append(" + JNI/Parcel/Binder");
        if (mode.equals("zygote")) status.append(" + uid1000/input/data access");
        status.append('\n');
        File result = new File(args[1]);
        File temporary = new File(args[1] + ".tmp");
        FileOutputStream out = new FileOutputStream(temporary);
        out.write(status.toString().getBytes("UTF-8")); out.close();
        require(temporary.renameTo(result), "atomic result publication");
        // Leave a bounded interval for the parent to collect /proc evidence.
        Thread.sleep(2500);
        System.exit(0);
    }
}
