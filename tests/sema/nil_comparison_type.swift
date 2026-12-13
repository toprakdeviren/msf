// `x == nil`, `x != nil`: `nil` is an `_OptionalNilComparisonType` where the wrapped type is not
// Equatable (a class, a closure, an existential, a tuple, a generic parameter), else an optional
// of it; a comparison of two optionals needs the wrapped type's Equatable.
protocol Rep { var r: Int { get } }
class K {}
struct PlainS { var a: Int }
struct EqS: Equatable { var a: Int }
enum Color { case red, green }
enum Payload { case a(Int) }
func a1<V: Rep>(_ v: V?) -> Bool { v != nil }
func a2(_ v: K?) -> Bool { v == nil }
func a3(_ v: K?) -> Bool { nil == v }
func a4(_ v: Int?) -> Bool { v == nil }
func a6(_ v: (() -> Void)?) -> Bool { v == nil }
func a7(_ v: PlainS?) -> Bool { v == nil }
func a8(_ v: EqS?) -> Bool { v != nil }
func b1(_ v: Color?) -> Bool { v == nil }
func b2(_ v: Payload?) -> Bool { v != nil }
func b3(_ v: [Int]?) -> Bool { v == nil }
func b4(_ v: String??) -> Bool { v == nil }
func b5(_ v: K??) -> Bool { v != nil }
func b7(_ v: (Int, Int)?) -> Bool { v == nil }
func b8(_ v: [K]?) -> Bool { v != nil }
func c4(_ v: K?, _ w: K?) -> Bool { v === w }
func c5(_ v: Int?, _ w: Int?) -> Bool { v == w }
func c7(_ v: Double?) -> Bool { v == 1 }
func t1<T: Equatable>(_ v: T?) -> Bool { v == nil }
func t2<T>(_ v: T?) -> Bool { v == nil }
func t4(_ v: Rep?) -> Bool { v == nil }
func t8(_ v: String?) -> Bool { v == nil || v != "a" }
