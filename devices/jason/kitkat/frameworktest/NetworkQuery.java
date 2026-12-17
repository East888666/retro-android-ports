/* SPDX-License-Identifier: Apache-2.0 */
package retro.jason;

import android.net.InterfaceConfiguration;
import android.os.IBinder;
import android.os.INetworkManagementService;
import android.os.ServiceManager;
import android.os.SystemProperties;
import android.os.storage.IMountService;
import java.io.File;
import java.io.FileOutputStream;
import java.util.Arrays;

/** Exercise actual Binder -> NativeDaemonConnector -> real netd, read-only. */
public final class NetworkQuery {
    private static void require(boolean value, String what) {
        if (!value) throw new AssertionError(what);
    }

    public static void main(String[] args) throws Exception {
        require(args.length == 1 || (args.length == 2 && "storage".equals(args[1])), "result path/mode");
        IBinder binder = ServiceManager.checkService("network_management");
        require(binder != null && binder.queryLocalInterface(
                "android.os.INetworkManagementService") == null, "remote NMS Binder");
        INetworkManagementService network = INetworkManagementService.Stub.asInterface(binder);
        String[] interfaces = network.listInterfaces();
        require(interfaces != null && Arrays.asList(interfaces).contains("lo"), "private loopback");
        for (String name : interfaces) require("lo".equals(name) || "sit0".equals(name)
                || "ip6tnl0".equals(name) || "bonding_masters".equals(name), "private interface " + name);
        InterfaceConfiguration loopback = network.getInterfaceConfig("lo");
        require(loopback != null && loopback.getLinkAddress() != null
                && loopback.hasFlag("loopback"), "real loopback configuration");
        boolean forwarding = network.getIpForwardingEnabled();
        require(!forwarding, "forwarding disabled");
        require("isolated".equals(SystemProperties.get("debug.jason.private")), "private property mapping");
        SystemProperties.set("debug.jason.query", "readback");
        require("readback".equals(SystemProperties.get("debug.jason.query")), "Java property write/readback");
        String result = "PASS network: real remote NMS/netd\n"
                + "INTERFACES " + Arrays.toString(interfaces) + "\n"
                + "LOOPBACK " + loopback + "\nFORWARDING " + forwarding + "\n"
                + "PROPERTIES private Java setter/readback=OK\n";
        if (args.length == 2) {
            IBinder mountBinder = ServiceManager.checkService("mount");
            require(mountBinder != null && mountBinder.queryLocalInterface(
                    "IMountService") == null, "remote MountService Binder");
            IMountService mount = IMountService.Stub.asInterface(mountBinder);
            String[] containers = mount.getSecureContainerList();
            require(containers != null && containers.length == 0, "real empty vold ASEC list");
            require(mount.getVolumeList() != null, "MountService volume inventory");
            result += "PASS storage: real remote MountService/vold\nASEC count=0\n"
                    + "VOLUMES count=" + mount.getVolumeList().length
                    + " primaryState=" + mount.getVolumeState("/storage/sdcard") + "\n";
        }
        File temporary = new File(args[0] + ".tmp");
        FileOutputStream out = new FileOutputStream(temporary);
        out.write(result.getBytes("UTF-8")); out.close();
        require(temporary.renameTo(new File(args[0])), "atomic result publication");
        System.out.print(result);
        System.exit(0);
    }
}
