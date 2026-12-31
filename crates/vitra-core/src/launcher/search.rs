//! Adapted from Yuniuy/MacDock e625164, src/launcher/search.rs.
//! Copyright (c) 2026 Jayson Christopher Lim, MIT (third-party/licenses/MacDock.txt).
//! Only names cross the ranking boundary. Sources stay with the owning snapshot.

/// Windows supplies NLS comparisons for the requested locale. `None` in a
/// candidate is reserved for callers without NLS (including portable tests).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Local {
    Miss,
    Exact,
    Prefix,
    Contains,
}

#[derive(Clone, Copy)]
pub struct Candidate<'a> {
    pub label: &'a str,
    pub local: Option<Local>,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Reason {
    All,
    Exact,
    Prefix,
    Word,
    Initials,
    Alias,
    Contains,
    Subsequence,
    Transposed,
}

impl Reason {
    fn score(self) -> u8 {
        match self {
            Self::All | Self::Exact => 0,
            Self::Prefix => 1,
            Self::Word => 2,
            Self::Initials | Self::Alias => 3,
            Self::Contains => 4,
            Self::Subsequence | Self::Transposed => 5,
        }
    }
}

#[derive(Debug, PartialEq, Eq)]
pub struct Hit {
    pub index: usize,
    pub reason: Reason,
}

#[derive(Debug, PartialEq, Eq)]
pub struct Batch {
    pub catalog_id: u64,
    pub query_id: u64,
    pub hits: Vec<Hit>,
}

// 2,048 indexed apps plus built-ins and pins. Reject invalid batches whole
// so callers can fall back to native matching without shifting indices.
pub fn search(
    catalog_id: u64,
    query_id: u64,
    text: &str,
    locale: &str,
    apps: &[Candidate<'_>],
) -> Option<Batch> {
    let bounded = |s: &str, limit| !s.contains('\0') && s.encode_utf16().count() <= limit;
    if apps.len() > 4096 || !bounded(text, 128) || !bounded(locale, 85) {
        return None;
    }
    let query = text.trim_matches([' ', '\t']).to_lowercase();
    let length = query.chars().count();
    let mut hits = Vec::with_capacity(apps.len());
    for (index, &app) in apps.iter().enumerate() {
        if !bounded(app.label, 256) {
            return None;
        }
        if let Some(reason) = rank(app, &query, length) {
            hits.push(Hit { index, reason });
        }
    }
    hits.sort_by_key(|hit| hit.reason.score());
    Some(Batch { catalog_id, query_id, hits })
}

fn rank(app: Candidate<'_>, q: &str, length: usize) -> Option<Reason> {
    if q.is_empty() {
        return Some(Reason::All);
    }
    let name = app.label.to_lowercase();
    match app.local {
        Some(Local::Exact) => return Some(Reason::Exact),
        Some(Local::Prefix) => return Some(Reason::Prefix),
        None if name == q => return Some(Reason::Exact),
        None if name.starts_with(q) => return Some(Reason::Prefix),
        _ => {}
    }
    if name
        .split(|c: char| !c.is_alphanumeric())
        .any(|w| w.starts_with(q))
    {
        return Some(Reason::Word);
    }
    if length >= 2 && initials(app.label).starts_with(q) {
        return Some(Reason::Initials);
    }
    if alias_match(&name, q) {
        return Some(Reason::Alias);
    }
    if app.local == Some(Local::Contains) || name.contains(q) {
        return Some(Reason::Contains);
    }
    if swapped_prefix(&name, q) {
        return Some(Reason::Transposed);
    }
    if length >= 3 && subsequence_span(&name, q).is_some_and(|span| span <= length * 2) {
        return Some(Reason::Subsequence);
    }
    None
}

// A small offline dictionary for common localized names, without a background indexer.
fn alias_match(name: &str, query: &str) -> bool {
    if query.len() < 2 {
        return false;
    }
    const GROUPS: &[&[&str]] = &[
        &["微信", "wechat", "weixin", "wx"],
        &["企业微信", "wecom", "qywx"],
        &["飞书", "feishu", "lark", "fs"],
        &["钉钉", "dingding", "dingtalk"],
        &["浏览器", "browser"],
        &["谷歌浏览器", "chrome", "guge"],
        &["火狐", "firefox"],
        &["微软浏览器", "edge"],
        &["记事本", "notepad", "jishiben", "jsb"],
        &["计算器", "calculator", "jisuanqi", "jsq"],
        &["截图工具", "snipping tool", "jietu", "jtgj"],
        &["文件资源管理器", "file explorer", "zyglq"],
        &["任务管理器", "task manager", "rwglq"],
        &["终端", "terminal", "zhongduan"],
        &["设置", "settings", "shezhi"],
        &["网易云音乐", "netease cloud music", "wyy"],
        &["哔哩哔哩", "bilibili", "b站"],
        &["visual studio code", "vscode"],
        &["chatgpt", "openai", "gpt"],
        &["百度网盘", "baidunetdisk", "bdwp"],
        &["剪映", "jianying", "capcut"],
        &["画图", "paint", "huatu"],
        &["照片", "photos", "zhaopian"],
    ];
    GROUPS.iter().any(|g| {
        g.iter().any(|a| a.starts_with(query))
            && g.iter().any(|a| {
                name == *a
                    || name.strip_prefix("microsoft ") == Some(*a)
                    || name.strip_prefix("google ") == Some(*a)
            })
    })
}

fn swapped_prefix(name: &str, q: &str) -> bool {
    if !q.is_ascii() || q.len() < 4 {
        return false;
    }
    let Some(n) = name.as_bytes().get(..q.len()) else {
        return false;
    };
    let q = q.as_bytes();
    let Some(i) = n.iter().zip(q).position(|(a, b)| a != b) else {
        return false;
    };
    i + 1 < q.len() && n[i] == q[i + 1] && n[i + 1] == q[i] && n[i + 2..] == q[i + 2..]
}

/// The first letter of every word, lower case. A word starts after a space or punctuation, at a capital that
/// follows a small letter (PowerShell), and at a digit that follows a letter.
fn initials(name: &str) -> String {
    let mut out = String::new();
    let mut prev: Option<char> = None;
    for c in name.chars() {
        let start = match prev {
            None => c.is_alphanumeric(),
            Some(p) => {
                c.is_alphanumeric()
                    && (!p.is_alphanumeric()
                        || (c.is_uppercase() && p.is_lowercase())
                        || (c.is_ascii_digit() && !p.is_ascii_digit()))
            }
        };
        if start {
            out.extend(c.to_lowercase());
        }
        prev = Some(c);
    }
    out
}

/// How many characters of `n` the letters of `q` span when found in order (the tightest match from each start).
fn subsequence_span(n: &str, q: &str) -> Option<usize> {
    let n: Vec<char> = n.chars().collect();
    let q: Vec<char> = q.chars().collect();
    let mut best: Option<usize> = None;
    for start in 0..n.len() {
        if n[start] != q[0] {
            continue;
        }
        let (mut i, mut j) = (start, 0);
        while i < n.len() && j < q.len() {
            if n[i] == q[j] {
                j += 1;
            }
            i += 1;
        }
        if j == q.len() {
            let span = i - start;
            best = Some(best.map_or(span, |b: usize| b.min(span)));
        }
    }
    best
}
