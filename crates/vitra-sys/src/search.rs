//! Private synchronous UTF-16 bridge. The Dock owns all buffers for one call.
use std::{mem::size_of, panic, slice};
use vitra_core::launcher::{
    answer::{answer, Answer},
    search::{search, Candidate, Local, Reason},
};

#[repr(C)]
#[derive(Clone, Copy)]
struct Text {
    data: *const u16,
    length: u32,
    local: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
struct Hit {
    index: u32,
    reason: u32,
}

#[repr(C)]
struct Reply {
    length: u32,
    text: [u16; 128],
}

const _: () = assert!(size_of::<Text>() == 16 && size_of::<Hit>() == 8 && size_of::<Reply>() == 260);
type Rank = unsafe extern "C" fn(u64, u64, Text, Text, *const Text, u32, *mut Hit) -> u32;
type Evaluate = unsafe extern "C" fn(Text, *mut Reply) -> u32;

unsafe extern "C" {
    fn vg_register_search(rank: Rank, evaluate: Evaluate);
}

pub(super) fn register() {
    // SAFETY: static stateless policies installed before the native UI starts.
    unsafe { vg_register_search(rank, evaluate) }
}

unsafe fn decode(text: Text, limit: u32) -> Option<String> {
    if text.data.is_null() || !text.data.is_aligned() || text.length > limit {
        return None;
    }
    // SAFETY: each descriptor lends its buffer for the entire synchronous call.
    let units = unsafe { slice::from_raw_parts(text.data, text.length as usize) };
    String::from_utf16(units).ok()
}

unsafe extern "C" fn rank(
    catalog: u64, query: u64, text: Text, locale: Text, labels: *const Text, count: u32, hits: *mut Hit,
) -> u32 {
    if labels.is_null() || !labels.is_aligned() || hits.is_null() || !hits.is_aligned()
        || !(1..=4096).contains(&count) || text.local != 0 || locale.local != 0
    {
        return u32::MAX;
    }
    panic::catch_unwind(|| {
        // SAFETY: the native caller owns count descriptors and their live
        // UTF-16 buffers. No view survives this call or crosses a thread.
        let (text, locale, labels) = unsafe {
            (decode(text, 128)?, decode(locale, 85)?, slice::from_raw_parts(labels, count as usize))
        };
        if text.trim_matches([' ', '\t']).is_empty() {
            return None;
        }
        let mut names = Vec::with_capacity(labels.len());
        for &item in labels {
            let local = match item.local {
                0 => Local::Miss,
                1 => Local::Exact,
                2 => Local::Prefix,
                3 => Local::Contains,
                _ => return None,
            };
            // SAFETY: same borrowed labels as above.
            names.push((unsafe { decode(item, 256) }?, local));
        }
        let apps: Vec<_> = names.iter().map(|(label, local)| Candidate {
            label, local: Some(*local),
        }).collect();
        let batch = search(catalog, query, &text, &locale, &apps)?;
        if batch.catalog_id != catalog || batch.query_id != query || batch.hits.len() > apps.len() {
            return None;
        }
        for (i, hit) in batch.hits.iter().enumerate() {
            let reason = match hit.reason {
                Reason::All => return None,
                Reason::Exact => 0,
                Reason::Prefix => 1,
                Reason::Word => 2,
                Reason::Initials => 3,
                Reason::Alias => 4,
                Reason::Contains => 5,
                Reason::Subsequence => 6,
                Reason::Transposed => 7,
            };
            // SAFETY: hits points to count independent writable slots.
            unsafe { hits.add(i).write(Hit { index: hit.index as u32, reason }) };
        }
        Some(batch.hits.len() as u32)
    }).ok().flatten().unwrap_or(u32::MAX)
}

unsafe extern "C" fn evaluate(text: Text, reply: *mut Reply) -> u32 {
    if reply.is_null() || !reply.is_aligned() || text.local != 0 {
        return 0;
    }
    panic::catch_unwind(|| {
        // SAFETY: same bounded, borrowed descriptor as the ranking policy.
        let input = unsafe { decode(text, 128) }?;
        let (kind, value) = match answer(&input)? {
            Answer::Calculation(value) => (1, value),
            Answer::Conversion(value) => (2, value),
        };
        let mut output = Reply { length: 0, text: [0; 128] };
        for unit in value.encode_utf16() {
            *output.text.get_mut(output.length as usize)? = unit;
            output.length += 1;
        }
        // SAFETY: the caller owns one non-overlapping writable reply.
        unsafe { reply.write(output) };
        Some(kind)
    }).ok().flatten().unwrap_or(0)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn view(text: &[u16], local: u32) -> Text {
        Text { data: text.as_ptr(), length: text.len() as u32, local }
    }

    #[test]
    fn one_batch_keeps_nls_and_utf16_indices_and_rejects_invalid_views() {
        let text: Vec<_> = "wx".encode_utf16().collect();
        let locale: Vec<_> = "zh-CN".encode_utf16().collect();
        let wechat: Vec<_> = "微信".encode_utf16().collect();
        let mut labels = [view(&wechat, 0), view(&text, 1)];
        let mut hits = [Hit { index: 99, reason: 99 }; 2];
        let apply = |labels: &[Text], hits: &mut [Hit; 2]| {
            // SAFETY: both arrays and all borrowed strings are kept alive.
            unsafe { rank(12, 8, view(&text, 0), view(&locale, 0), labels.as_ptr(), 2, hits.as_mut_ptr()) }
        };
        assert_eq!(apply(&labels, &mut hits), 2);
        assert_eq!(hits, [Hit { index: 1, reason: 0 }, Hit { index: 0, reason: 4 }]);
        labels[0].local = 9;
        assert_eq!(apply(&labels, &mut hits), u32::MAX);
        labels[0] = view(&[0xd800], 0);
        assert_eq!(apply(&labels, &mut hits), u32::MAX);
        labels[0] = view(&[0; 257], 0);
        assert_eq!(apply(&labels, &mut hits), u32::MAX);
    }

    #[test]
    fn answer_policy_distinguishes_math_from_units_without_truncating() {
        let mut output = Reply { length: 0, text: [0; 128] };
        for (query, kind, expected) in [
            ("2+3", 1, "5"), ("1 小时转分钟", 2, "60 分钟"), ("1/(1/0)", 0, ""),
        ] {
            let units: Vec<_> = query.encode_utf16().collect();
            // SAFETY: input and writable output live through the call.
            assert_eq!(unsafe { evaluate(view(&units, 0), &mut output) }, kind);
            if kind != 0 {
                assert_eq!(String::from_utf16(&output.text[..output.length as usize]).unwrap(), expected);
            }
        }
    }
}
