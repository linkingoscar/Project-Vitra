use serde::{Deserialize, Serialize};

#[derive(Debug, PartialEq, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
struct Style {
    radius: u8,
    color: String,
}

#[test]
fn round_trip_and_report_field_without_printing_input() {
    let sample = Style { radius: 27, color: "#ADD6FF".into() };
    let value = serde_json::to_vec(&sample).unwrap();
    assert_eq!(serde_json::from_slice::<Style>(&value).unwrap(), sample);
    let mut de = serde_json::Deserializer::from_str(r#"{"radius":999,"color":""}"#);
    let error = serde_path_to_error::deserialize::<_, Style>(&mut de).unwrap_err();
    assert_eq!(error.path().to_string(), "radius");
    assert!(serde_json::from_str::<Style>(r#"{"radius":5,"color":"red","launch":true}"#).is_err());
}
