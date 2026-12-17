/* SPDX-License-Identifier: Apache-2.0 */
package retro.jason;

import android.media.AudioFormat;
import android.media.AudioManager;
import android.media.AudioTrack;
import android.media.IAudioService;
import android.os.IBinder;
import android.os.ServiceManager;
import java.io.File;
import java.io.FileOutputStream;

/** Actual remote audio services and a short PCM track into the discard HAL. */
public final class MediaQuery {
    private static void require(boolean value, String what) {
        if (!value) throw new AssertionError(what);
    }

    public static void main(String[] args) throws Exception {
        require(args.length == 1, "result path");
        for (String name : new String[] {"audio", "media.audio_flinger", "media.audio_policy", "media.player", "media.camera"}) {
            IBinder binder = ServiceManager.checkService(name);
            require(binder != null && binder.pingBinder(), "live " + name);
        }
        IBinder binder = ServiceManager.checkService("audio");
        require(binder.queryLocalInterface("android.media.IAudioService") == null, "remote AudioService");
        IAudioService audio = IAudioService.Stub.asInterface(binder);
        int volume = audio.getStreamVolume(AudioManager.STREAM_MUSIC);
        int max = audio.getStreamMaxVolume(AudioManager.STREAM_MUSIC);
        require(max > 0 && volume >= 0 && volume <= max, "music volume inventory");
        int rate = AudioTrack.getNativeOutputSampleRate(AudioManager.STREAM_MUSIC);
        require(rate == 44100, "default HAL output rate");
        int minimum = AudioTrack.getMinBufferSize(rate, AudioFormat.CHANNEL_OUT_STEREO, AudioFormat.ENCODING_PCM_16BIT);
        require(minimum > 0, "minimum output buffer");
        byte[] pcm = new byte[Math.max(minimum * 4, 17640)];
        AudioTrack track = new AudioTrack(AudioManager.STREAM_MUSIC, rate,
                AudioFormat.CHANNEL_OUT_STEREO, AudioFormat.ENCODING_PCM_16BIT,
                pcm.length, AudioTrack.MODE_STATIC);
        int head;
        try {
            require(track.getState() == AudioTrack.STATE_NO_STATIC_DATA, "static track created");
            require(track.write(pcm, 0, pcm.length) == pcm.length, "PCM write");
            require(track.getState() == AudioTrack.STATE_INITIALIZED, "static track initialized");
            track.play();
            Thread.sleep(180);
            head = track.getPlaybackHeadPosition();
            require(head > 0 && head <= pcm.length / 4, "playback advanced within buffer");
            track.stop();
        } finally {
            track.release();
        }
        String result = "PASS media: real remote AudioService/AudioFlinger/AudioPolicyService\n"
                + "MUSIC volume=" + volume + " max=" + max + "\n"
                + "PCM rate=" + rate + " bytes=" + pcm.length + " playbackHead=" + head + "\n"
                + "LIMIT default discard HAL; no physical playback or recording\n";
        File temporary = new File(args[0] + ".tmp");
        FileOutputStream out = new FileOutputStream(temporary);
        out.write(result.getBytes("UTF-8")); out.close();
        require(temporary.renameTo(new File(args[0])), "atomic result publication");
        System.out.print(result);
        System.exit(0);
    }
}
