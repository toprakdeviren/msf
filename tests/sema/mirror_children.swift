// A dictionary literal where `KeyValuePairs<String, Any>` is (an ExpressibleByDictionaryLiteral
// type): its values into Any, of whatever types; a dictionary's value type still checked.
struct P { var n: UInt32 = 0; var q: Double = 0; var t: (UInt8, UInt8) = (0, 0) }
extension P: CustomReflectable {
  public var customMirror: Mirror { Mirror(self, children: ["n": n, "q": q, "t": t], displayStyle: .struct) }
}
func pairs(_ p: KeyValuePairs<String, Any>) -> Int { p.count }
let c = pairs(["a": 1, "b": "x"])
let d: [String: Int] = ["a": ""]
