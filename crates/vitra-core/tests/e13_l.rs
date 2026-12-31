#![forbid(unsafe_code)]

#[path = "../src/launcher/answer.rs"]
mod answer;
#[path = "../src/launcher/search.rs"]
mod search;

use search::{search, Candidate, Local, Reason};

#[test]
fn strict_answers_reuse_the_original_without_launching_or_copying() {
    use answer::{answer, Answer::*};
    for (text, value) in [
        ("=2^3^2", "512"), ("200 × 10%", "20"), ("(2+3) ÷ 2", "2.5"),
        ("3^-2 + 1", "1.1111111111"), ("6 / -2 + 5", "2"), ("2^(-1+3)", "4"),
    ] {
        assert_eq!(answer(text), Some(Calculation(value.into())), "{text}");
    }
    for (text, value) in [
        ("1 小时转分钟", "60 分钟"), ("32 °F TO °C", "0 °c"),
        ("1 GiB to MiB", "1024 mib"), ("1 gb to mb", "1000 mb"),
    ] {
        assert_eq!(answer(text), Some(Conversion(value.into())), "{text}");
    }
    for text in [
        "1/(1/0)", "1/10^999", "1^10^999", "(1/0)^0", "1 ÷ (0 ÷ 0)", "1/0",
        "((1+2)", "2+3)", "==2+3", "PowerShell 7", "C++", "计算器", "42", "1 h to kg",
        "3 小时转米", "1m to ms", "2+2\0", "1e999 km to m",
    ] {
        assert_eq!(answer(text), None, "{text}");
    }
    for text in [
        format!("{}2+3", "-".repeat(25)), format!("{}1", "1^".repeat(25)),
        format!("{}2+3{}", "(".repeat(25), ")".repeat(25)),
        format!("{}1+1", " ".repeat(126)),
    ] {
        assert_eq!(answer(&text), None);
    }
}

fn ranked(labels: &[&str], text: &str) -> Vec<(usize, Reason)> {
    let apps: Vec<_> = labels.iter().map(|&label| Candidate { label, local: None }).collect();
    let batch = search(11, 17, text, "zh-CN", &apps).unwrap();
    assert_eq!((batch.catalog_id, batch.query_id), (11, 17));
    batch.hits.into_iter().map(|h| (h.index, h.reason)).collect()
}

#[test]
fn localized_comparison_wins_and_preserves_every_equal_score() {
    // Simulate locale-specific equality that simple Unicode lowercase misses.
    let apps = [
        Candidate { label: "file tools", local: Some(Local::Prefix) },
        Candidate { label: "MyFile", local: Some(Local::Contains) },
        Candidate { label: "FİLE", local: Some(Local::Exact) },
        Candidate { label: "File", local: Some(Local::Exact) },
        Candidate { label: "FILE 2", local: Some(Local::Prefix) },
        Candidate { label: "unrelated", local: Some(Local::Miss) },
    ];
    let batch = search(3, 41, "file", "tr-TR", &apps).unwrap();
    assert_eq!(batch.hits[0].reason, Reason::Exact);
    assert_eq!(batch.hits[4].reason, Reason::Contains);
    assert_eq!(batch.hits.iter().map(|h| h.index).collect::<Vec<_>>(), [2, 3, 0, 4, 1]);
}

#[test]
fn acronyms_aliases_and_typo_tolerance_have_distinct_reasons() {
    use Reason::*;
    assert_eq!(
        ranked(&["Visual Studio Code", "VSC Pro", "vsc", "My VSC", "avsc"], " VSc\t"),
        [(2, Exact), (1, Prefix), (3, Word), (0, Initials), (4, Contains)]
    );
    assert_eq!(ranked(&["PowerShell", "Photoshop"], "ps"), [(0, Initials)]);
    assert_eq!(ranked(&["微信", "Work X", "WeChat", "企业微信"], "WX"),
               [(0, Alias), (1, Initials), (2, Alias)]);
    assert_eq!(ranked(&["记事本", "Microsoft Notepad"], "记事本"), [(0, Exact), (1, Alias)]);
    assert_eq!(ranked(&["Google Chrome"], "guge"), [(0, Alias)]);
    assert_eq!(ranked(&["Chrome"], "chrme"), [(0, Subsequence)]);
    assert_eq!(ranked(&["Chrome"], "chorme"), [(0, Transposed)]);
    assert!(ranked(&["Chromium"], "crh").is_empty());
    assert!(ranked(&["甲乙丙丁"], "甲丙乙丁").is_empty());
    assert_eq!(ranked(&["a--------b----c"], "abc"), [(0, Initials)]);
    assert!(ranked(&["axxxxxbxxc", "微信"], "abc").is_empty());
    assert!(ranked(&["微信"], "w").is_empty());
    assert!(ranked(&["微信"], "weixinn").is_empty());
}

#[test]
fn whole_snapshot_and_repeated_edits_keep_original_indices() {
    let mut apps = vec![Candidate { label: "同名", local: None }; 2048];
    apps[2047].label = "同";
    for (query_id, text, count, first) in [
        (1, "同", 2048, 2047),
        (2, "同名", 2047, 0),
        (3, "同名一", 0, 0),
        (4, "同", 2048, 2047),
        (5, "  ", 2048, 0),
    ] {
        let batch = search(9, query_id, text, "zh-CN", &apps).unwrap();
        assert_eq!(batch.query_id, query_id);
        assert_eq!(batch.hits.len(), count);
        if count > 0 {
            assert_eq!(batch.hits[0].index, first);
            assert!(batch.hits[1..].windows(2).all(|w| w[0].index < w[1].index));
        }
    }
    assert!(ranked(&[], "").is_empty());
    assert_eq!(ranked(&["B", "A"], "\t"), [(0, Reason::All), (1, Reason::All)]);
}

#[test]
fn reject_bad_batches_without_publishing_partial_results() {
    let valid = Candidate { label: "A", local: None };
    assert!(search(1, 2, &"🎯".repeat(65), "", &[valid]).is_none());
    assert!(search(1, 2, "A", "en\0", &[valid]).is_none());
    assert!(search(1, 2, "A", "", &[valid, Candidate { label: "A\0B", local: None }]).is_none());
    assert!(search(1, 2, "", "", &[valid; 4097]).is_none());
}
