// `Self == X` in a member's own where clause (`func currency<V>(…) -> Self where Self ==
// FP<V>.Currency`): `Self(code:)` is X's initializer, not the protocol's `init(from:)`
protocol FS: Codable {}
struct FP<Value> { struct Currency: FS { var code: String; init(code: String) { self.code = code } } }
extension FS {
  static func currency<Value>(code: String) -> Self where Self == FP<Value>.Currency, Value: BinaryFloatingPoint { return Self(code: code) }
}
