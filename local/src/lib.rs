//! Thread ownership, model verification and job lifetime belong to the Windows host.
use flate2::read::GzDecoder;
use std::{
    ffi::{CStr, c_char, c_void},
    io::Read,
    ptr, slice,
};
use tinyasr::{Files, Models, Transcription, Word, lid};
mod languages;

struct Engine {
    asr: Models,
    detector: Option<lid::Model>,
}

#[repr(C)]
pub struct Asset {
    bytes: *const u8,
    size: usize,
}

fn unpack(data: &[u8], limit: usize) -> Option<Vec<u8>> {
    let mut out = Vec::new();
    GzDecoder::new(data)
        .take(limit as u64 + 1)
        .read_to_end(&mut out)
        .ok()?;
    (!out.is_empty() && out.len() <= limit).then_some(out)
}

fn load(asr: &[u8], vad: &[u8], lid_data: Option<&[u8]>) -> Option<Engine> {
    let weights = unpack(asr, 128 << 20)?;
    let speech = unpack(vad, 16 << 20)?;
    let mut model = Models::load(Files {
        asr: &weights,
        vad: &speech,
    })
    .ok()?;
    model.set_threads(4);
    let detector = if let Some(data) = lid_data {
        let mut d = lid::Model::from_bytes(&unpack(data, 32 << 20)?).ok()?;
        d.set_vad(&speech).ok()?;
        d.set_threads(2);
        Some(d)
    } else {
        None
    };
    Some(Engine {
        asr: model,
        detector,
    })
}

// SAFETY: the C caller pins the verified buffers for this call and serializes
// all access to the returned opaque handle, including destruction.
#[unsafe(no_mangle)]
unsafe extern "C" fn blood_tiny_open(assets: *const Asset, count: usize) -> *mut Engine {
    if !(2..=3).contains(&count) || assets.is_null() {
        return ptr::null_mut();
    }
    let inputs = unsafe { slice::from_raw_parts(assets, count) };
    let bytes = |a: &Asset| unsafe { slice::from_raw_parts(a.bytes, a.size) };
    load(
        bytes(&inputs[0]),
        bytes(&inputs[1]),
        inputs.get(2).map(bytes),
    )
    .map_or(ptr::null_mut(), |m| Box::into_raw(Box::new(m)))
}

#[unsafe(no_mangle)]
unsafe extern "C" fn blood_tiny_close(model: *mut Engine) {
    if !model.is_null() {
        drop(unsafe { Box::from_raw(model) });
    }
}

fn pcm16(bytes: &[u8], samples: &mut [f32]) {
    for (pair, sample) in bytes.chunks_exact(2).zip(samples) {
        *sample = f32::from(i16::from_le_bytes([pair[0], pair[1]])) / 32768.0;
    }
}

fn append(text: &mut String, words: Vec<Word>) {
    for word in words {
        if word.text.is_empty() {
            continue;
        }
        if !word.join && !text.is_empty() && !text.ends_with('\n') {
            text.push(' ');
        }
        text.push_str(&word.text);
    }
}

// Return the same transcript envelope as the remote worker, including silence.
fn reply(text: &str, out: &mut [u8]) -> usize {
    let mut json = String::from("{\"text\":\"");
    for ch in text.chars() {
        match ch {
            '"' | '\\' => {
                json.push('\\');
                json.push(ch);
            }
            '\n' => json.push_str("\\n"),
            '\r' => json.push_str("\\r"),
            '\t' => json.push_str("\\t"),
            '\x00'..='\x1f' => return 0,
            _ => json.push(ch),
        }
    }
    json.push_str("\"}");
    if json.len() > out.len() {
        return 0;
    }
    out[..json.len()].copy_from_slice(json.as_bytes());
    json.len()
}

fn glossary(rules: &str) -> Vec<&str> {
    rules
        .lines()
        .filter_map(|line| {
            let (from, to) = line.split_once('=')?;
            let term = to.trim();
            (!from.trim().is_empty() && !term.is_empty() && term.len() <= 120).then_some(term)
        })
        .take(128)
        .collect()
}

// The UI owns the job until its worker exits. The callback reads only the
// job's atomic cancellation flag. A preview never commits to another session.
#[unsafe(no_mangle)]
unsafe extern "C" fn blood_tiny_run(
    model: *const Engine,
    lang: *const c_char,
    rules: *const c_char,
    audio: *const u8,
    size: usize,
    preview: i32,
    cancel: extern "C" fn(*mut c_void) -> i32,
    context: *mut c_void,
    output: *mut u8,
    capacity: usize,
) -> usize {
    if model.is_null() || size == 0 || size % 2 != 0 {
        return 0;
    }
    let Ok(language) = unsafe { CStr::from_ptr(lang) }.to_str() else {
        return 0;
    };
    let Ok(rules) = unsafe { CStr::from_ptr(rules) }.to_str() else {
        return 0;
    };
    let beam = if preview != 0 {
        1
    } else {
        tinyasr::DEFAULT_BEAM
    };
    let engine = unsafe { &*model };
    let pcm = unsafe { slice::from_raw_parts(audio, size) };
    let mut samples = vec![0.; size / 2];
    pcm16(pcm, &mut samples);
    let hints = glossary(rules);
    let decode = |slice: &[f32], lang: &str| {
        if cancel(context) != 0 {
            return None;
        }
        let mut task = Transcription::new(&engine.asr, lang, beam).ok()?;
        if preview == 0 {
            task.set_context_phrases(&hints, tinyasr::DEFAULT_CONTEXT_SCORE);
        }
        let mut words = Vec::new();
        for block in slice.chunks(3200) {
            if cancel(context) != 0 {
                return None;
            }
            task.push(block);
            for part in task.by_ref() {
                words.extend(part);
            }
        }
        task.finish();
        for part in task {
            if cancel(context) != 0 {
                return None;
            }
            words.extend(part);
        }
        Some(words)
    };
    let mut text = String::new();
    if matches!(language, languages::AUTO | languages::MIXED) {
        let Some(detector) = &engine.detector else {
            return 0;
        };
        let Some(ranges) = detector.speech_ranges(&samples) else {
            return 0;
        };
        let detect = |slice: &[f32], allowed: &'static [&'static str]| {
            if cancel(context) != 0 {
                return None;
            }
            // The VAD pass has already located speech. Avoid applying the
            // minimum speech length again to short word-aligned windows.
            let probs = detector.predict_parallel(slice, lid::Mode::Fast);
            let probs = detector.restrict(&probs, allowed);
            allowed
                .iter()
                .filter_map(|&candidate| {
                    let idx = detector
                        .languages()
                        .iter()
                        .position(|code| code == candidate)?;
                    Some((candidate, *probs.get(idx)?))
                })
                .max_by(|a, b| a.1.total_cmp(&b.1))
        };
        for (i, turn) in languages::turns(samples.len(), &ranges)
            .into_iter()
            .enumerate()
        {
            let audio = &samples[turn];
            let classify = |part: &[f32], allowed: &'static [&'static str]| {
                // Classify the voiced part of a complete turn, especially after
                // long leading silence. Short windows already use word times.
                let clip = if part.len() == audio.len() {
                    ranges.get(i).map_or(part, |&(a, b)| &samples[a..b])
                } else {
                    part
                };
                detect(clip, allowed)
            };
            let Some(words) = languages::recognize(audio, language, preview != 0, classify, decode)
            else {
                return 0;
            };
            append(&mut text, words);
        }
    } else {
        let Some(words) =
            languages::recognize(&samples, language, preview != 0, |_, _| None, decode)
        else {
            return 0;
        };
        append(&mut text, words);
    }
    reply(&text, unsafe {
        slice::from_raw_parts_mut(output, capacity)
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn full_pcm_range() {
        let samples: Vec<_> = (i16::MIN..=i16::MAX).flat_map(i16::to_le_bytes).collect();
        let mut floats = vec![0.0; 65536];
        pcm16(&samples, &mut floats);
        for (i, v) in floats.iter().enumerate() {
            assert_eq!(v * 32768., i as f32 - 32768.);
        }
    }
    #[test]
    fn silent_and_multilingual_results() {
        let mut out = [0; 128];
        let n = reply("", &mut out);
        assert_eq!(&out[..n], br#"{"text":""}"#);
        let mut text = String::new();
        let word = |s: &str, join| Word {
            text: s.into(),
            start: 0.,
            end: 1.,
            join,
        };
        append(&mut text, vec![word("Тест", false), word("!", true)]);
        append(&mut text, vec![word("\"C:\\тест\"\nYes", false)]);
        let n = reply(&text, &mut out);
        assert_eq!(
            &out[..n],
            r#"{"text":"Тест! \"C:\\тест\"\nYes"}"#.as_bytes()
        );
        assert_eq!(reply(&text, &mut out[..2]), 0);
        assert_eq!(reply("\0", &mut out), 0);
    }
    #[test]
    fn local_dictionary_values_only() {
        assert_eq!(
            glossary("ви = vLLM\r\nбез пары\n = ignored\nблад=BloodASR"),
            ["vLLM", "BloodASR"]
        );
    }
    #[test]
    fn bad_or_oversized_assets() {
        use std::io::Write;
        let mut gzip = flate2::write::GzEncoder::new(Vec::new(), flate2::Compression::fast());
        gzip.write_all(&[0; 1024]).unwrap();
        let data = gzip.finish().unwrap();
        assert!(unpack(&data, 1024).is_some());
        assert!(unpack(&data, 1023).is_none());
        assert!(load(&data, &data, None).is_none());
        assert!(load(b"broken", &data, None).is_none());
    }
}
