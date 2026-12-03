# Beatmaker Cues 1.0.9 — Android random cues

The original dice roll reopened the audio file and scanned the whole song even
if the overview had already decoded it. Android's native AAC reader uses
MediaCodec and a bounded PCM page cache. Publishing the new cues before their
audio was ready could send the first pad hit to an empty page. The transport
would then fade to silence while the decoder sought to the cue.

- One background task provides the waveform overview and zero-crossing index.
  It starts on streamed tracks as soon as their audio is loaded. On long
  Android MediaCodec tracks, a short scan across the song can find the initial
  candidates while the full index is still being built.
- A dice roll only shows new pads after their attacks and nearby playback
  frames are buffered. Already decoded Android PCM can warm those frames
  without a second slow codec seek. This uses a bounded temporary file,
  leaves the original song alone, and keeps the 16 MiB stereo playback cache.
- If any cue is cold, keep playing from the current position until the target
  audio is ready. It takes one press. A newer cue, a pause, or a song change
  cancels the pending jump.
- On Android, the saved session is available before the WebView starts the
  player, so reopening the app after an update doesn't replace saved cue banks
  or the queue with a blank session.

Windows and Linux use the same paged playback engine for long files. They do
not use Android MediaCodec; for AAC, their fallback uses FFmpeg to decode to
PCM. A cold cue is still possible in the original shared engine, even if the
decoder is fast enough that it is less noticeable.

For a device or emulator check, import a long AAC test track with attacks
throughout into an isolated native Android latency-probe APK. With that
app's ID in `ANDROID_APPLICATION_ID` and the test device in `ANDROID_SERIAL`,
run `node scripts/check-android-random-cues.mjs --cold --track=<title>`. The
test rolls three times and checks that the first touch to each tested pad
reaches its new audio without a cache miss. The host timing includes adb and
WebView inspection overhead; it is not a finger-to-speaker measurement.
