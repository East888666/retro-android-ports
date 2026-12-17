/* SPDX-License-Identifier: Apache-2.0 */
package retro.jason;

import android.os.IBinder;
import android.os.Process;
import android.os.ServiceManager;
import android.security.Credentials;
import android.security.KeyStore;
import android.security.IKeystoreService;
import com.android.org.conscrypt.NativeCrypto;
import java.io.File;
import java.io.FileOutputStream;
import java.util.Arrays;

/** Real Binder CRUD and software RSA in a fresh, disposable keystore. */
public final class KeystoreQuery {
    private static void require(boolean value, String what) {
        if (!value) throw new AssertionError(what);
    }

    public static void main(String[] args) throws Exception {
        try {
            run(args);
        } catch (Throwable failure) {
            // UID1000 cannot open this image's root-only kmsg logging node.
            failure.printStackTrace(System.err);
            System.exit(1);
        }
    }

    private static void run(String[] args) throws Exception {
        require(args.length == 1 && Process.myUid() == 1000, "system UID/result path");
        IBinder binder = ServiceManager.checkService("android.security.keystore");
        require(binder != null && binder.pingBinder()
                && "android.security.keystore".equals(binder.getInterfaceDescriptor())
                && binder.queryLocalInterface("android.security.keystore") == null,
                "live remote keystore");
        KeyStore store = KeyStore.getInstance();
        IKeystoreService remote = IKeystoreService.Stub.asInterface(binder);
        require(store.state() == KeyStore.State.UNINITIALIZED, "fresh uninitialized store");
        require(remote.verify("jason_missing", new byte[256], new byte[256]) == KeyStore.UNINITIALIZED,
                "Binder preserves uninitialized error code");
        require(!store.isHardwareBacked("RSA"), "software-only HAL");
        require(!store.contains(Credentials.LOCKDOWN_VPN), "no lockdown VPN key");
        String blob = "jason_diagnostic_blob", rsa = "jason_diagnostic_rsa";
        require(!store.contains(blob) && !store.contains(rsa), "fresh probe aliases");
        byte[] value = "jason temporary Binder round trip".getBytes("UTF-8");
        require(store.put(blob, value, KeyStore.UID_SELF, KeyStore.FLAG_NONE), "blob insert");
        require(store.contains(blob) && Arrays.equals(value, store.get(blob)), "blob readback");
        require(store.delete(blob) && !store.contains(blob), "blob deletion");
        // Stock KitKat verify() requires UNLOCKED even for FLAG_NONE keys.
        // Initialize only this fresh tmpfs user, then reset it before exit.
        String password = "jason-disposable-diagnostic-only";
        require(store.password(password) && store.isUnlocked(), "temporary store initialization");
        require(remote.verify("jason_missing", new byte[256], new byte[256]) == KeyStore.KEY_NOT_FOUND,
                "Binder preserves absent-key error code");
        require(store.put(blob, value, KeyStore.UID_SELF, KeyStore.FLAG_ENCRYPTED), "encrypted insert");
        require(store.lock() && store.state() == KeyStore.State.LOCKED && store.get(blob) == null,
                "encrypted blob inaccessible while locked");
        require(store.unlock(password) && Arrays.equals(value, store.get(blob)), "unlock and encrypted readback");
        require(store.delete(blob), "encrypted deletion");
        require(store.generate(rsa, KeyStore.UID_SELF, NativeCrypto.EVP_PKEY_RSA,
                2048, KeyStore.FLAG_ENCRYPTED, new byte[0][]), "software RSA-2048 generation");
        byte[] publicKey = store.getPubkey(rsa);
        require(publicKey != null && publicKey.length > 128, "RSA public key");
        // KitKat's raw RSA API requires one modulus-sized, unpadded block.
        byte[] message = new byte[256]; message[255] = 42;
        byte[] signature = store.sign(rsa, message);
        require(signature != null && signature.length == 256
                && remote.verify(rsa, message, signature) == KeyStore.NO_ERROR
                && store.verify(rsa, message, signature), "RSA sign/verify");
        message[255] ^= 1;
        require(remote.verify(rsa, message, signature) == KeyStore.SYSTEM_ERROR
                && !store.verify(rsa, message, signature), "RSA rejects changed message");
        require(store.delKey(rsa) && !store.contains(rsa), "RSA deletion");
        require(store.reset() && store.state() == KeyStore.State.UNINITIALIZED, "temporary credentials reset");
        String result = "PASS keystore: real remote CRUD + software RSA-2048 sign/verify/delete\n"
                + "UID=1000 state=UNINITIALIZED hardwareBacked=false lockdownVpn=false\n"
                + "RSA publicBytes=" + publicKey.length + " signatureBytes=" + signature.length + "\n"
                + "PASSWORD initialize/encrypt/lock/unlock/reset=OK (disposable tmpfs user only)\n"
                + "VERIFY codes uninitialized=3 missing=7 good=1 mismatch=4\n"
                + "LIMIT fresh tmpfs store; no TEE, hardware keys or persistent credentials\n";
        File temporary = new File(args[0] + ".tmp");
        FileOutputStream out = new FileOutputStream(temporary);
        out.write(result.getBytes("UTF-8")); out.close();
        require(temporary.renameTo(new File(args[0])), "atomic result publication");
        System.out.print(result);
        System.exit(0);
    }
}
