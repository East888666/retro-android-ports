#!/usr/bin/env python3
"""Execute the real WifiMonitor start method in a small host-Java fixture.

Use --docker-container for the existing JDK6 container when the modern host
has no JDK. No Android module build, device access or persistent output.
"""
import argparse
from pathlib import Path
import subprocess
import tempfile


def method(text):
    start = text.index('public synchronized void startMonitoring(String iface)')
    brace = text.index('{', start)
    level = 1
    end = brace + 1
    while level:
        if text[end] == '{':
            level += 1
        elif text[end] == '}':
            level -= 1
        end += 1
    return text[start:end]


HARNESS = r'''
import java.util.HashMap;
import java.util.Map;
public class WifiMonitorRetry {
    static final boolean DBG = false;
    static final String TAG = "fixture";
    static final int SUP_CONNECTION_EVENT = 1, SUP_DISCONNECTION_EVENT = 2;
    static class Log { static void d(String t, String s) {} static void e(String t, String s) {} }
    // Replace only the real scheduler: exercise every original retry, no delay.
    static class Thread { static void sleep(int ms) throws InterruptedException {
        if (ms != 1000) throw new AssertionError("unexpected delay");
    } }
    static class StateMachine { int event; void sendMessage(int e) { event = e; } }
    static class WifiMonitor { boolean mMonitoring; StateMachine mWifiStateMachine = new StateMachine(); }
    static class Native { int attempts; boolean connectToSupplicant() { return ++attempts > 6; } }
    static class MonitorThread { MonitorThread(Native n, WifiMonitorRetry m) {} void start() {} }
    Map<String, WifiMonitor> mIfaceMap = new HashMap<String, WifiMonitor>();
    Native mWifiNative = new Native();
    boolean mConnected;
    // SOURCE_METHOD
    static void check(boolean value, String why) { if (!value) throw new AssertionError(why); }
    public static void main(String[] args) {
        WifiMonitorRetry owner = new WifiMonitorRetry();
        WifiMonitor monitor = new WifiMonitor();
        owner.mIfaceMap.put("wlan0", monitor);
        owner.startMonitoring("wlan0");
        check(owner.mWifiNative.attempts == 6, "initial connection retries");
        check(monitor.mWifiStateMachine.event == SUP_DISCONNECTION_EVENT, "failure delivered");
        check(owner.mIfaceMap.get("wlan0") == monitor, "retry lost monitor registration");
        owner.startMonitoring("wlan0");
        check(owner.mConnected && monitor.mMonitoring, "retry did not connect");
        check(monitor.mWifiStateMachine.event == SUP_CONNECTION_EVENT, "success delivered");
        check(owner.mWifiNative.attempts == 7, "retry did not use native connection");
        owner.startMonitoring("wlan0");
        owner.startMonitoring("unknown");
        check(owner.mWifiNative.attempts == 7, "existing/unknown monitor made native request");
        System.out.println("PASS actual WifiMonitor method: failure, retry, success, connected and unknown interface");
    }
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--aosp', type=Path, required=True)
    parser.add_argument('--docker-container')
    parser.add_argument('--container-aosp', default='/srv/aosp-kitkat')
    args = parser.parse_args()
    aosp = args.aosp.resolve()
    project = aosp / 'frameworks/base'
    relative = 'wifi/java/android/net/wifi/WifiMonitor.java'
    current = (project / relative).read_text()
    original = subprocess.check_output(['git', 'show', 'HEAD:' + relative], cwd=project, text=True)
    # Container mounts this checkout, so temporary fixture sources/classes live
    # beneath it, then disappear. They are not any Android output directory.
    with tempfile.TemporaryDirectory(prefix='.jason-wifi-monitor-', dir=aosp) as temp:
        for name, source, success in [('fixed', current, True), ('original', original, False)]:
            directory = Path(temp) / name
            directory.mkdir()
            fixture = directory / 'WifiMonitorRetry.java'
            fixture.write_text(HARNESS.replace('// SOURCE_METHOD', method(source)))
            execution_dir = str(directory)
            prefix = []
            if args.docker_container:
                prefix = ['docker', 'exec', args.docker_container]
                execution_dir = args.container_aosp.rstrip('/') + '/' + str(directory.relative_to(aosp))
            subprocess.run(prefix + ['javac', '-d', execution_dir,
                           execution_dir + '/WifiMonitorRetry.java'], check=True,
                           capture_output=True, text=True, timeout=30)
            result = subprocess.run(prefix + ['java', '-cp', execution_dir, 'WifiMonitorRetry'],
                                    capture_output=True, text=True, timeout=30)
            if success:
                assert result.returncode == 0, result.stderr
                print(result.stdout.strip())
            else:
                assert result.returncode != 0 and 'retry lost monitor registration' in result.stderr, result.stderr
                print('PASS unpatched platform method reproduces lost-monitor retry failure')


if __name__ == '__main__':
    main()
