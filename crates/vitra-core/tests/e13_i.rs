//! Integration baseline for MacDock's MIT-licensed, std-only calculator.
//! Test the original semantics here, without exposing an unchecked UI action.
#[path = "../../../third-party/macdock/calculator.rs"]
mod calculator;

use calculator::{calc, convert_units, format_number};

#[test]
fn macdock_preview_math_and_its_commit_boundaries() {
    assert_eq!(calc("=2^3^2"), Some(512.0));
    assert_eq!(calc("200 × 10%"), Some(20.0));
    assert_eq!(calc("-2^2"), Some(4.0));
    assert_eq!(calc("(3+4"), Some(7.0)); // The preview parser tolerates incomplete input.
    assert_eq!(calc("1/(1/0)"), Some(0.0)); // A finite result alone is insufficient for commit.
    for input in ["", "notepad", "PowerShell 7", "42", "1/0", "0/0", "3+2)"] {
        assert_eq!(calc(input), None, "{input}");
    }
    assert_eq!(format_number(-0.0), "0");
    assert_eq!(format_number(5.125), "5.125");
}

#[test]
fn macdock_unit_conversion_keeps_dimensions_separate() {
    for (input, expected) in [
        ("1 小时转分钟", "60 分钟"),
        ("32 °f to °c", "0 °c"),
        ("1 gib to mib", "1024 mib"),
        ("1 gb to mb", "1000 mb"),
    ] {
        assert_eq!(convert_units(input).as_deref(), Some(expected), "{input}");
    }
    for input in ["100 kg to m", "2 cm to mb", "m to cm", "3 小时转米"] {
        assert!(convert_units(input).is_none(), "{input}");
    }
}
