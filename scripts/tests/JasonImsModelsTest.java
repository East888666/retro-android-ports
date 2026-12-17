import com.android.internal.telephony.CallDetails;
import com.android.internal.telephony.CallModify;
import com.android.internal.telephony.ServiceStatus;
import java.lang.reflect.Constructor;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.Map;

/** Exercises the real model sources; no Android/telephony mocks. */
public class JasonImsModelsTest {
    private static void check(boolean ok, String reason) {
        if (!ok) throw new AssertionError(reason);
    }

    private static String descriptor(Class<?> type) {
        if (type.isArray()) return type.getName().replace('.', '/');
        if (!type.isPrimitive()) return "L" + type.getName().replace('.', '/') + ";";
        if (type == void.class) return "V";
        if (type == boolean.class) return "Z";
        if (type == byte.class) return "B";
        if (type == short.class) return "S";
        if (type == char.class) return "C";
        if (type == int.class) return "I";
        if (type == long.class) return "J";
        if (type == float.class) return "F";
        if (type == double.class) return "D";
        throw new AssertionError(type);
    }

    private static String parameters(Class<?>[] types) {
        StringBuilder result = new StringBuilder("(");
        for (Class<?> type : types) result.append(descriptor(type));
        return result.append(")").toString();
    }

    private static void printAbi(Class<?> type) {
        String owner = descriptor(type);
        for (Field field : type.getDeclaredFields()) {
            System.out.println("ABI|" + owner + "|F|" + field.getName() + "|"
                    + descriptor(field.getType()) + "|" + field.getModifiers());
        }
        for (Method method : type.getDeclaredMethods()) {
            System.out.println("ABI|" + owner + "|M|" + method.getName() + "|"
                    + parameters(method.getParameterTypes()) + descriptor(method.getReturnType())
                    + "|" + method.getModifiers());
        }
        for (Constructor<?> ctor : type.getDeclaredConstructors()) {
            System.out.println("ABI|" + owner + "|M|<init>|"
                    + parameters(ctor.getParameterTypes()) + "V|" + ctor.getModifiers());
        }
    }

    public static void main(String[] args) throws Exception {
        CallDetails defaults = new CallDetails();
        check(defaults.call_type == 10 && defaults.call_domain == 4, "unknown default call");
        check(defaults.getVideoPauseState() == 2, "default resumed");
        check(CallDetails.CALL_DOMAIN_UNKNOWN == 11 && CallDetails.CALL_DOMAIN_CS == 1
                && CallDetails.CALL_DOMAIN_PS == 2 && CallDetails.CALL_DOMAIN_AUTOMATIC == 3,
                "audited framework domains");
        check(CallDetails.CALL_TYPE_VOICE == 0 && CallDetails.CALL_TYPE_VT_TX == 1
                && CallDetails.CALL_TYPE_VT_RX == 2 && CallDetails.CALL_TYPE_VT == 3
                && CallDetails.CALL_TYPE_VT_NODIR == 4 && CallDetails.CALL_TYPE_SMS == 5
                && CallDetails.CALL_TYPE_VT_PAUSE == 6 && CallDetails.CALL_TYPE_VT_RESUME == 7,
                "audited framework call types");
        check(CallDetails.CALL_RESTRICT_CAUSE_NONE == 0 && CallDetails.CALL_RESTRICT_CAUSE_RAT == 1
                && CallDetails.CALL_RESTRICT_CAUSE_DISABLED == 2
                && CallDetails.EXTRA_TYPE_LTE_TO_IWLAN_HO_FAIL == 1, "restriction values");
        check("handoverInfo".equals(CallDetails.EXTRAS_HANDOVER_INFORMATION)
                && "isConferenceUri".equals(CallDetails.EXTRAS_IS_CONFERENCE_URI)
                && "parentCallId".equals(CallDetails.EXTRAS_PARENT_CALL_ID), "extras keys");
        defaults.setVideoPauseState(1);
        defaults.setVideoPauseState(99);
        check(defaults.getVideoPauseState() == 1, "invalid pause state rejected");
        defaults.setVideoPauseState(2);
        check(defaults.getVideoPauseState() == 2, "resume accepted");

        Map<String, String> values = new LinkedHashMap<String, String>();
        values.put("isConferenceUri", "true");
        values.put("parentCallId", "7");
        values.put("handoverInfo", "0");
        String[] extras = CallDetails.getExtrasFromMap(values);
        check(Arrays.equals(extras, new String[] {"isConferenceUri=true", "parentCallId=7",
                "handoverInfo=0"}), "all map entries retained (donor index bug fixed)");
        check(CallDetails.getExtrasFromMap(null) == null, "null extras map");
        check(CallDetails.getExtrasFromMap(new LinkedHashMap<String, String>()).length == 0,
                "empty extras map");
        defaults.setExtrasFromMap(values);
        check("7".equals(defaults.getValueForKeyFromExtras(defaults.extras, "parentCallId")),
                "extras lookup");
        String[] malformed = {null, "missing", "empty=", "many=x=y", "=x", "ok=yes"};
        check("yes".equals(defaults.getValueForKeyFromExtras(malformed, "ok")),
                "skip malformed extras");
        check(defaults.getValueForKeyFromExtras(malformed, "empty") == null
                && defaults.getValueForKeyFromExtras(malformed, "many") == null
                && defaults.getValueForKeyFromExtras(malformed, null) == null
                && defaults.getValueForKeyFromExtras(null, "ok") == null, "donor split behavior");

        CallDetails original = new CallDetails(3, 2, extras);
        original.localAbility = new ServiceStatus[] {new ServiceStatus()};
        original.peerAbility = new ServiceStatus[] {new ServiceStatus()};
        original.setVideoPauseState(1);
        CallDetails copy = new CallDetails(original);
        check(copy.call_type == 3 && copy.call_domain == 2 && copy.extras == extras
                && copy.localAbility == original.localAbility && copy.peerAbility == original.peerAbility
                && copy.getVideoPauseState() == 2, "donor shallow copy and pause reset");
        CallDetails nullCopy = new CallDetails((CallDetails) null);
        check(nullCopy.call_type == 0 && nullCopy.call_domain == 0 && nullCopy.extras == null
                && nullCopy.getVideoPauseState() == 2, "donor null copy semantics");
        original.setExtras(null);
        check(original.extras == null, "set null extras");

        CallModify modify = new CallModify();
        check(modify.call_details != null && modify.call_details.call_type == 10
                && modify.call_index == 0 && modify.error == 0 && !modify.error(), "modify defaults");
        String[] errors = {"E_RADIO_NOT_AVAILABLE", "E_GENERIC_FAILURE", "E_REQUEST_NOT_SUPPORTED",
                "E_CANCELLED", "E_UNUSED", "E_INVALID_PARAMETER", "E_REJECTED_BY_REMOTE",
                "E_IMS_DEREGISTERED"};
        int[] codes = {1, 2, 6, 7, 16, 27, 28, 29};
        for (int i = 0; i < codes.length; i++) {
            check(modify.convertErrorTypeToInt(errors[i]) == codes[i], "error mapping " + errors[i]);
            check(modify.convertErrorTypeToInt(errors[i].toLowerCase(java.util.Locale.US)) == codes[i],
                    "case insensitive error mapping");
            modify.error = codes[i];
            check(modify.error() == (codes[i] != 16), "E_UNUSED does not report failure");
        }
        check(modify.convertErrorTypeToInt(null) == 2
                && modify.convertErrorTypeToInt("unknown") == 2
                && modify.convertErrorTypeToInt("E_SUCCESS") == 2,
                "unknown error strings never become success");
        CallModify source = new CallModify(original, 7, 28);
        CallModify cloned = new CallModify(source);
        check(source.call_details == original && cloned.call_details != original
                && cloned.call_details.call_type == original.call_type
                && cloned.call_details.localAbility == original.localAbility
                && cloned.call_index == 7 && cloned.error == 28, "modify copy semantics");
        source.setCallDetails(null);
        check(source.call_details != null && source.call_details.call_type == 0, "null detail copy");
        ServiceStatus status = new ServiceStatus();
        check(!status.isValid && status.accessTechStatus == null && status.userdata == null,
                "service status not valid on allocation");
        ServiceStatus.StatusForAccessTech access = new ServiceStatus.StatusForAccessTech();
        check(access.registered == 0 && access.networkMode == 0 && access.status == 0,
                "access status defaults");
        access.networkMode = 14;
        access.registered = 2;
        access.restrictCause = 1;
        access.status = 3;
        check(access.toString().contains("mode = 14") && access.toString().contains("registered = 2"),
                "access diagnostics");
        printAbi(CallDetails.class);
        printAbi(CallModify.class);
        printAbi(ServiceStatus.class);
        printAbi(ServiceStatus.StatusForAccessTech.class);
        System.out.println("PASS IMS model semantics: donor defaults/copies/enums/errors, extras retention");
    }
}
