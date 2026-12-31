#[path = "libs/positioning/src/rect.rs"]
mod rect;

#[test]
fn tween_handles_negative_origin_and_preserves_extent() {
    use keyframe::CanTween;
    use rect::Rect;
    let a = Rect { x: -110, y: 0, width: 80, height: 40 };
    let b = Rect { x: 9, y: 11, ..a };
    assert_eq!(Rect::ease(a, b, 0.0), a);
    assert_eq!(Rect::ease(a, b, 0.5), Rect { x: -50, y: 6, ..a });
    assert_eq!(Rect::ease(a, b, 1.0), b);
}
