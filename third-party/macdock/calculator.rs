//! 纯计算和单位换算，不接触面板或系统状态。

/// The query worked out as a sum: numbers, + - * / (x and × and ÷ too), ^, postfix %, brackets. None unless it
/// is one, with at least one operation in it (a bare number is not a sum).
pub(super) fn calc(q: &str) -> Option<f64> {
    let q = q.trim().trim_start_matches('=');
    let mut p = Calc { s: q.chars().filter(|c| !c.is_whitespace()).collect(), i: 0, ops: 0 };
    if p.s.is_empty() || !p.s.iter().any(|c| c.is_ascii_digit()) {
        return None;
    }
    let v = p.sum()?;
    (p.i == p.s.len() && p.ops > 0 && v.is_finite()).then_some(v)
}

struct Calc {
    s: Vec<char>,
    i: usize,
    ops: usize,
}

impl Calc {
    fn peek(&self) -> Option<char> {
        self.s.get(self.i).copied()
    }

    fn sum(&mut self) -> Option<f64> {
        let mut v = self.product()?;
        while let Some(c @ ('+' | '-')) = self.peek() {
            self.i += 1;
            self.ops += 1;
            let r = self.product()?;
            v = if c == '+' { v + r } else { v - r };
        }
        Some(v)
    }

    fn product(&mut self) -> Option<f64> {
        let mut v = self.power()?;
        while let Some(c @ ('*' | '/' | 'x' | 'X' | '×' | '÷')) = self.peek() {
            self.i += 1;
            self.ops += 1;
            let r = self.power()?;
            v = if matches!(c, '/' | '÷') { v / r } else { v * r };
        }
        Some(v)
    }

    fn power(&mut self) -> Option<f64> {
        let base = self.unary()?;
        if self.peek() == Some('^') {
            self.i += 1;
            self.ops += 1;
            let e = self.power()?; // right to left: 2^3^2 = 2^9
            return Some(base.powf(e));
        }
        Some(base)
    }

    fn unary(&mut self) -> Option<f64> {
        match self.peek()? {
            '-' => {
                self.i += 1;
                Some(-self.unary()?)
            }
            '+' => {
                self.i += 1;
                self.unary()
            }
            _ => self.percent(),
        }
    }

    fn percent(&mut self) -> Option<f64> {
        let mut v = self.atom()?;
        while self.peek() == Some('%') {
            self.i += 1;
            self.ops += 1;
            v /= 100.0;
        }
        Some(v)
    }

    fn atom(&mut self) -> Option<f64> {
        if self.peek()? == '(' {
            self.i += 1;
            let v = self.sum()?;
            if self.peek() == Some(')') {
                self.i += 1;
            } else if self.i < self.s.len() {
                return None;
            } // an unclosed bracket at the end is fine while typing
            return Some(v);
        }
        let start = self.i;
        while self.peek().is_some_and(|c| c.is_ascii_digit() || c == '.') {
            self.i += 1;
        }
        if self.i == start {
            return None;
        }
        self.s[start..self.i].iter().collect::<String>().parse().ok()
    }
}

pub(super) fn convert_units(query: &str) -> Option<String> {
    let (left, right) = query.split_once(" to ").or_else(|| query.split_once('转'))?;
    let left = left.trim();
    let pos = left.find(|c: char| c.is_alphabetic() || c == '°')?;
    let n = left[..pos].trim().parse::<f64>().ok()?;
    let unit = |s: &str| {
        Some(match s.trim() {
            "km" | "公里" => (0, 1000., 0.),
            "m" | "米" => (0, 1., 0.),
            "cm" | "厘米" => (0, 0.01, 0.),
            "mm" | "毫米" => (0, 0.001, 0.),
            "in" | "英寸" => (0, 0.0254, 0.),
            "ft" | "英尺" => (0, 0.3048, 0.),
            "mi" | "英里" => (0, 1609.344, 0.),
            "kg" | "公斤" | "千克" => (1, 1., 0.),
            "g" | "克" => (1, 0.001, 0.),
            "lb" | "磅" => (1, 0.45359237, 0.),
            "斤" => (1, 0.5, 0.),
            "c" | "°c" | "摄氏度" => (2, 1., 0.),
            "f" | "°f" | "华氏度" => (2, 5. / 9., 32.),
            "s" | "秒" => (3, 1., 0.),
            "min" | "分钟" => (3, 60., 0.),
            "h" | "小时" => (3, 3600., 0.),
            "mib" => (4, 1048576., 0.),
            "gib" => (4, 1073741824., 0.),
            "mb" => (4, 1e6, 0.),
            "gb" => (4, 1e9, 0.),
            _ => return None,
        })
    };
    let (a, scale, offset) = unit(&left[pos..])?;
    let (b, to, base) = unit(right)?;
    let v = (n - offset) * scale / to + base;
    (a == b && v.is_finite()).then(|| format!("{} {}", format_number(v), right.trim()))
}

/// A result as it is shown and copied: plain digits, at most 10 decimals, no trailing zeros.
pub(super) fn format_number(v: f64) -> String {
    if v != 0.0 && (v.abs() >= 1e15 || v.abs() < 1e-9) {
        return format!("{v:e}");
    }
    let s = format!("{v:.10}");
    let s = s.trim_end_matches('0').trim_end_matches('.');
    if s == "-0" {
        "0".into()
    } else {
        s.to_string()
    }
}
