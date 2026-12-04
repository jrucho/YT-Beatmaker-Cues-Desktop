//! In-process reader for ordinary audio-only AAC-LC MP4 files.
use std::{
    ffi::{c_char, CStr, OsStr},
    fs::File,
    num::NonZeroU32,
    os::unix::ffi::OsStrExt,
    panic::{catch_unwind, AssertUnwindSafe},
    ptr, slice,
};
use symphonia_codec_aac::AacDecoder;
use symphonia_core::{
    audio::{Audio, GenericAudioBufferRef},
    codecs::{
        audio::{AudioDecoder, AudioDecoderOptions},
        CodecParameters,
    },
    formats::{FormatOptions, FormatReader, SeekMode, SeekTo},
    io::{MediaSourceStream, MediaSourceStreamOptions},
    packet::Packet,
    units::{TimeBase, Timestamp},
};
use symphonia_format_isomp4::IsoMp4Reader;

const FRAMES: usize = 1024;
const END_OF_FILE: i64 = -1;
const UNSUPPORTED: i64 = -2;

pub struct AacReader {
    source: IsoMp4Reader<'static>,
    decoder: AacDecoder,
    first: Option<Packet>,
    track_id: u32,
    channels: usize,
    rate: u32,
}

impl AacReader {
    fn open(
        path: &OsStr,
        rate: u32,
        channels: usize,
        frames: u64,
        first_unit: &[u8],
    ) -> Option<Self> {
        let file = File::open(path).ok()?;
        let stream = MediaSourceStream::new(Box::new(file), MediaSourceStreamOptions::default());
        let mut source = IsoMp4Reader::try_new(stream, FormatOptions::default()).ok()?;
        // Let MediaCodec handle multi-track files and nonstandard time bases.
        let [track] = source.tracks() else {
            return None;
        };
        if track.time_base != Some(TimeBase::from_recip(NonZeroU32::new(rate)?))
            || track.num_frames != Some(frames)
        {
            return None;
        }
        let Some(CodecParameters::Audio(params)) = &track.codec_params else {
            return None;
        };
        let track_id = track.id;
        let decoder = AacDecoder::try_new(params, &AudioDecoderOptions::default()).ok()?;
        let first = source.next_packet().ok()??;
        // Confirm that Android's extractor and this demuxer agree on the
        // first access unit before reusing the platform's cue timeline.
        if first.pts != Timestamp::ZERO || first.data.as_ref() != first_unit {
            return None;
        }
        Some(Self {
            source,
            decoder,
            first: Some(first),
            track_id,
            channels,
            rate,
        })
    }

    fn next(&mut self, output: &mut [f32]) -> i64 {
        let packet = if let Some(first) = self.first.take() {
            first
        } else {
            match self.source.next_packet() {
                Ok(Some(packet)) => packet,
                Ok(None) => return END_OF_FILE,
                Err(_) => return UNSUPPORTED,
            }
        };
        let Ok(GenericAudioBufferRef::F32(pcm)) = self.decoder.decode_ref(&(&packet).into()) else {
            return UNSUPPORTED;
        };
        if pcm.frames() != FRAMES
            || pcm.num_planes() != self.channels
            || pcm.spec().rate() != self.rate
        {
            return UNSUPPORTED;
        }
        for (channel, dst) in output.chunks_exact_mut(FRAMES).enumerate() {
            let Some(src) = pcm.plane(channel) else {
                return UNSUPPORTED;
            };
            for (dst, sample) in dst.iter_mut().zip(src) {
                if !sample.is_finite() {
                    return UNSUPPORTED;
                }
                *dst = sample.clamp(-1.0, 32767.0 / 32768.0);
            }
        }
        packet.pts.get()
    }

    fn seek(&mut self, frame: i64) -> bool {
        let to = SeekTo::Timestamp {
            ts: Timestamp::new(frame),
            track_id: self.track_id,
        };
        if self.source.seek(SeekMode::Accurate, to).is_err() {
            return false;
        }
        self.first = None;
        self.decoder.reset();
        true
    }
}

/// Open a compatible MP4 reader, returning null if the platform should decode it.
///
/// # Safety
/// `path` must be null terminated. `first_unit` must point to `size` readable bytes.
#[no_mangle]
pub unsafe extern "C" fn beatmaker_aac_open(
    path: *const c_char,
    rate: u32,
    channels: usize,
    frames: u64,
    first_unit: *const u8,
    size: usize,
) -> *mut AacReader {
    catch_unwind(|| {
        let path = OsStr::from_bytes(CStr::from_ptr(path).to_bytes());
        AacReader::open(
            path,
            rate,
            channels,
            frames,
            slice::from_raw_parts(first_unit, size),
        )
        .map(|reader| Box::into_raw(Box::new(reader)))
        .unwrap_or(ptr::null_mut())
    })
    .unwrap_or(ptr::null_mut())
}

/// Decode one access unit into a planar buffer and return its frame position.
///
/// # Safety
/// The handle must be live and exclusive; output must hold `channels * 1024` floats.
#[no_mangle]
pub unsafe extern "C" fn beatmaker_aac_next(reader: *mut AacReader, output: *mut f32) -> i64 {
    catch_unwind(AssertUnwindSafe(|| {
        let reader = &mut *reader;
        reader.next(slice::from_raw_parts_mut(output, reader.channels * FRAMES))
    }))
    .unwrap_or(UNSUPPORTED)
}

/// Seek to a preroll position on the encoded timeline.
///
/// # Safety
/// The handle must be live and exclusively borrowed.
#[no_mangle]
pub unsafe extern "C" fn beatmaker_aac_seek(reader: *mut AacReader, frame: i64) -> bool {
    catch_unwind(AssertUnwindSafe(|| (*reader).seek(frame))).unwrap_or(false)
}

/// Release a reader handle.
///
/// # Safety
/// The handle must have been returned by `beatmaker_aac_open` and not yet closed.
#[no_mangle]
pub unsafe extern "C" fn beatmaker_aac_close(reader: *mut AacReader) {
    drop(Box::from_raw(reader));
}
