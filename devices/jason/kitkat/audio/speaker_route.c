/* Stock 20.2.25 mixer_paths.xml "speaker" plus "deep-buffer-playback".
 * Every required control must exist. Restore only our controls, including
 * the partially written control when an ioctl fails. No global XML reset.
 */
#include <errno.h>
#include <stddef.h>
#include <string.h>
#include "speaker_route.h"

struct setting { const char *name; const char *text; int value; };
static const struct setting settings[] = {
    {"SpkrLeft WSA PA Gain", "G_0_DB", 0},
    {"SpkrRight WSA PA Gain", "G_0_DB", 0},
    {"RX4 Digital Volume", NULL, 60},
    {"RX5 Digital Volume", NULL, 60},
    {"INT4_MI2S_RX Channels", "Two", 0},
    {"RX4 MIX1 INP1", "RX4", 0},
    {"RX5 MIX1 INP1", "RX5", 0},
    {"COMP1 Switch", NULL, 1},
    {"COMP2 Switch", NULL, 1},
    {"SpkrLeft COMP Switch", NULL, 1},
    {"SpkrLeft BOOST Switch", NULL, 1},
    {"SpkrLeft VISENSE Switch", NULL, 1},
    {"SpkrLeft SWR DAC_Port Switch", NULL, 1},
    {"SpkrRight COMP Switch", NULL, 1},
    {"SpkrRight BOOST Switch", NULL, 1},
    {"SpkrRight VISENSE Switch", NULL, 1},
    {"SpkrRight SWR DAC_Port Switch", NULL, 1},
    {"SpkrLeft WSA PA Mute", NULL, 0},
    {"SpkrRight WSA PA Mute", NULL, 0},
    /* Exactly one PCM frontend/backend connection. */
    {"INT4_MI2S_RX Audio Mixer MultiMedia1", NULL, 1},
};

int jason_speaker_disable(struct jason_speaker_route *route)
{
    int error = 0;
    while (route->touched) {
        unsigned int i = --route->touched;
        int r = mixer_ctl_set_value(route->ctl[i], 0, route->previous[i]);
        if (r && !error) error = r < 0 ? r : -EIO;
    }
    if (error) route->restore_error = error;
    return route->restore_error;
}

int jason_speaker_enable(struct mixer *mixer, struct jason_speaker_route *route)
{
    unsigned int i;
    const unsigned int count = sizeof(settings) / sizeof(settings[0]);
    if (!mixer || route->touched || route->restore_error || count != JASON_SPEAKER_CONTROLS) return -EINVAL;
    /* Read the complete plan before the first write. In particular, do
     * not steal a frontend that was already routed by another owner. */
    for (i = 0; i < count; ++i) {
        struct mixer_ctl *ctl = mixer_get_ctl_by_name(mixer, settings[i].name);
        int value;
        if (!ctl || mixer_ctl_get_num_values(ctl) != 1) return -ENODEV;
        value = mixer_ctl_get_value(ctl, 0);
        if (value < 0) return value;
        if (i == count - 1 && value != 0) return -EBUSY;
        if (settings[i].text) {
            unsigned int j, enums = mixer_ctl_get_num_enums(ctl);
            if (mixer_ctl_get_type(ctl) != MIXER_CTL_TYPE_ENUM) return -EINVAL;
            for (j = 0; j < enums; ++j) {
                const char *name = mixer_ctl_get_enum_string(ctl, j);
                if (name && !strcmp(name, settings[i].text)) break;
            }
            if (j == enums) return -EINVAL;
        } else if (mixer_ctl_get_type(ctl) != MIXER_CTL_TYPE_BOOL &&
                   mixer_ctl_get_type(ctl) != MIXER_CTL_TYPE_INT) {
            return -EINVAL;
        }
        route->ctl[i] = ctl;
        route->previous[i] = value;
    }
    for (i = 0; i < count; ++i) {
        int r;
        route->touched = i + 1;
        r = settings[i].text ? mixer_ctl_set_enum_by_string(route->ctl[i], settings[i].text)
                             : mixer_ctl_set_value(route->ctl[i], 0, settings[i].value);
        if (r) {
            jason_speaker_disable(route);
            return r < 0 ? r : -EIO;
        }
    }
    return 0;
}
