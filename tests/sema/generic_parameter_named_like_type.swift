// A type parameter named like a standard type (`Decoder`, `Encoder`) is the parameter where it is
// written as a value (`Decoder.Input.self`), as it is where it is written in a type: its
// constraint's associated types, not the standard library's protocol's members.
protocol Coding { associatedtype Input; associatedtype Output }
func input<Decoder>(_ decoder: Decoder) -> Any.Type where Decoder: Coding { return Decoder.Input.self }
func output<Encoder: Coding>(_ encoder: Encoder) -> Any.Type { return Encoder.Output.self }
func sequence<Decoder>(_ decoder: Decoder) -> Any.Type where Decoder: Sequence { return Decoder.Element.self }
