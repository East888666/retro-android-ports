/* Jason internal-codec speaker route, not the msm8998/TFA route. */
#ifndef JASON_SPEAKER_ROUTE_H
#define JASON_SPEAKER_ROUTE_H

#include <tinyalsa/asoundlib.h>

#define JASON_SPEAKER_CONTROLS 20
struct jason_speaker_route {
    struct mixer_ctl *ctl[JASON_SPEAKER_CONTROLS];
    int previous[JASON_SPEAKER_CONTROLS];
    unsigned int touched;
    int restore_error;
};

int jason_speaker_enable(struct mixer *mixer, struct jason_speaker_route *route);
int jason_speaker_disable(struct jason_speaker_route *route);

#endif
