/*
 * Copyright (C) 2026 The Retro Android Ports Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

package android.telephony;

import android.content.Context;

/**
 * Single-SIM compatibility surface for the staged MIUI V5 IMS APK.
 *
 * This class deliberately implements only the ABI used by the donor IMS and
 * CSVT packages. It does not provide multi-SIM subscription emulation.
 * @hide
 */
public final class MSimTelephonyManager {
    private static final int PHONE_COUNT = 1;
    private final TelephonyManager mTelephonyManager;
    private static MSimTelephonyManager sInstance;

    public MSimTelephonyManager(Context context) {
        if (context == null) {
            throw new NullPointerException("context");
        }
        mTelephonyManager = TelephonyManager.from(context);
    }

    private MSimTelephonyManager() {
        mTelephonyManager = TelephonyManager.getDefault();
    }

    public static MSimTelephonyManager from(Context context) {
        return new MSimTelephonyManager(context);
    }

    public static MSimTelephonyManager getDefault() {
        synchronized (MSimTelephonyManager.class) {
            if (sInstance == null) {
                sInstance = new MSimTelephonyManager();
            }
            return sInstance;
        }
    }

    public int getPhoneCount() {
        return PHONE_COUNT;
    }

    public boolean isMultiSimEnabled() {
        return false;
    }

    public void listen(PhoneStateListener listener, int events) {
        if (listener == null) {
            throw new NullPointerException("listener");
        }
        if (listener.mSubscription != 0) {
            throw new IllegalArgumentException("Jason has only subscription 0");
        }
        mTelephonyManager.listen(listener, events);
    }
}
