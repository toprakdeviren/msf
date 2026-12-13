enum E: Int { case a }
struct P: CustomStringConvertible { var description: String { "p" } }
let m = Int.max
let u = UInt8.max
let r = E.a.rawValue
let c = [1, 2].count
let s = "ab".count
func g<T: FixedWidthInteger>(_ t: T.Type) -> T { T.max }
let d = 1.5 == 2.5
let p = P().description
func h(_ x: any CustomStringConvertible) -> String { x.description }
