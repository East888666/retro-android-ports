/* SPDX-License-Identifier: Apache-2.0 */
package com.android.internal.telephony;

import java.util.Arrays;
import java.util.Map;

/**
 * Call metadata for the audited cancro MIUI V5 IMS client.
 * These are the donor framework values, not an inferred modem enum.
 * @hide
 */
public class CallDetails {
    public static final int CALL_DOMAIN_UNKNOWN = 11;
    public static final int CALL_DOMAIN_CS = 1;
    public static final int CALL_DOMAIN_PS = 2;
    public static final int CALL_DOMAIN_AUTOMATIC = 3;
    public static final int CALL_DOMAIN_NOT_SET = 4;
    public static final int CALL_TYPE_UNKNOWN = 10;
    public static final int CALL_TYPE_VOICE = 0;
    public static final int CALL_TYPE_VT_TX = 1;
    public static final int CALL_TYPE_VT_RX = 2;
    public static final int CALL_TYPE_VT = 3;
    public static final int CALL_TYPE_VT_NODIR = 4;
    public static final int CALL_TYPE_SMS = 5;
    public static final int CALL_TYPE_VT_PAUSE = 6;
    public static final int CALL_TYPE_VT_RESUME = 7;
    public static final int CALL_RESTRICT_CAUSE_NONE = 0;
    public static final int CALL_RESTRICT_CAUSE_RAT = 1;
    public static final int CALL_RESTRICT_CAUSE_DISABLED = 2;
    public static final int VIDEO_PAUSE_STATE_PAUSED = 1;
    public static final int VIDEO_PAUSE_STATE_RESUMED = 2;
    public static final String EXTRAS_HANDOVER_INFORMATION = "handoverInfo";
    public static final String EXTRAS_IS_CONFERENCE_URI = "isConferenceUri";
    public static final String EXTRAS_PARENT_CALL_ID = "parentCallId";
    public static final int EXTRA_TYPE_LTE_TO_IWLAN_HO_FAIL = 1;

    public int call_type;
    public int call_domain;
    public String[] extras;
    public ServiceStatus[] localAbility;
    public ServiceStatus[] peerAbility;
    private int mVideoPauseState = VIDEO_PAUSE_STATE_RESUMED;

    public CallDetails() {
        call_type = CALL_TYPE_UNKNOWN;
        call_domain = CALL_DOMAIN_NOT_SET;
    }

    public CallDetails(int type, int domain, String[] callExtras) {
        call_type = type;
        call_domain = domain;
        extras = callExtras;
    }

    public CallDetails(CallDetails other) {
        // Donor copy semantics are shallow; pause state starts resumed.
        // In particular, copying null leaves integer fields at Java defaults.
        if (other != null) {
            call_type = other.call_type;
            call_domain = other.call_domain;
            extras = other.extras;
            localAbility = other.localAbility;
            peerAbility = other.peerAbility;
        }
    }

    public static String[] getExtrasFromMap(Map<String, String> values) {
        if (values == null) {
            return null;
        }
        String[] result = new String[values.size()];
        int index = 0;
        for (Map.Entry<String, String> entry : values.entrySet()) {
            // The donor DEX never increments its index. Retain every entry.
            result[index++] = entry.getKey() + "=" + entry.getValue();
        }
        return result;
    }

    public String getValueForKeyFromExtras(String[] values, String key) {
        if (values != null) {
            for (String value : values) {
                if (value != null) {
                    String[] pair = value.split("=");
                    if (pair.length == 2 && pair[0].equals(key)) {
                        return pair[1];
                    }
                }
            }
        }
        return null;
    }

    public void setExtras(String[] values) {
        extras = values;
    }

    public void setExtrasFromMap(Map<String, String> values) {
        extras = getExtrasFromMap(values);
    }

    public int getVideoPauseState() {
        return mVideoPauseState;
    }

    public void setVideoPauseState(int state) {
        if (state == VIDEO_PAUSE_STATE_PAUSED || state == VIDEO_PAUSE_STATE_RESUMED) {
            mVideoPauseState = state;
        }
    }

    @Override
    public String toString() {
        // Diagnostics deliberately omit extras, which can contain SIP identities.
        return "CallDetails{type=" + call_type + ", domain=" + call_domain
                + ", pause=" + mVideoPauseState + ", local=" + Arrays.toString(localAbility)
                + ", peer=" + Arrays.toString(peerAbility) + "}";
    }
}
