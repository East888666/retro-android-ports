/* Exercise KitKat's actual byte-accounting and presentation bodies. */
#include <cassert>
#include <cstddef>
#include <sys/types.h>
#include <cstdio>

#define ALOGV(...) ((void)0)
struct AudioSystem { enum { SYNC_EVENT_PRESENTATION_COMPLETE }; };
struct Proxy {
    bool done = false;
    void setStreamEndDone() { done = true; }
};
struct Track {
    size_t mPresentationCompleteFrames = 0;
    Proxy proxy;
    Proxy *mAudioTrackServerProxy = &proxy;
    bool isOffloaded() const { return false; }
    void triggerEvents(int) { }
    bool presentationComplete(size_t framesWritten, size_t audioHalFrames)
    #include "jason-track-presentation.inc"
};
struct Mixer {
    size_t mBytesWritten = 0, mBytesRemaining = 4096;
    ssize_t result;
    ssize_t threadLoop_write() { return result; }
    void step() {
        mBytesRemaining = 4096;
        #include "jason-mixer-write.inc"
    }
};
int main()
{
    Mixer old;
    Track blocked[32];
    old.result = -5;
    for (int n = 0; n < 80; ++n) {
        old.step();
        for (auto &t : blocked) assert(!t.presentationComplete(old.mBytesWritten / 4, 4080));
    }
    assert(old.mBytesWritten == 0);
    Mixer fixed;
    Track draining[32];
    fixed.result = 4096; // HAL fixture verifies real paced failure returns.
    for (int n = 0; n < 80; ++n) {
        fixed.step();
        for (auto &t : draining) t.presentationComplete(fixed.mBytesWritten / 4, 4080);
    }
    for (auto &t : draining) assert(t.proxy.done);
    puts("PASS actual KitKat mixer/presentation bodies: old error return pins all 32 tracks; paced consumed buffers pass their drain deadline");
}
