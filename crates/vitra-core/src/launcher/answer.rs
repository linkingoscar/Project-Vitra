//! Display-only results. No shell action, history or clipboard access.
#[path = "../../../../third-party/macdock/calculator.rs"]
mod calculator;

#[derive(Debug, PartialEq, Eq)]
pub enum Answer {
    Calculation(String),
    Conversion(String),
}

pub fn answer(input: &str) -> Option<Answer> {
    if input.encode_utf16().take(129).count() > 128 || input.contains('\0') {
        return None;
    }
    let input = input.trim().to_ascii_lowercase();
    if input.contains(" to ") || input.contains('转') {
        return calculator::convert_units(&input).map(Answer::Conversion);
    }
    let expression: String = input
        .strip_prefix('=')
        .unwrap_or(&input)
        .chars()
        .filter(|c| !c.is_whitespace())
        .collect();
    if expression.contains('=') || !safe(&expression) {
        return None;
    }
    calculator::calc(&expression)
        .map(calculator::format_number)
        .map(Answer::Calculation)
}

// The original preview parser tolerates unfinished brackets. Only publish
// complete expressions. Bound all recursive paths before calling it, including
// right-associative powers and unary signs. The budget is per expression.
fn safe(s: &str) -> bool {
    let mut groups = Vec::new();
    let mut spans = Vec::new();
    let mut budget = 24;
    let mut operand = true;
    for (i, c) in s.char_indices() {
        if matches!(c, '(' | '^') || (operand && matches!(c, '+' | '-')) {
            if budget == 0 {
                return false;
            }
            budget -= 1;
        }
        match c {
            '(' => groups.push(i),
            ')' => {
                let Some(start) = groups.pop() else {
                    return false;
                };
                spans.push(&s[start..=i]);
            }
            '/' | '÷' | '^' => spans.push(power(&s[i + c.len_utf8()..])),
            _ => {}
        }
        operand = matches!(c, '(' | '^' | '*' | 'x' | '×' | '/' | '÷' | '+' | '-');
    }
    // A non-finite value can disappear in a denominator or exponent, e.g.
    // 1/(1/0), 1/10^999 or 1^10^999. Ask the same evaluator to check those
    // operands and grouped bases. Add zero so bare numbers count as sums.
    groups.is_empty()
        && spans.iter().all(|part| calculator::calc(&format!("0+{part}")).is_some())
}

// Slice one right-hand power chain, respecting signs and nested expressions.
// The I0 original alone interprets numbers, precedence and operators.
fn power(s: &str) -> &str {
    let mut depth = 0;
    let mut operand = true;
    for (i, c) in s.char_indices() {
        match c {
            '(' => depth += 1,
            ')' if depth == 0 => return &s[..i],
            ')' => depth -= 1,
            'x' | '*' | '×' | '÷' | '/' if depth == 0 => return &s[..i],
            '+' | '-' if depth == 0 && !operand => return &s[..i],
            _ => {}
        }
        operand = matches!(c, '+' | '-' | '^');
    }
    s
}
