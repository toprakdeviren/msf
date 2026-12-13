enum E: UInt8 { case a = 3 }
let x: UInt8 = E.a.rawValue
let e = E.a
let y: Int = e.rawValue
let z: Int = E.a
protocol P { associatedtype Output; var out: Output { get } }
struct S: P { var out: Int { 1 } }
let s = S()
let o: String = s.out
let ok: Int = s.out
