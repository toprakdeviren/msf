// Type alias sugar `(aka ...)` across nested generics, optionals, value aliases, tuples, and
// BinaryInteger-as-Bool conversion diagnostics.
typealias Top = Int32
let t: String = Top.max
let u: Bool = Top.zero

struct DataBox { typealias HalfInt = Int32 }
let d: String = DataBox.HalfInt.max

typealias MyTime = Double
func takeTime(_ x: MyTime) {}
func testTime() { takeTime("hi") }

let a: [Int] = [1, 2]
let r: String = a.indices

struct Box {
  typealias Elem = UInt8
  var x: Elem? = nil
}
func f1(_ x: [Box.Elem]) -> String { x }
func f2(_ x: Box.Elem?) -> String { x }
func f3(_ x: Box.Elem??) -> String { x }
func f4(_ x: (Int, Box.Elem)) -> String { x }
func f5(_ x: [String: Box.Elem]) -> String { x }
func f6(_ b: Box) -> String { b.x }

struct InlineData {
  typealias Buffer = (UInt8, UInt8, UInt8, UInt8)
  var bytes: Buffer
}
func testBuf(_ d: InlineData) -> String { d.bytes }
