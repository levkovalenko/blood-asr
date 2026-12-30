//! A TinyASR transcription has one language. These policies route audio
//! between native transcriptions, never passing a compound code upstream.
use tinyasr::{SAMPLE_RATE, Word};

pub const AUTO: &str = "auto";
pub const MIXED: &str = "ru-en";
const RATE: usize = SAMPLE_RATE as usize;
const PAIR: &[&str] = &["ru", "en"];

// Split in the quiet interval between padded VAD ranges. Keep all samples,
// including a possible short word the detector did not flag as a speech turn.
pub fn turns(n: usize, ranges: &[(usize, usize)]) -> Vec<std::ops::Range<usize>> {
    let mut result = Vec::new();
    let mut start = 0;
    for pair in ranges.windows(2) {
        let end = pair[0].1.midpoint(pair[1].0);
        if start < end && end < n {
            result.push(start..end);
            start = end;
        }
    }
    if start < n {
        result.push(start..n);
    }
    result
}

fn midpoint(w: &Word) -> f32 {
    (w.start + w.end) * 0.5
}

// Group neighboring Russian-pass words into short windows, then use their
// timestamps to borrow English words only in strongly English windows.
// The Russian decoder already permits English tokens for isolated terms.
pub fn recognize(
    samples: &[f32],
    mode: &str,
    preview: bool,
    mut language: impl FnMut(&[f32], &'static [&'static str]) -> Option<(&'static str, f32)>,
    mut decode: impl FnMut(&[f32], &str) -> Option<Vec<Word>>,
) -> Option<Vec<Word>> {
    if mode != MIXED {
        let lang = if mode == AUTO {
            language(samples, PAIR)?.0
        } else {
            mode
        };
        if !PAIR.contains(&lang) {
            return None;
        }
        return decode(samples, lang);
    }
    if preview {
        let lang = if matches!(language(samples, PAIR)?, ("en", p) if p >= 0.80) {
            "en"
        } else {
            "ru"
        };
        return decode(samples, lang);
    }

    let base = decode(samples, "ru")?;
    if base.is_empty() {
        return if matches!(language(samples, PAIR)?, ("en", p) if p >= 0.80) {
            decode(samples, "en")
        } else {
            Some(base)
        };
    }
    let mut windows = Vec::new();
    let mut start = 0;
    while start < base.len() {
        let mut end = start + 1;
        while end < base.len() && base[end - 1].end - base[start].start < 1.45 {
            end += 1;
        }
        // Avoid classifying a tiny final syllable out of context.
        if end < base.len() && base.last()?.end - base[end].start < 0.50 {
            end = base.len();
        }
        let a = ((base[start].start * RATE as f32) as usize)
            .saturating_sub(RATE / 16)
            .min(samples.len());
        let b = ((base[end - 1].end * RATE as f32) as usize)
            .saturating_add(RATE / 16)
            .min(samples.len());
        let clip = if start == 0 && end == base.len() {
            samples
        } else {
            samples.get(a..b)?
        };
        let english =
            clip.len() >= RATE / 4 && matches!(language(clip, PAIR)?, ("en", p) if p>=0.80);
        if let Some((_, prev_end, prev_lang)) = windows.last_mut() {
            if *prev_lang == english {
                *prev_end = end;
                start = end;
                continue;
            }
        }
        windows.push((start, end, english));
        start = end;
    }
    if !windows.iter().any(|&(_, _, en)| en) {
        return Some(base);
    }
    // Both passes see exactly the same samples. Never concatenate two full
    // hypotheses, trim by letter count, or force a cut in the waveform.
    let en = decode(samples, "en")?;
    let boundary = |i: usize| match i {
        0 => f32::NEG_INFINITY,
        i if i == base.len() => f32::INFINITY,
        i => (base[i - 1].end + base[i].start) * 0.5,
    };
    let mut result = Vec::new();
    for (a, b, english) in windows {
        if english {
            let from = boundary(a);
            let until = boundary(b);
            let aligned: Vec<_> = en
                .iter()
                .filter(|w| (from..until).contains(&midpoint(w)))
                .collect();
            if aligned
                .iter()
                .any(|w| w.text.chars().any(|ch| ch.is_ascii_alphabetic()))
            {
                result.extend(aligned.into_iter().cloned());
                continue;
            }
        }
        result.extend_from_slice(&base[a..b]);
    }
    Some(result)
}

#[cfg(test)]
mod tests {
    use super::*;
    fn words(s: &str) -> Vec<Word> {
        s.split_whitespace()
            .enumerate()
            .map(|(i, w)| Word {
                text: w.to_owned(),
                start: i as f32 * 0.8,
                end: (i + 1) as f32 * 0.8,
                join: false,
            })
            .collect()
    }
    fn text(words: Vec<Word>) -> String {
        words
            .into_iter()
            .map(|w| w.text)
            .collect::<Vec<_>>()
            .join(" ")
    }
    #[test]
    fn auto_switches_on_pauses_without_dropping_samples() {
        let pcm = vec![0.0; RATE * 5];
        let cuts = turns(pcm.len(), &[(0, 12000), (20000, 36000), (60000, 71000)]);
        assert_eq!(cuts, [0..16000, 16000..48000, 48000..80000]);
        assert_eq!(turns(121, &[]), [0..121]);
        let mut got = Vec::new();
        for r in cuts {
            let expected = if r.start == 16000 { "en" } else { "ru" };
            let w = recognize(
                &pcm[r],
                AUTO,
                false,
                |_, allowed| {
                    assert_eq!(allowed, ["ru", "en"]);
                    Some((expected, 0.94))
                },
                |_, code| Some(words(code)),
            )
            .unwrap();
            got.push(text(w));
        }
        assert_eq!(got, ["ru", "en", "ru"]);
    }
    #[test]
    fn only_ru_and_en_can_reach_decoder() {
        for preview in [false, true] {
            for mode in ["uk", "unknown", AUTO] {
                let got = recognize(
                    &[0.0; 200],
                    mode,
                    preview,
                    |_, codes| {
                        assert_eq!(mode, AUTO);
                        assert_eq!(codes, ["ru", "en"]);
                        Some(("uk", 0.99))
                    },
                    |_, _| panic!("unsupported language reached decoder"),
                );
                assert!(got.is_none());
            }
        }
    }
    #[test]
    fn russian_and_english_in_one_continuous_turn() {
        let pcm = vec![0.4; RATE * 5];
        let mut predictions = ["ru", "en", "ru"].into_iter();
        let got = recognize(
            &pcm,
            MIXED,
            false,
            |_, langs| {
                assert_eq!(langs, PAIR);
                Some((predictions.next().unwrap(), 0.93))
            },
            |_, code| {
                Some(words(if code == "ru" {
                    "Запусти сейчас докер компоуз на сервере."
                } else {
                    "unrelated first Docker Compose unrelated last"
                }))
            },
        )
        .unwrap();
        assert_eq!(text(got), "Запусти сейчас Docker Compose на сервере.");
    }
    #[test]
    fn a_full_english_phrase_is_only_emitted_once() {
        let got = recognize(
            &vec![0.0; RATE * 5],
            MIXED,
            false,
            |_, _| Some(("en", 0.95)),
            |_, lang| {
                Some(words(if lang == "ru" {
                    "ай эм вак инг хи э"
                } else {
                    "I am working here."
                }))
            },
        )
        .unwrap();
        assert_eq!(text(got), "I am working here.");
    }
    #[test]
    fn ambiguous_speech_and_empty_alternative_keep_original() {
        for p in [0.55, 0.95] {
            let got = recognize(
                &vec![0.0; RATE * 2],
                MIXED,
                false,
                |_, _| Some(("en", p)),
                |_, code| {
                    if code == "ru" {
                        Some(words("Проверь vLLM"))
                    } else {
                        assert!(p > 0.8);
                        Some(vec![])
                    }
                },
            )
            .unwrap();
            assert_eq!(text(got), "Проверь vLLM");
        }
    }
    #[test]
    fn english_preview_single_pass_fixed_mode_and_cancel() {
        let pcm = vec![0.; RATE];
        let got = recognize(
            &pcm,
            MIXED,
            true,
            |_, _| Some(("en", 0.91)),
            |_, c| Some(words(c)),
        )
        .unwrap();
        assert_eq!(text(got), "en");
        assert_eq!(
            text(recognize(&pcm, "ru", false, |_, _| panic!(), |_, c| Some(words(c))).unwrap()),
            "ru"
        );
        assert!(recognize(&pcm, MIXED, false, |_, _| None, |_, _| Some(words("hi"))).is_none());
    }
}
