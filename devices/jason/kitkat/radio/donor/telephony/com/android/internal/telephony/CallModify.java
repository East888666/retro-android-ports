/* SPDX-License-Identifier: Apache-2.0 */
package com.android.internal.telephony;

/**
 * Call modification metadata matching the audited cancro MIUI V5 client.
 * @hide
 */
public class CallModify {
    // The donor exposes mutable static fields, not compile-time constants.
    public static int E_SUCCESS = 0;
    public static int E_RADIO_NOT_AVAILABLE = 1;
    public static int E_GENERIC_FAILURE = 2;
    public static int E_REQUEST_NOT_SUPPORTED = 6;
    public static int E_CANCELLED = 7;
    public static int E_UNUSED = 16;
    public static int E_INVALID_PARAMETER = 27;
    public static int E_REJECTED_BY_REMOTE = 28;
    public static int E_IMS_DEREGISTERED = 29;

    private static final String ERR_CANCELLED = "E_CANCELLED";
    private static final String ERR_GENERIC_FAILURE = "E_GENERIC_FAILURE";
    private static final String ERR_IMS_DEREGISTERED = "E_IMS_DEREGISTERED";
    private static final String ERR_INVALID_PARAMETER = "E_INVALID_PARAMETER";
    private static final String ERR_RADIO_NOT_AVAILABLE = "E_RADIO_NOT_AVAILABLE";
    private static final String ERR_REJECTED_BY_REMOTE = "E_REJECTED_BY_REMOTE";
    private static final String ERR_REQUEST_NOT_SUPPORTED = "E_REQUEST_NOT_SUPPORTED";
    private static final String ERR_UNUSED = "E_UNUSED";

    public CallDetails call_details;
    public int call_index;
    public int error;

    public CallModify() {
        this(new CallDetails(), 0);
    }

    public CallModify(CallDetails details, int index) {
        this(details, index, E_SUCCESS);
    }

    public CallModify(CallDetails details, int index, int failure) {
        call_details = details;
        call_index = index;
        error = failure;
    }

    public CallModify(CallModify other) {
        setCallDetails(other.call_details);
        call_index = other.call_index;
        error = other.error;
    }

    public void setCallDetails(CallDetails details) {
        call_details = new CallDetails(details);
    }

    public int convertErrorTypeToInt(String failure) {
        if (ERR_REJECTED_BY_REMOTE.equalsIgnoreCase(failure)) return E_REJECTED_BY_REMOTE;
        if (ERR_INVALID_PARAMETER.equalsIgnoreCase(failure)) return E_INVALID_PARAMETER;
        if (ERR_CANCELLED.equalsIgnoreCase(failure)) return E_CANCELLED;
        if (ERR_UNUSED.equalsIgnoreCase(failure)) return E_UNUSED;
        if (ERR_RADIO_NOT_AVAILABLE.equalsIgnoreCase(failure)) return E_RADIO_NOT_AVAILABLE;
        if (ERR_REQUEST_NOT_SUPPORTED.equalsIgnoreCase(failure)) return E_REQUEST_NOT_SUPPORTED;
        if (ERR_IMS_DEREGISTERED.equalsIgnoreCase(failure)) return E_IMS_DEREGISTERED;
        return E_GENERIC_FAILURE;
    }

    public boolean error() {
        return error != E_UNUSED && error != E_SUCCESS;
    }

    @Override
    public String toString() {
        return " " + call_index + " " + call_details + " " + error;
    }
}
