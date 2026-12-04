# Beatmaker Cues 1.0.9 — Android random cues

The original dice roll reopened the audio file and scanned the whole song even
if the overview had already decoded it. Android's native AAC reader uses
MediaCodec and a bounded PCM page cache. Publishing the new cues before their
audio was ready could send the first pad hit to an empty page. The transport
would then fade to silence while the decoder sought to the cue.

- Android shows the real peaks from the opening playback pages and the areas
  the waveform scan has finished. Import and queue prefetch can complete the
  overview before playback, and the compact cache also serves repeat plays.
- The Android reader decodes compatible AAC-LC MP4 files in-process with
  Symphonia, keeping the same timeline for existing cues. Other formats use
  the platform decoder. All reads and decoding stay off the audio thread.
- A dice roll only shows new pads after their attacks and nearby playback
  frames are buffered. On a cold scan, the dice can request short windows
  across the song and find real attacks and zero crossings in each. Saved
  cues in the selected bank are warmed before playback with a bounded wait.
  Slowly decoded PCM can be reused from a bounded temporary file. The stereo
  playback cache is still 16 MiB.
- If any cue is cold, keep playing from the current position until the target
  audio is ready. It takes one press. A newer cue, a pause, or a song change
  cancels the pending jump.
- On Android, the saved session is available before the WebView starts the
  player, so reopening the app after an update doesn't replace saved cue banks
  or the queue with a blank session. The Android player also sends the saved
  cue bank with each song load so the cache can prepare those pads early.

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

`node scripts/check-android-waveform-startup.mjs --track=<title> --cold` also
checks that only real waveform peaks paint at startup and that the selected
saved bank is playable. Use an existing fixture without a prepared overview
for `--cold`, or `--prepared` to check a completed import/queue overview.
Use `--dice` to test the first random roll and pad hit.
