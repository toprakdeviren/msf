// An operator of literal operands whose result is expected to be a generic type one of whose
// arguments the literals may be (`0..<1` where `Range<UInt8>` is): chosen by the place,
// before the literals' defaults; not `1 + 2` where a String is (literal_operator_place)
struct HalfInt: Comparable, Strideable { var v: Int; static func < (a: HalfInt, b: HalfInt) -> Bool { a.v < b.v }; func distance(to o: HalfInt) -> Int { o.v - v }; func advanced(by n: Int) -> HalfInt { HalfInt(v: v + n) } }
extension HalfInt: ExpressibleByIntegerLiteral { init(integerLiteral value: Int) { v = value } }
let s: Range<HalfInt> = 0..<1
let t: Range<UInt8> = 0..<1
let u: ClosedRange<HalfInt> = 0...1
let x: UInt8 = 1 + 2
let c: ClosedRange<UInt8> = 0...1
func w(_ r: Range<UInt8>) {}
func z() { w(0..<1) }
