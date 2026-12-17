#!/system/bin/sh

package=com.android.camera2
receiver=com.android.camera.DisableCameraReceiver
launcher=com.android.camera.CameraLauncher

owner_launcher_state() {
    # Read the active package's owner-user block in KitKat's package dump.
    while IFS= read -r line; do
        case "$line" in
            "    User 0:"*) break ;;
            "Hidden system packages:") return ;;
        esac
    done
    while IFS= read -r line; do
        case "$line" in
            "      disabledComponents:") break ;;
            "    User "*|"Hidden system packages:") return ;;
        esac
    done

    receiver_finished=false
    launcher_disabled=false
    while IFS= read -r line; do
        case "$line" in
            "      $receiver") receiver_finished=true ;;
            "      $launcher") launcher_disabled=true ;;
            "      enabledComponents:") break ;;
            "      "*) ;;
            *) break ;;
        esac
    done
    if [ "$receiver_finished" = true ]; then
        if [ "$launcher_disabled" = true ]; then
            echo disabled
        else
            echo visible
        fi
    fi
}

# ActivityManager sets sys.boot_completed before sending BOOT_COMPLETED.
# The receiver disables itself after checking the camera and launcher alias.
# Back off on first boot while the receiver still has work to do.
for delay in 0 2 4 8 16 30; do
    if [ "$delay" -ne 0 ]; then
        /system/bin/sleep "$delay"
    fi
    state=$(/system/bin/dumpsys package "$package" | owner_launcher_state)
    case "$state" in
        visible) exit 0 ;;
        disabled)
            if result=$(/system/bin/pm enable --user 0 "$package/$launcher" 2>&1); then
                case "$result" in
                    *"new state: enabled")
                        /system/bin/log -t JasonCamera 'Restored Camera2 launcher for user 0'
                        exit 0
                        ;;
                esac
            fi
            /system/bin/log -p w -t JasonCamera "Could not restore Camera2 launcher: $result"
            exit 1
            ;;
    esac
done
/system/bin/log -p w -t JasonCamera 'Camera2 boot receiver did not finish during launcher recovery'
exit 1
