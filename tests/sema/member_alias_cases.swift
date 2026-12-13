// Member types through aliases and requirements, each as swiftc has it:
// `String.UTF8View.Element = UTF8.CodeUnit` (an alias of an alias), `Array(slice)` by
// `where Element == S.Element`, `String(decoding:as:)` among String's many initializers,
// a generic initializer while its argument's type is not known yet, a dictionary's keys.
func a(_ s: String) -> Int { let x = s.utf8.first!; return Int(x) }
func b(_ string: String) -> Bool { let s = Array(string.utf8); return s[0] == 0x2D }
func c(_ q: ArraySlice<UInt8>) -> UInt8 { let p = Array(q); return p[0] }
func d(_ bytes: [UInt8], _ start: Int, _ i: Int) -> Int? {
  let text = String(decoding: bytes[start..<i], as: UTF8.self)
  if let v = Int(text) { return v }
  guard let x = Double(text), x.isFinite else { return nil }
  return Int(x)
}
struct S3 {
  var w: Float
  init(width: Float = 0, height: Float = 0) { w = width }
  init<T: BinaryFloatingPoint>(width: T, height: T) { w = Float(width) }
}
func e(_ i: Int) -> S3 { var v = [1.0, 1.0]; v[i] = -1; return S3(width: v[0], height: v[1]) }
func f(_ planes: [Int: [UInt8]]) -> [UInt8] {
  var rs: [UInt8] = []
  for k in planes.keys.sorted() { rs += planes[k]! }
  return rs
}
func g(_ s: Substring) -> String { return String(s.filter { $0 != " " }) }
