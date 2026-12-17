#!/usr/bin/env python3
"""Check the single-SIM donor API shim without building Android."""
from pathlib import Path
import argparse
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = (ROOT / 'devices/jason/kitkat/radio/donor/telephony/android/telephony'
          / 'MSimTelephonyManager.java')
def run(args, cwd, prefix=()):
    result = subprocess.run(list(map(str, prefix)) + list(map(str, args)), cwd=cwd, text=True,
                           capture_output=True, timeout=45)
    if result.returncode:
        raise RuntimeError(result.stdout + result.stderr)
    return result.stdout


def main(aosp, docker_container):
    with tempfile.TemporaryDirectory(prefix='jason-ims-api-') as temp:
        root = Path(temp)
        src = root / 'src'
        classes = root / 'classes'
        for package in ('android/content', 'android/telephony'):
            (src / package).mkdir(parents=True, exist_ok=True)
        (src / 'android/content/Context.java').write_text('''package android.content;
public class Context {}
''')
        (src / 'android/telephony/PhoneStateListener.java').write_text('''package android.telephony;
public class PhoneStateListener { final int mSubscription;
 public PhoneStateListener() { this(0); }
 public PhoneStateListener(int subscription) { mSubscription = subscription; }
}
''')
        (src / 'android/telephony/TelephonyManager.java').write_text('''package android.telephony;
import android.content.Context;
public class TelephonyManager {
 public PhoneStateListener listener; public int events;
 public static TelephonyManager instance;
 public static TelephonyManager from(Context c) { return instance; }
 public static TelephonyManager getDefault() { return instance; }
 public void listen(PhoneStateListener l, int e) { listener = l; events = e; }
}
''')
        shutil_source = src / 'android/telephony/MSimTelephonyManager.java'
        shutil_source.write_bytes(SOURCE.read_bytes())
        test = src / 'ImsApiShimTest.java'
        test.write_text('''import android.content.Context;
import android.telephony.*;
public class ImsApiShimTest {
 public static void main(String[] args) {
  TelephonyManager.instance = new TelephonyManager();
  MSimTelephonyManager manager = new MSimTelephonyManager(new Context());
  if (manager.getPhoneCount() != 1 || manager.isMultiSimEnabled())
   throw new AssertionError("must expose one non-multi-SIM phone");
  PhoneStateListener listener = new PhoneStateListener(0);
  manager.listen(listener, 33);
  if (TelephonyManager.instance.listener != listener || TelephonyManager.instance.events != 33)
   throw new AssertionError("listener was not forwarded");
  try { manager.listen(new PhoneStateListener(1), 1); }
  catch (IllegalArgumentException expected) {
   System.out.println("PASS single-SIM manager/listener behavior"); return;
  }
  throw new AssertionError("secondary subscription was accepted");
 }
}
''')
        classes.mkdir()
        java_files = [src / 'android/content/Context.java',
                      src / 'android/telephony/PhoneStateListener.java',
                      src / 'android/telephony/TelephonyManager.java',
                      shutil_source, test]
        prefix = ['docker', 'exec', docker_container] if docker_container else []
        if docker_container:
            container_src = Path('/tmp/jason-ims-api-test')
            run(['mkdir', '-p', container_src], root, prefix)
            copied = subprocess.run(['docker', 'cp', str(src),
                                     docker_container + ':' + str(container_src)],
                                    text=True, capture_output=True, timeout=45)
            if copied.returncode:
                raise RuntimeError(copied.stdout + copied.stderr)
            run(['mkdir', '-p', container_src / 'classes'], root, prefix)
            java_files = [container_src / 'src/android/content/Context.java',
                          container_src / 'src/android/telephony/PhoneStateListener.java',
                          container_src / 'src/android/telephony/TelephonyManager.java',
                          container_src / 'src/android/telephony/MSimTelephonyManager.java',
                          container_src / 'src/ImsApiShimTest.java']
            container_classes = container_src / 'classes'
            run(['javac', '-source', '1.6', '-target', '1.6', '-d', container_classes]
                + java_files, root, prefix)
            print(run(['java', '-cp', container_classes, 'ImsApiShimTest'], root, prefix).strip())
        else:
            run(['javac', '-d', classes] + java_files, root)
            print(run(['java', '-cp', classes, 'ImsApiShimTest'], root).strip())

    # Keep the AOSP compatibility methods aligned with the audited donor.
    call = aosp / 'frameworks/opt/telephony/src/java/com/android/internal/telephony/Call.java'
    connection = aosp / 'frameworks/opt/telephony/src/java/com/android/internal/telephony/Connection.java'
    phone_base = aosp / 'frameworks/opt/telephony/src/java/com/android/internal/telephony/PhoneBase.java'
    listener = aosp / 'frameworks/base/telephony/java/android/telephony/PhoneStateListener.java'
    notifier = (aosp / 'frameworks/opt/telephony/src/java/com/android/internal/telephony'
               / 'DefaultPhoneNotifier.java')
    assert all(path.is_file() for path in
               (call, connection, phone_base, listener, notifier)), 'pass --aosp checkout path'
    call_text, conn_text = call.read_text(), connection.read_text()
    phone_base_text, listener_text = phone_base.read_text(), listener.read_text()
    for expected in ('String[] getConfUriList()', 'void setConfUriList(String[] confUriList)'):
        assert expected in call_text, expected
    for expected in ('public long mConnectTimeReal;', 'int getIndex() throws CallStateException',
                     'void setConnectTime(long timeInMillis)', 'void setCreateTime(long timeInMillis)',
                     'ANSWERED_ELSEWHERE', 'SRVCC_CALL_DROP',
                     'public CallDetails callDetails;', 'public CallModify callModifyRequest;'):
        assert expected in conn_text, expected
    assert 'public boolean isMpty;' in call_text
    for expected in ('protected final RegistrantList mCallModifyRegistrants = new RegistrantList();',
                     'protected final RegistrantList mModifyCallResponseRegistrants = new RegistrantList();',
                     'protected final RegistrantList mAvpUpgradeFailureRegistrants = new RegistrantList();'):
        assert expected in phone_base_text, expected
    assert 'PhoneStateListener(int subscription)' in listener_text
    assert 'public final int mSubscription;' in listener_text
    notifier_text = notifier.read_text()
    assert 'public DefaultPhoneNotifier()' in notifier_text
    assert '    DefaultPhoneNotifier()' not in notifier_text
    print('PASS donor Call/Connection/PhoneStateListener source ABI members')
    print('PASS donor IMS inherited fields and initialized registrant lists')
    print('PASS public DefaultPhoneNotifier constructor for cross-package donor subclass')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--aosp', type=Path, default=Path('/home/aosp-kitkat'))
    parser.add_argument('--docker-container')
    import shutil
    args = parser.parse_args()
    main(args.aosp.resolve(), args.docker_container)
