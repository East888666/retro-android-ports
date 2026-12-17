/* SPDX-License-Identifier: Apache-2.0 */
package com.android.internal.telephony;

/**
 * Data exchanged with the audited cancro MIUI V5 IMS client.
 * Field names and descriptors are part of its binary interface.
 * A newly allocated object is invalid until the client fills it.
 * @hide
 */
public class ServiceStatus {
    public boolean isValid = false;
    public int type;
    public int status;
    public byte[] userdata;
    public StatusForAccessTech[] accessTechStatus;

    public static class StatusForAccessTech {
        public int networkMode;
        public int registered;
        public int restrictCause;
        public int status;

        @Override
        public String toString() {
            return " mode = " + networkMode + " Status = " + status
                    + " restrictCause = " + restrictCause + " registered = " + registered;
        }
    }
}
